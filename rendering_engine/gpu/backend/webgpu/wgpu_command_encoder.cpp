// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/webgpu/wgpu_command_encoder.hpp>

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/webgpu/wgpu_device.hpp>
#include <rendering_engine/gpu/backend/webgpu/wgpu_translate.hpp>
#include <rendering_engine/gpu/wgsl.hpp>

namespace rendering_engine::gpu::backend::webgpu
{
    namespace
    {
        void set_group(pass_bindings& bindings, uint32_t group, bind_group handle, std::span<const uint32_t> offsets)
        {
            if (group >= max_bind_groups)
            {
                return;
            }
            if (bindings.groups[group] != handle)
            {
                bindings.resolve_needed = true;
            }
            bindings.groups[group] = handle;
            bindings.offsets[group].assign(offsets.begin(), offsets.end());
        }

        // The offsets a group is bound with: the engine's, then the push
        // constant slot's for the group that holds it.
        const std::vector<uint32_t>& offsets_with_push(const std::vector<uint32_t>& engine,
                                                       bool push,
                                                       uint32_t push_offset,
                                                       std::vector<uint32_t>& scratch)
        {
            if (!push)
            {
                return engine;
            }
            scratch = engine;
            scratch.push_back(push_offset);
            return scratch;
        }
    } // namespace

    // ---------------------------------------------------------------- render pass

    wgpu_render_pass_encoder::wgpu_render_pass_encoder(wgpu_device& device,
                                                       wgpu::RenderPassEncoder pass,
                                                       const attachment_formats& formats,
                                                       uint32_t width,
                                                       uint32_t height)
        : m_device{device}, m_pass{std::move(pass)}, m_formats{formats}, m_width{width}, m_height{height}
    {
    }

    void wgpu_render_pass_encoder::set_pipeline(pipeline pipeline_handle)
    {
        if (m_bindings.pipeline_handle != pipeline_handle)
        {
            m_bindings.pipeline_handle = pipeline_handle;
            m_bindings.resolve_needed = true;
        }
    }

    void wgpu_render_pass_encoder::set_vertex_buffer(uint32_t slot,
                                                     buffer buffer_handle,
                                                     size_t offset,
                                                     uint32_t stride_override)
    {
        const wgpu_device::buffer_record* record = m_device.find_buffer(buffer_handle);
        if (record == nullptr)
        {
            return;
        }
        // A vertex buffer's stride is the pipeline's in WebGPU: a stride the
        // buffer is bound with picks the pipeline variant made for it.
        if (slot < max_vertex_buffers && m_bindings.strides[slot] != stride_override)
        {
            m_bindings.strides[slot] = stride_override;
            m_bindings.resolve_needed = true;
        }
        m_pass.SetVertexBuffer(slot, record->buffer, offset, record->size - std::min(offset, record->size));
    }

    void wgpu_render_pass_encoder::set_index_buffer(buffer buffer_handle, index_format format)
    {
        const wgpu_device::buffer_record* record = m_device.find_buffer(buffer_handle);
        if (record == nullptr)
        {
            return;
        }
        m_pass.SetIndexBuffer(record->buffer, to_wgpu_index_format(format), 0, record->size);
    }

    void wgpu_render_pass_encoder::set_bind_group(uint32_t group,
                                                  bind_group bind_group_handle,
                                                  std::span<const uint32_t> dynamic_offsets)
    {
        set_group(m_bindings, group, bind_group_handle, dynamic_offsets);
    }

    void
    wgpu_render_pass_encoder::push_constants(shader_stages /*stages*/, uint32_t offset, uint32_t size, const void* data)
    {
        if (data == nullptr || offset + size > m_bindings.push.size())
        {
            LOG_ERR("webgpu: push constants past the %zu bytes the device takes", m_bindings.push.size());
            return;
        }
        std::memcpy(m_bindings.push.data() + offset, data, size);
        m_bindings.push_changed = true;
    }

    void wgpu_render_pass_encoder::set_viewport(int x, int y, int width, int height)
    {
        m_pass.SetViewport(static_cast<float>(x),
                           static_cast<float>(y),
                           static_cast<float>(std::max(width, 0)),
                           static_cast<float>(std::max(height, 0)),
                           0.0f,
                           1.0f);
    }

    void wgpu_render_pass_encoder::set_scissor(int x, int y, int width, int height)
    {
        // WebGPU takes a scissor inside the attachments alone.
        const int left = std::clamp(x, 0, static_cast<int>(m_width));
        const int top = std::clamp(y, 0, static_cast<int>(m_height));
        const int right = std::clamp(x + std::max(width, 0), left, static_cast<int>(m_width));
        const int bottom = std::clamp(y + std::max(height, 0), top, static_cast<int>(m_height));
        m_pass.SetScissorRect(static_cast<uint32_t>(left),
                              static_cast<uint32_t>(top),
                              static_cast<uint32_t>(right - left),
                              static_cast<uint32_t>(bottom - top));
    }

    void wgpu_render_pass_encoder::set_stencil_reference(uint32_t reference)
    {
        m_pass.SetStencilReference(reference);
    }

    bool wgpu_render_pass_encoder::prepare()
    {
        wgpu_device::pipeline_record* record = m_device.find_pipeline(m_bindings.pipeline_handle);
        if (record == nullptr || record->compute)
        {
            LOG_TRC("webgpu: a draw has no live render pipeline; skipped");
            return false;
        }
        if (m_bindings.resolve_needed)
        {
            const wgpu_device::resolved_draw resolved =
                m_device.resolve(*record, m_bindings.groups, &m_formats, m_bindings.strides);
            m_resolved_valid = resolved.valid;
            m_resolved_pipeline = resolved.render;
            m_resolved_groups = resolved.groups;
            m_resolved_group_count = resolved.group_count;
            m_resolved_push = record->push_constant_stages != 0u;
            m_bindings.resolve_needed = false;
        }
        if (!m_resolved_valid)
        {
            LOG_TRC("webgpu: a draw's pipeline and bind groups did not resolve; skipped");
            return false;
        }
        if (m_resolved_pipeline.Get() != m_applied_pipeline.Get())
        {
            m_pass.SetPipeline(m_resolved_pipeline);
            m_applied_pipeline = m_resolved_pipeline;
        }
        if (m_resolved_push && m_bindings.push_changed)
        {
            if (!m_device.push_constant_slot_for(m_bindings.push.data(), min_push_constants_size, m_push_offset))
            {
                LOG_ERR("webgpu: the push constant ring is full this frame; a draw is skipped");
                return false;
            }
            m_bindings.push_changed = false;
        }
        std::vector<uint32_t> scratch;
        for (uint32_t group = 0; group < m_resolved_group_count; ++group)
        {
            const bool push = m_resolved_push && group == wgsl_push_constant_group;
            const std::vector<uint32_t>& offsets =
                offsets_with_push(m_bindings.offsets[group], push, m_push_offset, scratch);
            if (m_applied_groups[group].Get() == m_resolved_groups[group].Get() && m_applied_offsets[group] == offsets)
            {
                continue;
            }
            m_pass.SetBindGroup(group, m_resolved_groups[group], offsets.size(), offsets.data());
            m_applied_groups[group] = m_resolved_groups[group];
            m_applied_offsets[group] = offsets;
        }
        return true;
    }

    void wgpu_render_pass_encoder::draw(uint32_t vertex_count,
                                        uint32_t instance_count,
                                        uint32_t first_vertex,
                                        uint32_t first_instance)
    {
        if (prepare())
        {
            m_pass.Draw(vertex_count, instance_count, first_vertex, first_instance);
        }
    }

    void wgpu_render_pass_encoder::draw_indexed(uint32_t index_count,
                                                uint32_t instance_count,
                                                uint32_t first_index,
                                                int32_t base_vertex,
                                                uint32_t first_instance)
    {
        if (prepare())
        {
            m_pass.DrawIndexed(index_count, instance_count, first_index, base_vertex, first_instance);
        }
    }

    void wgpu_render_pass_encoder::draw_indexed_indirect(buffer indirect_buffer, size_t offset)
    {
        const wgpu_device::buffer_record* record = m_device.find_buffer(indirect_buffer);
        if (record != nullptr && prepare())
        {
            m_pass.DrawIndexedIndirect(record->buffer, offset);
        }
    }

    void wgpu_render_pass_encoder::multi_draw_indexed_indirect(buffer indirect_buffer,
                                                               size_t offset,
                                                               uint32_t draw_count,
                                                               uint32_t stride)
    {
        const wgpu_device::buffer_record* record = m_device.find_buffer(indirect_buffer);
        if (record == nullptr || !prepare())
        {
            return;
        }
        for (uint32_t i = 0; i < draw_count; ++i)
        {
            m_pass.DrawIndexedIndirect(record->buffer, offset + static_cast<size_t>(i) * stride);
        }
    }

    void wgpu_render_pass_encoder::draw_indexed_indirect_count(buffer indirect_buffer,
                                                               size_t offset,
                                                               buffer /*count_buffer*/,
                                                               size_t /*count_offset*/,
                                                               uint32_t max_draw_count,
                                                               uint32_t stride)
    {
        // WebGPU reads no draw count: every record up to the maximum is
        // issued, as device_features::draw_indirect_count promises the
        // writer, which keeps the ones past the count at zero instances.
        multi_draw_indexed_indirect(indirect_buffer, offset, max_draw_count, stride);
    }

    std::unique_ptr<render_pass_encoder> wgpu_render_pass_encoder::begin_secondary(uint32_t /*lane*/)
    {
        return std::make_unique<wgpu_recorded_pass_encoder>(*this);
    }

    void wgpu_render_pass_encoder::execute_secondary(render_pass_encoder& secondary)
    {
        auto* recorded = dynamic_cast<wgpu_recorded_pass_encoder*>(&secondary);
        if (recorded == nullptr || &recorded->owner() != this)
        {
            LOG_ERR("webgpu: execute_secondary needs a secondary encoder of this pass");
            return;
        }
        recorded->replay(*this);
    }

    void wgpu_render_pass_encoder::end()
    {
        if (!m_ended)
        {
            m_pass.End();
            m_ended = true;
        }
    }

    // ---------------------------------------------------------------- recorded secondary

    void wgpu_recorded_pass_encoder::set_pipeline(pipeline pipeline_handle)
    {
        m_commands.emplace_back([=](render_pass_encoder& target) { target.set_pipeline(pipeline_handle); });
    }

    void wgpu_recorded_pass_encoder::set_vertex_buffer(uint32_t slot,
                                                       buffer buffer_handle,
                                                       size_t offset,
                                                       uint32_t stride_override)
    {
        m_commands.emplace_back([=](render_pass_encoder& target)
                                { target.set_vertex_buffer(slot, buffer_handle, offset, stride_override); });
    }

    void wgpu_recorded_pass_encoder::set_index_buffer(buffer buffer_handle, index_format format)
    {
        m_commands.emplace_back([=](render_pass_encoder& target) { target.set_index_buffer(buffer_handle, format); });
    }

    void wgpu_recorded_pass_encoder::set_bind_group(uint32_t group,
                                                    bind_group bind_group_handle,
                                                    std::span<const uint32_t> dynamic_offsets)
    {
        m_commands.emplace_back(
            [group, bind_group_handle, offsets = std::vector<uint32_t>(dynamic_offsets.begin(), dynamic_offsets.end())](
                render_pass_encoder& target) { target.set_bind_group(group, bind_group_handle, offsets); });
    }

    void
    wgpu_recorded_pass_encoder::push_constants(shader_stages stages, uint32_t offset, uint32_t size, const void* data)
    {
        if (data == nullptr)
        {
            return;
        }
        const auto* bytes = static_cast<const std::byte*>(data);
        m_commands.emplace_back(
            [stages, offset, size, copy = std::vector<std::byte>(bytes, bytes + size)](render_pass_encoder& target)
            { target.push_constants(stages, offset, size, copy.data()); });
    }

    void wgpu_recorded_pass_encoder::set_viewport(int x, int y, int width, int height)
    {
        m_commands.emplace_back([=](render_pass_encoder& target) { target.set_viewport(x, y, width, height); });
    }

    void wgpu_recorded_pass_encoder::set_scissor(int x, int y, int width, int height)
    {
        m_commands.emplace_back([=](render_pass_encoder& target) { target.set_scissor(x, y, width, height); });
    }

    void wgpu_recorded_pass_encoder::set_stencil_reference(uint32_t reference)
    {
        m_commands.emplace_back([=](render_pass_encoder& target) { target.set_stencil_reference(reference); });
    }

    void wgpu_recorded_pass_encoder::draw(uint32_t vertex_count,
                                          uint32_t instance_count,
                                          uint32_t first_vertex,
                                          uint32_t first_instance)
    {
        m_commands.emplace_back([=](render_pass_encoder& target)
                                { target.draw(vertex_count, instance_count, first_vertex, first_instance); });
    }

    void wgpu_recorded_pass_encoder::draw_indexed(uint32_t index_count,
                                                  uint32_t instance_count,
                                                  uint32_t first_index,
                                                  int32_t base_vertex,
                                                  uint32_t first_instance)
    {
        m_commands.emplace_back(
            [=](render_pass_encoder& target)
            { target.draw_indexed(index_count, instance_count, first_index, base_vertex, first_instance); });
    }

    void wgpu_recorded_pass_encoder::draw_indexed_indirect(buffer indirect_buffer, size_t offset)
    {
        m_commands.emplace_back([=](render_pass_encoder& target)
                                { target.draw_indexed_indirect(indirect_buffer, offset); });
    }

    void wgpu_recorded_pass_encoder::multi_draw_indexed_indirect(buffer indirect_buffer,
                                                                 size_t offset,
                                                                 uint32_t draw_count,
                                                                 uint32_t stride)
    {
        m_commands.emplace_back([=](render_pass_encoder& target)
                                { target.multi_draw_indexed_indirect(indirect_buffer, offset, draw_count, stride); });
    }

    void wgpu_recorded_pass_encoder::draw_indexed_indirect_count(buffer indirect_buffer,
                                                                 size_t offset,
                                                                 buffer count_buffer,
                                                                 size_t count_offset,
                                                                 uint32_t max_draw_count,
                                                                 uint32_t stride)
    {
        m_commands.emplace_back(
            [=](render_pass_encoder& target) {
                target.draw_indexed_indirect_count(
                    indirect_buffer, offset, count_buffer, count_offset, max_draw_count, stride);
            });
    }

    std::unique_ptr<render_pass_encoder> wgpu_recorded_pass_encoder::begin_secondary(uint32_t /*lane*/)
    {
        LOG_ERR("webgpu: a secondary encoder opens no secondary of its own");
        return nullptr;
    }

    void wgpu_recorded_pass_encoder::execute_secondary(render_pass_encoder& /*secondary*/)
    {
        LOG_ERR("webgpu: a secondary encoder executes no secondary");
    }

    void wgpu_recorded_pass_encoder::end() {}

    void wgpu_recorded_pass_encoder::replay(render_pass_encoder& target) const
    {
        for (const auto& command : m_commands)
        {
            command(target);
        }
    }

    // ---------------------------------------------------------------- compute pass

    wgpu_compute_pass_encoder::wgpu_compute_pass_encoder(wgpu_device& device, wgpu::ComputePassEncoder pass)
        : m_device{device}, m_pass{std::move(pass)}
    {
    }

    void wgpu_compute_pass_encoder::set_pipeline(pipeline pipeline_handle)
    {
        m_bindings.pipeline_handle = pipeline_handle;
        m_bindings.resolve_needed = true;
    }

    void wgpu_compute_pass_encoder::set_bind_group(uint32_t group,
                                                   bind_group bind_group_handle,
                                                   std::span<const uint32_t> dynamic_offsets)
    {
        set_group(m_bindings, group, bind_group_handle, dynamic_offsets);
    }

    bool wgpu_compute_pass_encoder::prepare()
    {
        wgpu_device::pipeline_record* record = m_device.find_pipeline(m_bindings.pipeline_handle);
        if (record == nullptr || !record->compute)
        {
            return false;
        }
        const wgpu_device::resolved_draw resolved = m_device.resolve(*record, m_bindings.groups, nullptr, {});
        if (!resolved.valid)
        {
            return false;
        }
        m_pass.SetPipeline(resolved.compute);
        uint32_t push_offset = 0;
        const bool push = record->push_constant_stages != 0u;
        if (push && !m_device.push_constant_slot_for(m_bindings.push.data(), min_push_constants_size, push_offset))
        {
            return false;
        }
        std::vector<uint32_t> scratch;
        for (uint32_t group = 0; group < resolved.group_count; ++group)
        {
            const std::vector<uint32_t>& offsets = offsets_with_push(
                m_bindings.offsets[group], push && group == wgsl_push_constant_group, push_offset, scratch);
            m_pass.SetBindGroup(group, resolved.groups[group], offsets.size(), offsets.data());
        }
        return true;
    }

    void wgpu_compute_pass_encoder::dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z)
    {
        if (group_count_x == 0 || group_count_y == 0 || group_count_z == 0)
        {
            return;
        }
        if (prepare())
        {
            m_pass.DispatchWorkgroups(group_count_x, group_count_y, group_count_z);
        }
    }

    void wgpu_compute_pass_encoder::end()
    {
        if (!m_ended)
        {
            m_pass.End();
            m_ended = true;
        }
    }

    // ---------------------------------------------------------------- command encoder

    wgpu_command_encoder::wgpu_command_encoder(wgpu_device& device, wgpu::CommandEncoder encoder)
        : m_device{device}, m_encoder{std::move(encoder)}
    {
    }

    std::unique_ptr<render_pass_encoder>
    wgpu_command_encoder::begin_render_pass(const render_pass_descriptor& descriptor)
    {
        wgpu_device::render_target_record* target = m_device.find_render_target(descriptor.target);
        if (target == nullptr)
        {
            LOG_ERR("webgpu: begin_render_pass: the target is not live");
            return nullptr;
        }
        std::array<wgpu::RenderPassColorAttachment, max_color_attachments> colors{};
        const size_t color_count = std::min<size_t>(target->color.size(), max_color_attachments);
        if (target->swapchain && color_count == 0)
        {
            // No surface texture this frame: nothing to draw into.
            return nullptr;
        }
        for (size_t i = 0; i < color_count; ++i)
        {
            const color_attachment_op& op = descriptor.color[i];
            colors[i].view = target->color[i].view;
            colors[i].loadOp = to_wgpu_load(op.load);
            colors[i].storeOp = to_wgpu_store(op.store);
            colors[i].clearValue = {op.clear_color[0], op.clear_color[1], op.clear_color[2], op.clear_color[3]};
        }
        wgpu::RenderPassDescriptor native{};
        native.colorAttachmentCount = color_count;
        native.colorAttachments = colors.data();
        wgpu::RenderPassDepthStencilAttachment depth{};
        const bool use_depth = descriptor.use_depth && target->has_depth;
        if (use_depth)
        {
            depth.view = target->depth.view;
            depth.depthLoadOp = to_wgpu_load(descriptor.depth.load);
            depth.depthStoreOp = to_wgpu_store(descriptor.depth.store);
            depth.depthClearValue = descriptor.depth.clear_depth;
            if (has_stencil_plane(target->descriptor.depth.format))
            {
                depth.stencilLoadOp = to_wgpu_load(descriptor.depth.load);
                depth.stencilStoreOp = to_wgpu_store(descriptor.depth.store);
                depth.stencilClearValue = descriptor.depth.clear_stencil;
            }
            native.depthStencilAttachment = &depth;
        }
        wgpu::RenderPassEncoder pass = m_encoder.BeginRenderPass(&native);
        return std::make_unique<wgpu_render_pass_encoder>(m_device,
                                                          std::move(pass),
                                                          m_device.target_formats(*target, use_depth),
                                                          target->descriptor.width,
                                                          target->descriptor.height);
    }

    std::unique_ptr<compute_pass_encoder> wgpu_command_encoder::begin_compute_pass()
    {
        return std::make_unique<wgpu_compute_pass_encoder>(m_device, m_encoder.BeginComputePass());
    }

    void wgpu_command_encoder::copy_buffer_to_buffer(
        buffer src, size_t src_offset, buffer dst, size_t dst_offset, size_t size)
    {
        const wgpu_device::buffer_record* source = m_device.find_buffer(src);
        const wgpu_device::buffer_record* destination = m_device.find_buffer(dst);
        if (source == nullptr || destination == nullptr || size == 0)
        {
            return;
        }
        m_encoder.CopyBufferToBuffer(
            source->buffer, src_offset, destination->buffer, dst_offset, (size + 3) & ~size_t{3});
    }

    void wgpu_command_encoder::clear_buffer(buffer buffer_handle, size_t offset, size_t size, uint32_t value)
    {
        const wgpu_device::buffer_record* record = m_device.find_buffer(buffer_handle);
        if (record == nullptr || size == 0)
        {
            return;
        }
        const size_t length = std::min(size, record->size - std::min(offset, record->size)) & ~size_t{3};
        if (value == 0)
        {
            m_encoder.ClearBuffer(record->buffer, offset, length);
            return;
        }
        // Any other word is copied from a buffer holding it.
        std::vector<uint32_t> words(length / 4, value);
        wgpu::BufferDescriptor descriptor{};
        descriptor.size = length;
        descriptor.usage = wgpu::BufferUsage::CopySrc;
        descriptor.mappedAtCreation = true;
        const wgpu::Buffer pattern = m_device.native().CreateBuffer(&descriptor);
        std::memcpy(pattern.GetMappedRange(0, length), words.data(), length);
        pattern.Unmap();
        m_encoder.CopyBufferToBuffer(pattern, 0, record->buffer, offset, length);
    }

    void wgpu_command_encoder::enter_states(std::span<const texture_state_use> /*uses*/)
    {
        // WebGPU tracks hazards itself.
    }

    void wgpu_command_encoder::copy_buffer_to_texture(buffer src,
                                                      size_t src_offset,
                                                      texture dst,
                                                      const texture_copy_region& region)
    {
        const wgpu_device::buffer_record* source = m_device.find_buffer(src);
        const wgpu_device::texture_record* destination = m_device.find_texture(dst);
        if (source == nullptr || destination == nullptr || region.width == 0 || region.height == 0)
        {
            return;
        }
        const texture_format format = destination->descriptor.format;
        const uint32_t block = texture_block_extent(format);
        const uint32_t row_bytes = ((region.width + block - 1) / block) * texel_size_bytes(format);
        const uint32_t rows = (region.height + block - 1) / block;
        const uint32_t images = std::max(1u, region.depth);
        const bool volume = destination->descriptor.dimension == texture_dimension::d3;
        wgpu::TexelCopyTextureInfo target{};
        target.texture = destination->texture;
        target.mipLevel = region.mip_level;
        if (is_depth_texture_format(format))
        {
            target.aspect = wgpu::TextureAspect::DepthOnly;
        }
        wgpu::TexelCopyBufferInfo from{};
        from.buffer = source->buffer;
        if ((row_bytes % 256u) == 0)
        {
            from.layout.offset = src_offset;
            from.layout.bytesPerRow = row_bytes;
            from.layout.rowsPerImage = rows;
            target.origin = {region.x, region.y, volume ? region.z : region.layer};
            const wgpu::Extent3D extent{((region.width + block - 1) / block) * block, rows * block, images};
            m_encoder.CopyBufferToTexture(&from, &target, &extent);
            return;
        }
        // Rows of a copy from a buffer are 256-byte aligned in WebGPU: a
        // tightly packed region is copied a row of blocks at a time.
        for (uint32_t image = 0; image < images; ++image)
        {
            for (uint32_t row = 0; row < rows; ++row)
            {
                // A copy of one row names no stride: one it names must be a
                // multiple of 256 bytes, however short the row.
                from.layout.offset = src_offset + (static_cast<size_t>(image) * rows + row) * row_bytes;
                from.layout.bytesPerRow = wgpu::kCopyStrideUndefined;
                from.layout.rowsPerImage = wgpu::kCopyStrideUndefined;
                target.origin = {region.x, region.y + row * block, (volume ? region.z : region.layer) + image};
                const wgpu::Extent3D extent{((region.width + block - 1) / block) * block, block, 1};
                m_encoder.CopyBufferToTexture(&from, &target, &extent);
            }
        }
    }

    void wgpu_command_encoder::copy_texture_to_buffer(texture src,
                                                      const texture_copy_region& region,
                                                      buffer dst,
                                                      size_t dst_offset)
    {
        const wgpu_device::texture_record* source = m_device.find_texture(src);
        const wgpu_device::buffer_record* destination = m_device.find_buffer(dst);
        if (source == nullptr || destination == nullptr || region.width == 0 || region.height == 0)
        {
            return;
        }
        const texture_format format = source->descriptor.format;
        if (format == texture_format::depth24 || format == texture_format::depth24_stencil8)
        {
            LOG_ERR("webgpu: copy_texture_to_buffer: WebGPU copies no texels of a 24-bit depth format");
            return;
        }
        const uint32_t block = texture_block_extent(format);
        const uint32_t row_bytes = ((region.width + block - 1) / block) * texel_size_bytes(format);
        const uint32_t rows = (region.height + block - 1) / block;
        const uint32_t images = std::max(1u, region.depth);
        const bool volume = source->descriptor.dimension == texture_dimension::d3;
        wgpu::TexelCopyTextureInfo from{};
        from.texture = source->texture;
        from.mipLevel = region.mip_level;
        if (is_depth_texture_format(format))
        {
            from.aspect = wgpu::TextureAspect::DepthOnly;
        }
        wgpu::TexelCopyBufferInfo target{};
        target.buffer = destination->buffer;
        if ((row_bytes % 256u) == 0)
        {
            target.layout.offset = dst_offset;
            target.layout.bytesPerRow = row_bytes;
            target.layout.rowsPerImage = rows;
            from.origin = {region.x, region.y, volume ? region.z : region.layer};
            const wgpu::Extent3D extent{((region.width + block - 1) / block) * block, rows * block, images};
            m_encoder.CopyTextureToBuffer(&from, &target, &extent);
            return;
        }
        for (uint32_t image = 0; image < images; ++image)
        {
            for (uint32_t row = 0; row < rows; ++row)
            {
                // A copy of one row names no stride: one it names must be a
                // multiple of 256 bytes, however short the row.
                target.layout.offset = dst_offset + (static_cast<size_t>(image) * rows + row) * row_bytes;
                target.layout.bytesPerRow = wgpu::kCopyStrideUndefined;
                target.layout.rowsPerImage = wgpu::kCopyStrideUndefined;
                from.origin = {region.x, region.y + row * block, (volume ? region.z : region.layer) + image};
                const wgpu::Extent3D extent{((region.width + block - 1) / block) * block, block, 1};
                m_encoder.CopyTextureToBuffer(&from, &target, &extent);
            }
        }
    }

    void wgpu_command_encoder::push_debug_group(const char* name)
    {
        m_encoder.PushDebugGroup(name != nullptr ? name : "");
    }

    void wgpu_command_encoder::pop_debug_group()
    {
        m_encoder.PopDebugGroup();
    }

    void wgpu_command_encoder::reset_queries(query_set /*set*/, uint32_t /*first*/, uint32_t /*count*/) {}

    void wgpu_command_encoder::write_timestamp(query_set /*set*/, uint32_t /*index*/) {}

    wgpu::CommandBuffer wgpu_command_encoder::finish()
    {
        return m_encoder.Finish();
    }
} // namespace rendering_engine::gpu::backend::webgpu
