// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/metal/mtl_command_encoder.hpp>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <algorithm>
#include <cstring>
#include <vector>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_device.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_mesh_dispatch.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_translate.hpp>

namespace rendering_engine::gpu::backend::metal
{
    namespace
    {
        // The render stages a bound resource is read in by a pipeline that
        // is a mesh pipeline when @p mesh is set: those its layout names
        // (mtl_mesh_dispatch.hpp).
        MTL::RenderStages render_stages_of(const mtl_bound_resource& bound, bool mesh)
        {
            static_assert(render_stage_vertex == MTL::RenderStageVertex &&
                          render_stage_fragment == MTL::RenderStageFragment &&
                          render_stage_object == MTL::RenderStageObject && render_stage_mesh == MTL::RenderStageMesh);
            return static_cast<MTL::RenderStages>(render_stages_for(bound.stages, mesh));
        }

        // The stage of a pipeline a buffer binding goes to.
        enum class bound_stage
        {
            vertex,
            fragment,
            object,
            mesh,
        };

        void set_stage_buffer(
            MTL::RenderCommandEncoder* encoder, bound_stage stage, MTL::Buffer* buffer, size_t offset, uint32_t index)
        {
            switch (stage)
            {
            case bound_stage::vertex:
                encoder->setVertexBuffer(buffer, offset, index);
                break;
            case bound_stage::fragment:
                encoder->setFragmentBuffer(buffer, offset, index);
                break;
            case bound_stage::object:
                encoder->setObjectBuffer(buffer, offset, index);
                break;
            case bound_stage::mesh:
                encoder->setMeshBuffer(buffer, offset, index);
                break;
            }
        }

        void set_stage_bytes(
            MTL::RenderCommandEncoder* encoder, bound_stage stage, const void* bytes, size_t length, uint32_t index)
        {
            switch (stage)
            {
            case bound_stage::vertex:
                encoder->setVertexBytes(bytes, length, index);
                break;
            case bound_stage::fragment:
                encoder->setFragmentBytes(bytes, length, index);
                break;
            case bound_stage::object:
                encoder->setObjectBytes(bytes, length, index);
                break;
            case bound_stage::mesh:
                encoder->setMeshBytes(bytes, length, index);
                break;
            }
        }

        MTL::Size threads_of(const std::array<uint32_t, 3>& size)
        {
            return MTL::Size{size[0], size[1], size[2]};
        }

        MTL::ResourceUsage usage_of(const mtl_bound_resource& bound)
        {
            return bound.written ? MTL::ResourceUsageRead | MTL::ResourceUsageWrite : MTL::ResourceUsageRead;
        }

        bool same_viewport(const MTL::Viewport& a, const MTL::Viewport& b)
        {
            return a.originX == b.originX && a.originY == b.originY && a.width == b.width && a.height == b.height &&
                   a.znear == b.znear && a.zfar == b.zfar;
        }

        bool same_scissor(const MTL::ScissorRect& a, const MTL::ScissorRect& b)
        {
            return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
        }

        size_t index_size(index_format format)
        {
            return format == index_format::uint16 ? 2 : 4;
        }

        // The highest byte the pipeline's push-constant ranges reach.
        uint32_t push_extent(const pipeline_descriptor& descriptor)
        {
            uint32_t extent = 0;
            for (const push_constant_range& range : descriptor.push_constant_ranges)
            {
                extent = std::max(extent, range.offset + range.size);
            }
            return std::min(extent, push_constant_capacity);
        }
    } // namespace

    // -- Render pass ---------------------------------------------------------

    mtl_render_pass_encoder::mtl_render_pass_encoder(mtl_device& device,
                                                     bool open,
                                                     MTL::RenderCommandEncoder* encoder,
                                                     bool parallel,
                                                     const attachment_formats& formats,
                                                     uint32_t width,
                                                     uint32_t height)
        : m_device(device), m_encoder(encoder), m_formats(formats), m_width(width), m_height(height), m_open(open),
          m_parallel(parallel)
    {
        // The whole target, as Metal starts a pass, until the pass sets its own.
        reset_viewport();
    }

    mtl_render_pass_encoder::~mtl_render_pass_encoder()
    {
        if (!m_ended)
        {
            end();
        }
    }

    bool mtl_render_pass_encoder::inline_recording()
    {
        if (!m_open)
        {
            return false;
        }
        if (!m_parallel || m_secondary)
        {
            return true;
        }
        if (!m_inline_reported)
        {
            m_inline_reported = true;
            LOG_ERR("metal: a pass begun with render_pass_descriptor::parallel takes its draws from secondary "
                    "encoders; a draw-level call recorded on the primary is dropped");
        }
        return false;
    }

    void mtl_render_pass_encoder::tally_draw(uint32_t vertex_count)
    {
        if (m_secondary)
        {
            ++m_tally.draws;
            m_tally.vertices += vertex_count;
            return;
        }
        m_device.note_draws(1, vertex_count, 0, 0);
    }

    void mtl_render_pass_encoder::tally_draw_indexed(uint32_t index_count)
    {
        if (m_secondary)
        {
            ++m_tally.draws_indexed;
            m_tally.indices += index_count;
            return;
        }
        m_device.note_draws(0, 0, 1, index_count);
    }

    void mtl_render_pass_encoder::invalidate_state()
    {
        // Another renderer recorded into the encoder: nothing it holds is
        // known any more, so the next draw sets all it needs again.
        m_bound_state = nullptr;
        m_state_dirty = true;
        m_vertex_bound = {};
        m_fragment_bound = {};
        m_object_bound = {};
        m_mesh_bound = {};
        m_bound_vertex_buffers = {};
        m_bound_vertex_offsets = {};
        m_set = {};
    }

    void mtl_render_pass_encoder::set_parallel_encoder(MTL::ParallelRenderCommandEncoder* encoder)
    {
        m_parallel_encoder = encoder;
    }

    void mtl_render_pass_encoder::set_pass_descriptor(MTL::RenderPassDescriptor* descriptor)
    {
        if (descriptor != nullptr)
        {
            descriptor->retain();
        }
        if (m_pass_descriptor != nullptr)
        {
            m_pass_descriptor->release();
        }
        m_pass_descriptor = descriptor;
    }

    void mtl_render_pass_encoder::reset_viewport()
    {
        m_viewport = MTL::Viewport{0.0, 0.0, static_cast<double>(m_width), static_cast<double>(m_height), 0.0, 1.0};
        m_scissor = MTL::ScissorRect{0, 0, m_width, m_height};
        m_scissor_empty = false;
    }

    void mtl_render_pass_encoder::apply_render_state()
    {
        const pipeline_descriptor& descriptor = m_pipeline->descriptor;
        if (m_pipeline->depth_stencil != nullptr && m_formats.has_depth &&
            m_set.depth_stencil != m_pipeline->depth_stencil)
        {
            m_encoder->setDepthStencilState(m_pipeline->depth_stencil);
            m_set.depth_stencil = m_pipeline->depth_stencil;
        }
        const MTL::CullMode cull = to_mtl_cull_mode(descriptor.rasterizer.cull);
        if (m_set.cull != cull)
        {
            m_encoder->setCullMode(cull);
            m_set.cull = cull;
        }
        const MTL::Winding winding = to_mtl_winding(descriptor.rasterizer.front);
        if (m_set.winding != winding)
        {
            m_encoder->setFrontFacingWinding(winding);
            m_set.winding = winding;
        }
        const MTL::TriangleFillMode fill = to_mtl_fill_mode(descriptor.rasterizer.polygon);
        if (m_set.fill != fill)
        {
            m_encoder->setTriangleFillMode(fill);
            m_set.fill = fill;
        }
        const std::array<float, 3> bias = descriptor.depth_bias.enabled
                                              ? std::array<float, 3>{descriptor.depth_bias.constant,
                                                                     descriptor.depth_bias.slope,
                                                                     descriptor.depth_bias.clamp}
                                              : std::array<float, 3>{0.0f, 0.0f, 0.0f};
        if (m_set.depth_bias != bias)
        {
            m_encoder->setDepthBias(bias[0], bias[1], bias[2]);
            m_set.depth_bias = bias;
        }
        if (!m_set.viewport.has_value() || !same_viewport(*m_set.viewport, m_viewport))
        {
            m_encoder->setViewport(m_viewport);
            m_set.viewport = m_viewport;
        }
        if (!m_set.scissor.has_value() || !same_scissor(*m_set.scissor, m_scissor))
        {
            m_encoder->setScissorRect(m_scissor);
            m_set.scissor = m_scissor;
        }
    }

    void mtl_render_pass_encoder::flush_bindings()
    {
        const uint32_t push_bytes = push_extent(m_pipeline->descriptor);
        const bool mesh = m_pipeline->mesh_pipeline;
        const auto bind_stage = [&](uint32_t indices, stage_bindings& bound, bound_stage stage)
        {
            for (uint32_t group = 0; group < max_bind_groups; ++group)
            {
                const mtl_bind_group* record = m_groups[group];
                if ((indices & (1u << group)) == 0u || record == nullptr ||
                    bound.groups[group] == record->argument_data)
                {
                    continue;
                }
                set_stage_buffer(m_encoder, stage, record->arguments, record->arguments_offset, group);
                bound.groups[group] = record->argument_data;
                // The resources the argument buffer refers to are made
                // resident once per encoder, for every stage and usage they
                // are read with, the structures a traced top-level one names
                // among them.
                std::vector<mtl_bound_resource> traced;
                const std::vector<mtl_bound_resource>* residents = &record->resources;
                if (!record->acceleration_structures.empty())
                {
                    traced = record->resources;
                    m_device.acceleration_structure_residents(*record, traced);
                    residents = &traced;
                }
                for (const mtl_bound_resource& resource : *residents)
                {
                    const MTL::RenderStages stages = render_stages_of(resource, mesh);
                    const MTL::ResourceUsage usage = usage_of(resource);
                    auto [it, added] = m_resident.try_emplace(resource.resource, stages, usage);
                    if (!added)
                    {
                        if ((it->second.first & stages) == stages && (it->second.second & usage) == usage)
                        {
                            continue;
                        }
                        it->second = {it->second.first | stages, it->second.second | usage};
                    }
                    m_encoder->useResource(resource.resource, it->second.second, it->second.first);
                }
            }
            if ((indices & (1u << dynamic_offset_buffer_index)) != 0u && bound.offsets_version != m_offsets_version)
            {
                set_stage_bytes(m_encoder, stage, m_offsets.data(), sizeof(m_offsets), dynamic_offset_buffer_index);
                bound.offsets_version = m_offsets_version;
            }
            if ((indices & (1u << push_constant_buffer_index)) != 0u && push_bytes != 0 &&
                (bound.push_version != m_push_version || bound.push_extent < push_bytes))
            {
                set_stage_bytes(m_encoder, stage, m_push.data(), push_bytes, push_constant_buffer_index);
                bound.push_version = m_push_version;
                bound.push_extent = push_bytes;
            }
        };
        if (mesh)
        {
            if (m_pipeline->object != nullptr)
            {
                bind_stage(m_object_indices, m_object_bound, bound_stage::object);
            }
            bind_stage(m_mesh_indices, m_mesh_bound, bound_stage::mesh);
        }
        else
        {
            bind_stage(m_vertex_indices, m_vertex_bound, bound_stage::vertex);
        }
        if (m_pipeline->fragment != nullptr)
        {
            bind_stage(m_fragment_indices, m_fragment_bound, bound_stage::fragment);
        }
        const size_t slots = std::min<size_t>(m_pipeline->descriptor.vertex_buffers.size(), max_vertex_buffers);
        for (size_t slot = 0; slot < slots; ++slot)
        {
            MTL::Buffer* const source = m_vertex_buffers[slot];
            if (source == nullptr ||
                (m_bound_vertex_buffers[slot] == source && m_bound_vertex_offsets[slot] == m_vertex_offsets[slot]))
            {
                continue;
            }
            const auto index = static_cast<NS::UInteger>(vertex_buffer_base_index + slot);
            if (m_bound_vertex_buffers[slot] == source)
            {
                m_encoder->setVertexBufferOffset(m_vertex_offsets[slot], index);
            }
            else
            {
                m_encoder->setVertexBuffer(source, m_vertex_offsets[slot], index);
            }
            m_bound_vertex_buffers[slot] = source;
            m_bound_vertex_offsets[slot] = m_vertex_offsets[slot];
        }
    }

    void mtl_render_pass_encoder::set_pipeline(pipeline pipeline_handle)
    {
        if (!inline_recording())
        {
            return;
        }
        mtl_pipeline* record = m_device.lookup_pipeline(pipeline_handle);
        if (record == nullptr || record->compute || (record->vertex == nullptr && record->mesh == nullptr))
        {
            LOG_ERR("metal: set_pipeline: %llu is not a live graphics pipeline",
                    static_cast<unsigned long long>(pipeline_handle.id));
            m_pipeline = nullptr;
            return;
        }
        m_pipeline = record;
        m_pipeline_handle = pipeline_handle;
        const pipeline_descriptor& descriptor = record->descriptor;
        m_strides.fill(0);
        for (size_t slot = 0; slot < descriptor.vertex_buffers.size() && slot < m_strides.size(); ++slot)
        {
            // A bound override wins, as on Vulkan; a slot the descriptor
            // leaves to the draw (stride 0) has no other source.
            m_strides[slot] =
                m_bound_strides[slot] != 0 ? m_bound_strides[slot] : descriptor.vertex_buffers[slot].stride;
        }
        // The render state, the pipeline state and the bindings the
        // pipeline's functions read are set at its first draw.
        m_state_dirty = true;
    }

    bool mtl_render_pass_encoder::prepare_draw(bool mesh_launch)
    {
        if (m_pipeline == nullptr || m_scissor_empty)
        {
            return false;
        }
        if (m_pipeline->mesh_pipeline != mesh_launch)
        {
            if (!m_kind_reported)
            {
                m_kind_reported = true;
                LOG_ERR("metal: %s; the draw is dropped",
                        mesh_launch ? "a mesh launch needs a mesh pipeline bound"
                                    : "a mesh pipeline is drawn with draw_mesh_tasks alone");
            }
            return false;
        }
        if (m_state_dirty)
        {
            const mtl_pipeline_variant variant = m_device.pipeline_variant(*m_pipeline, m_formats, m_strides);
            if (variant.state == nullptr)
            {
                m_pipeline = nullptr;
                return false;
            }
            if (variant.state != m_bound_state)
            {
                m_encoder->setRenderPipelineState(variant.state);
                m_bound_state = variant.state;
            }
            m_vertex_indices = variant.vertex_buffer_indices;
            m_fragment_indices = variant.fragment_buffer_indices;
            m_object_indices = variant.object_buffer_indices;
            m_mesh_indices = variant.mesh_buffer_indices;
            m_state_dirty = false;
        }
        apply_render_state();
        flush_bindings();
        return true;
    }

    void mtl_render_pass_encoder::set_vertex_buffer(uint32_t slot,
                                                    buffer buffer_handle,
                                                    size_t offset,
                                                    uint32_t stride_override)
    {
        if (!inline_recording())
        {
            return;
        }
        const mtl_buffer* source = m_device.lookup_buffer(buffer_handle);
        if (source == nullptr || slot >= max_vertex_buffers)
        {
            LOG_ERR("metal: set_vertex_buffer: an unknown buffer or a slot past %u", max_vertex_buffers);
            return;
        }
        // Bound at the next draw, which reads it.
        m_vertex_buffers[slot] = source->buffer;
        m_vertex_offsets[slot] = source->offset + offset;
        m_bound_strides[slot] = stride_override;
        if (m_pipeline != nullptr && slot < m_pipeline->descriptor.vertex_buffers.size())
        {
            const uint32_t stride =
                stride_override != 0 ? stride_override : m_pipeline->descriptor.vertex_buffers[slot].stride;
            if (m_strides[slot] != stride)
            {
                m_strides[slot] = stride;
                m_state_dirty = true;
            }
        }
    }

    void mtl_render_pass_encoder::set_index_buffer(buffer buffer_handle, index_format format)
    {
        if (!inline_recording())
        {
            return;
        }
        const mtl_buffer* source = m_device.lookup_buffer(buffer_handle);
        m_index_buffer = source != nullptr ? source->buffer : nullptr;
        m_index_format = format;
    }

    void mtl_render_pass_encoder::set_bind_group(uint32_t group,
                                                 bind_group bind_group_handle,
                                                 std::span<const uint32_t> dynamic_offsets)
    {
        if (!inline_recording())
        {
            return;
        }
        const mtl_bind_group* record = m_device.lookup_bind_group(bind_group_handle);
        if (record == nullptr || group >= max_bind_groups || dynamic_offsets.size() != record->dynamic_count)
        {
            LOG_ERR("metal: set_bind_group: bind group %llu at slot %u is not live or takes %u dynamic offsets, %zu "
                    "given; not bound",
                    static_cast<unsigned long long>(bind_group_handle.id),
                    group,
                    record != nullptr ? record->dynamic_count : 0u,
                    dynamic_offsets.size());
            return;
        }
        // Bound, with the offsets, at the next draw whose functions read it.
        m_groups[group] = record;
        const auto first = m_offsets.begin() + static_cast<ptrdiff_t>(group * max_dynamic_offsets_per_group);
        if (!dynamic_offsets.empty() && !std::equal(dynamic_offsets.begin(), dynamic_offsets.end(), first))
        {
            std::copy(dynamic_offsets.begin(), dynamic_offsets.end(), first);
            ++m_offsets_version;
        }
    }

    void mtl_render_pass_encoder::push_constants(shader_stages stages, uint32_t offset, uint32_t size, const void* data)
    {
        if (!inline_recording() || data == nullptr)
        {
            return;
        }
        const uint64_t end = static_cast<uint64_t>(offset) + size;
        bool covered = false;
        if (m_pipeline != nullptr)
        {
            for (const push_constant_range& range : m_pipeline->descriptor.push_constant_ranges)
            {
                if (range.stages == stages && offset >= range.offset && end <= uint64_t{range.offset} + range.size)
                {
                    covered = true;
                }
            }
        }
        if (size == 0 || offset % 4u != 0u || size % 4u != 0u || !covered || end > push_constant_capacity)
        {
            if (!m_push_reported)
            {
                m_push_reported = true;
                LOG_ERR("metal: push_constants: %u bytes at offset %u for stages 0x%x do not match a push-constant "
                        "range of the bound pipeline; the push is dropped",
                        size,
                        offset,
                        stages);
            }
            return;
        }
        std::memcpy(m_push.data() + offset, data, size);
        ++m_push_version;
    }

    void mtl_render_pass_encoder::set_viewport(int x, int y, int width, int height)
    {
        if (!inline_recording())
        {
            return;
        }
        // Metal's window origin is the top-left corner and its NDC y points
        // up, which is the engine's convention: the viewport maps as given.
        // Set at the next draw.
        m_viewport = MTL::Viewport{static_cast<double>(x),
                                   static_cast<double>(y),
                                   static_cast<double>(width),
                                   static_cast<double>(height),
                                   0.0,
                                   1.0};
        set_scissor(x, y, width, height);
    }

    void mtl_render_pass_encoder::set_scissor(int x, int y, int width, int height)
    {
        if (!inline_recording())
        {
            return;
        }
        // Metal refuses a rectangle outside the target, and an empty one:
        // the rectangle is clamped, and an empty one drops the draws.
        const int64_t left = std::clamp<int64_t>(x, 0, m_width);
        const int64_t top = std::clamp<int64_t>(y, 0, m_height);
        const int64_t right = std::clamp<int64_t>(int64_t{x} + std::max(width, 0), 0, m_width);
        const int64_t bottom = std::clamp<int64_t>(int64_t{y} + std::max(height, 0), 0, m_height);
        m_scissor_empty = right <= left || bottom <= top;
        if (!m_scissor_empty)
        {
            m_scissor = MTL::ScissorRect{static_cast<NS::UInteger>(left),
                                         static_cast<NS::UInteger>(top),
                                         static_cast<NS::UInteger>(right - left),
                                         static_cast<NS::UInteger>(bottom - top)};
        }
    }

    void mtl_render_pass_encoder::set_stencil_reference(uint32_t reference)
    {
        if (!inline_recording())
        {
            return;
        }
        m_encoder->setStencilReferenceValue(reference);
    }

    void mtl_render_pass_encoder::draw(uint32_t vertex_count,
                                       uint32_t instance_count,
                                       uint32_t first_vertex,
                                       uint32_t first_instance)
    {
        if (!inline_recording())
        {
            return;
        }
        tally_draw(vertex_count);
        if (vertex_count == 0 || instance_count == 0 || !prepare_draw())
        {
            return;
        }
        m_encoder->drawPrimitives(to_mtl_primitive_type(m_pipeline->descriptor.topology),
                                  first_vertex,
                                  vertex_count,
                                  instance_count,
                                  first_instance);
    }

    void mtl_render_pass_encoder::draw_indexed(uint32_t index_count,
                                               uint32_t instance_count,
                                               uint32_t first_index,
                                               int32_t base_vertex,
                                               uint32_t first_instance)
    {
        if (!inline_recording())
        {
            return;
        }
        tally_draw_indexed(index_count);
        if (index_count == 0 || instance_count == 0 || m_index_buffer == nullptr || !prepare_draw())
        {
            return;
        }
        m_encoder->drawIndexedPrimitives(to_mtl_primitive_type(m_pipeline->descriptor.topology),
                                         index_count,
                                         to_mtl_index_type(m_index_format),
                                         m_index_buffer,
                                         first_index * index_size(m_index_format),
                                         instance_count,
                                         base_vertex,
                                         first_instance);
    }

    void mtl_render_pass_encoder::draw_indexed_indirect(buffer indirect_buffer, size_t offset)
    {
        multi_draw_indexed_indirect(indirect_buffer, offset, 1, 20);
    }

    void mtl_render_pass_encoder::multi_draw_indexed_indirect(buffer indirect_buffer,
                                                              size_t offset,
                                                              uint32_t draw_count,
                                                              uint32_t stride)
    {
        if (!inline_recording())
        {
            return;
        }
        const mtl_buffer* source = m_device.lookup_buffer(indirect_buffer);
        if (source == nullptr || m_index_buffer == nullptr || !prepare_draw())
        {
            return;
        }
        // The records are Metal's MTLDrawIndexedPrimitivesIndirectArguments
        // as they are Vulkan's: five 32-bit words in the same order.
        for (uint32_t i = 0; i < draw_count; ++i)
        {
            m_encoder->drawIndexedPrimitives(to_mtl_primitive_type(m_pipeline->descriptor.topology),
                                             to_mtl_index_type(m_index_format),
                                             m_index_buffer,
                                             0,
                                             source->buffer,
                                             source->offset + offset + static_cast<size_t>(i) * stride);
        }
    }

    void mtl_render_pass_encoder::draw_indexed_indirect_count(buffer indirect_buffer,
                                                              size_t offset,
                                                              buffer /*count_buffer*/,
                                                              size_t /*count_offset*/,
                                                              uint32_t max_draw_count,
                                                              uint32_t stride)
    {
        // Metal reads no draw count: every record up to the maximum is
        // issued, as device_features::draw_indirect_count promises the
        // writer, which keeps the ones past the count at zero instances.
        multi_draw_indexed_indirect(indirect_buffer, offset, max_draw_count, stride);
    }

    void mtl_render_pass_encoder::draw_mesh_tasks(uint32_t x, uint32_t y, uint32_t z)
    {
        if (!inline_recording())
        {
            return;
        }
        tally_draw(0);
        if (x == 0 || y == 0 || z == 0 || !prepare_draw(true))
        {
            return;
        }
        m_encoder->drawMeshThreadgroups(
            MTL::Size{x, y, z}, threads_of(m_pipeline->object_threads), threads_of(m_pipeline->mesh_threads));
    }

    void mtl_render_pass_encoder::draw_mesh_tasks_indirect(buffer indirect_buffer,
                                                           size_t offset,
                                                           uint32_t draw_count,
                                                           uint32_t stride)
    {
        if (!inline_recording())
        {
            return;
        }
        const mtl_buffer* source = m_device.lookup_buffer(indirect_buffer);
        if (draw_count == 0 || source == nullptr || source->buffer == nullptr || !prepare_draw(true))
        {
            return;
        }
        // Each record is three threadgroup counts, Metal's
        // MTLDispatchThreadgroupsIndirectArguments as it is Vulkan's; Metal
        // launches one record a call.
        for (uint32_t i = 0; i < draw_count; ++i)
        {
            tally_draw(0);
            m_encoder->drawMeshThreadgroups(source->buffer,
                                            mesh_draw_record_offset(source->offset + offset, i, stride),
                                            threads_of(m_pipeline->object_threads),
                                            threads_of(m_pipeline->mesh_threads));
        }
    }

    void mtl_render_pass_encoder::draw_mesh_tasks_indirect_count(buffer indirect_buffer,
                                                                 size_t offset,
                                                                 buffer /*count_buffer*/,
                                                                 size_t /*count_offset*/,
                                                                 uint32_t max_draw_count,
                                                                 uint32_t stride)
    {
        // Metal reads no draw count: every record up to the maximum is
        // launched, and the writer keeps the ones past the count at zero
        // threadgroups (device_features::draw_indirect_count is off).
        draw_mesh_tasks_indirect(indirect_buffer, offset, max_draw_count, stride);
    }

    std::unique_ptr<render_pass_encoder> mtl_render_pass_encoder::begin_secondary(uint32_t /*lane*/)
    {
        if (!m_open || !m_parallel || m_secondary || m_parallel_encoder == nullptr)
        {
            LOG_ERR("metal: begin_secondary needs an open render pass begun with render_pass_descriptor::parallel");
            return nullptr;
        }
        // A sub-encoder of the pass's parallel encoder: Metal runs them in
        // the order they were made, which is the order execute_secondary
        // splices them in.
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        MTL::RenderCommandEncoder* const encoder = m_parallel_encoder->renderCommandEncoder();
        if (encoder != nullptr)
        {
            encoder->retain();
        }
        pool->release();
        if (encoder == nullptr)
        {
            LOG_ERR("metal: begin_secondary: the parallel encoder gave no render encoder");
            return nullptr;
        }
        auto secondary =
            std::make_unique<mtl_render_pass_encoder>(m_device, true, encoder, false, m_formats, m_width, m_height);
        secondary->m_secondary = true;
        secondary->m_order = m_secondaries_begun++;
        secondary->m_owner = this;
        return secondary;
    }

    void mtl_render_pass_encoder::execute_secondary(render_pass_encoder& secondary)
    {
        auto* const ours = dynamic_cast<mtl_render_pass_encoder*>(&secondary);
        if (ours == nullptr || !ours->m_secondary || ours->m_owner != this || !ours->m_ended || ours->m_executed)
        {
            LOG_ERR("metal: execute_secondary needs an ended secondary encoder of this pass, executed once");
            return;
        }
        if (ours->m_order != m_secondaries_executed)
        {
            LOG_ERR("metal: execute_secondary splices secondaries in the order they were begun; this one runs at "
                    "its own place");
        }
        ours->m_executed = true;
        ++m_secondaries_executed;
        m_device.note_draws(
            ours->m_tally.draws, ours->m_tally.vertices, ours->m_tally.draws_indexed, ours->m_tally.indices);
    }

    void mtl_render_pass_encoder::end()
    {
        if (m_ended)
        {
            return;
        }
        m_ended = true;
        if (m_encoder != nullptr)
        {
            m_encoder->endEncoding();
            m_encoder->release();
            m_encoder = nullptr;
        }
        if (m_parallel_encoder != nullptr)
        {
            m_parallel_encoder->endEncoding();
            m_parallel_encoder->release();
            m_parallel_encoder = nullptr;
        }
        set_pass_descriptor(nullptr);
    }

    // -- Compute pass --------------------------------------------------------

    mtl_compute_pass_encoder::mtl_compute_pass_encoder(mtl_device& device, MTL::ComputeCommandEncoder* encoder)
        : m_device(device), m_encoder(encoder)
    {
    }

    mtl_compute_pass_encoder::~mtl_compute_pass_encoder()
    {
        if (!m_ended)
        {
            end();
        }
    }

    void mtl_compute_pass_encoder::set_pipeline(pipeline pipeline_handle)
    {
        if (m_encoder == nullptr)
        {
            return;
        }
        mtl_pipeline* record = m_device.lookup_pipeline(pipeline_handle);
        if (record == nullptr || !record->compute || record->compute_state == nullptr)
        {
            LOG_ERR("metal: set_pipeline: %llu is not a live compute pipeline",
                    static_cast<unsigned long long>(pipeline_handle.id));
            m_pipeline = nullptr;
            return;
        }
        if (m_pipeline != record)
        {
            m_encoder->setComputePipelineState(record->compute_state);
        }
        m_pipeline = record;
    }

    void mtl_compute_pass_encoder::set_bind_group(uint32_t group,
                                                  bind_group bind_group_handle,
                                                  std::span<const uint32_t> dynamic_offsets)
    {
        if (m_encoder == nullptr)
        {
            return;
        }
        const mtl_bind_group* record = m_device.lookup_bind_group(bind_group_handle);
        if (record == nullptr || group >= max_bind_groups || dynamic_offsets.size() != record->dynamic_count)
        {
            LOG_ERR("metal: set_bind_group: bind group %llu at slot %u is not live or takes %u dynamic offsets, %zu "
                    "given; not bound",
                    static_cast<unsigned long long>(bind_group_handle.id),
                    group,
                    record != nullptr ? record->dynamic_count : 0u,
                    dynamic_offsets.size());
            return;
        }
        // Bound, with the offsets, at the next dispatch whose function reads it.
        m_groups[group] = record;
        const auto first = m_offsets.begin() + static_cast<ptrdiff_t>(group * max_dynamic_offsets_per_group);
        if (!dynamic_offsets.empty() && !std::equal(dynamic_offsets.begin(), dynamic_offsets.end(), first))
        {
            std::copy(dynamic_offsets.begin(), dynamic_offsets.end(), first);
            ++m_offsets_version;
        }
    }

    void mtl_compute_pass_encoder::dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z)
    {
        if (m_encoder == nullptr || m_pipeline == nullptr || group_count_x == 0 || group_count_y == 0 ||
            group_count_z == 0)
        {
            return;
        }
        const uint32_t indices = m_pipeline->compute_buffer_indices;
        for (uint32_t group = 0; group < max_bind_groups; ++group)
        {
            const mtl_bind_group* record = m_groups[group];
            if ((indices & (1u << group)) == 0u || record == nullptr || m_bound_groups[group] == record->argument_data)
            {
                continue;
            }
            m_encoder->setBuffer(record->arguments, record->arguments_offset, group);
            m_bound_groups[group] = record->argument_data;
            std::vector<mtl_bound_resource> traced;
            const std::vector<mtl_bound_resource>* residents = &record->resources;
            if (!record->acceleration_structures.empty())
            {
                traced = record->resources;
                m_device.acceleration_structure_residents(*record, traced);
                residents = &traced;
            }
            for (const mtl_bound_resource& resource : *residents)
            {
                const MTL::ResourceUsage usage = usage_of(resource);
                auto [it, added] = m_resident.try_emplace(resource.resource, usage);
                if (!added)
                {
                    if ((it->second & usage) == usage)
                    {
                        continue;
                    }
                    it->second |= usage;
                }
                m_encoder->useResource(resource.resource, it->second);
            }
        }
        if ((indices & (1u << dynamic_offset_buffer_index)) != 0u && m_bound_offsets_version != m_offsets_version)
        {
            m_encoder->setBytes(m_offsets.data(), sizeof(m_offsets), dynamic_offset_buffer_index);
            m_bound_offsets_version = m_offsets_version;
        }
        // A compute pass takes no push constants: a function that declares
        // the block reads zeros.
        if ((indices & (1u << push_constant_buffer_index)) != 0u && !m_bound_push)
        {
            const std::array<uint8_t, push_constant_capacity> zeros{};
            m_encoder->setBytes(zeros.data(), zeros.size(), push_constant_buffer_index);
            m_bound_push = true;
        }
        const std::array<uint32_t, 3>& size = m_pipeline->workgroup_size;
        m_encoder->dispatchThreadgroups(MTL::Size::Make(group_count_x, group_count_y, group_count_z),
                                        MTL::Size::Make(size[0], size[1], size[2]));
    }

    void mtl_compute_pass_encoder::end()
    {
        if (m_ended)
        {
            return;
        }
        m_ended = true;
        if (m_encoder != nullptr)
        {
            m_encoder->endEncoding();
            m_encoder->release();
            m_encoder = nullptr;
        }
    }

    // -- Command encoder -----------------------------------------------------

    mtl_command_encoder::mtl_command_encoder(mtl_device& device) : m_device(device) {}

    mtl_command_encoder::~mtl_command_encoder()
    {
        if (m_command_buffer != nullptr)
        {
            m_command_buffer->release();
        }
    }

    MTL::CommandBuffer* mtl_command_encoder::command_buffer()
    {
        if (m_command_buffer == nullptr)
        {
            // Autoreleased by the queue: retained here until the device has
            // committed it.
            NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
            m_command_buffer = m_device.queue()->commandBuffer();
            if (m_command_buffer != nullptr)
            {
                m_command_buffer->retain();
            }
            pool->release();
        }
        return m_command_buffer;
    }

    MTL::CommandBuffer* mtl_command_encoder::take_command_buffer()
    {
        MTL::CommandBuffer* const taken = m_command_buffer;
        m_command_buffer = nullptr;
        return taken;
    }

    std::unique_ptr<render_pass_encoder>
    mtl_command_encoder::begin_render_pass(const render_pass_descriptor& descriptor)
    {
        const mtl_render_target* target = m_device.lookup_render_target(descriptor.target);
        if (target == nullptr)
        {
            LOG_ERR("metal: a render pass was begun on an unknown render target");
            return std::make_unique<mtl_render_pass_encoder>(
                m_device, false, nullptr, descriptor.parallel, attachment_formats{}, 0, 0);
        }
        MTL::Texture* drawable = nullptr;
        if (target->swapchain)
        {
            drawable = m_device.acquire_drawable();
            if (drawable == nullptr)
            {
                // Suspended, or no drawable this frame: the pass records nothing.
                return std::make_unique<mtl_render_pass_encoder>(
                    m_device, false, nullptr, descriptor.parallel, attachment_formats{}, 0, 0);
            }
        }
        MTL::CommandBuffer* const commands = command_buffer();
        if (commands == nullptr)
        {
            return std::make_unique<mtl_render_pass_encoder>(
                m_device, false, nullptr, descriptor.parallel, attachment_formats{}, 0, 0);
        }

        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        MTL::RenderPassDescriptor* const pass = MTL::RenderPassDescriptor::renderPassDescriptor();
        const auto describe_color = [&](uint32_t index, MTL::Texture* texture, uint32_t level, uint32_t slice)
        {
            MTL::RenderPassColorAttachmentDescriptor* const color = pass->colorAttachments()->object(index);
            const color_attachment_op& op = descriptor.color[index];
            color->setTexture(texture);
            color->setLevel(level);
            color->setSlice(slice);
            color->setLoadAction(to_mtl_load_action(op.load));
            color->setStoreAction(to_mtl_store_action(op.store));
            color->setClearColor(
                MTL::ClearColor::Make(op.clear_color[0], op.clear_color[1], op.clear_color[2], op.clear_color[3]));
        };
        const auto describe_depth = [&](MTL::Texture* texture, uint32_t level, uint32_t slice)
        {
            MTL::RenderPassDepthAttachmentDescriptor* const depth = pass->depthAttachment();
            depth->setTexture(texture);
            depth->setLevel(level);
            depth->setSlice(slice);
            depth->setLoadAction(to_mtl_load_action(descriptor.depth.load));
            depth->setStoreAction(to_mtl_store_action(descriptor.depth.store));
            depth->setClearDepth(descriptor.depth.clear_depth);
            if (has_mtl_stencil(texture->pixelFormat()))
            {
                MTL::RenderPassStencilAttachmentDescriptor* const stencil = pass->stencilAttachment();
                stencil->setTexture(texture);
                stencil->setLevel(level);
                stencil->setSlice(slice);
                stencil->setLoadAction(to_mtl_load_action(descriptor.depth.load));
                stencil->setStoreAction(to_mtl_store_action(descriptor.depth.store));
                stencil->setClearStencil(descriptor.depth.clear_stencil);
            }
        };
        bool ok = true;
        if (target->swapchain)
        {
            describe_color(0, drawable, 0, 0);
            if (descriptor.use_depth && m_device.swapchain_depth() != nullptr)
            {
                describe_depth(m_device.swapchain_depth(), 0, 0);
            }
        }
        else
        {
            const render_target_descriptor& shape = target->descriptor;
            for (uint32_t i = 0; i < shape.color.size() && i < max_color_attachments; ++i)
            {
                const mtl_texture* texture = m_device.lookup_texture(shape.color[i].texture);
                if (texture == nullptr || texture->texture == nullptr)
                {
                    ok = false;
                    break;
                }
                describe_color(i, texture->texture, shape.color[i].mip_level, shape.color[i].layer);
            }
            if (ok && descriptor.use_depth && shape.with_depth)
            {
                const mtl_texture* texture = m_device.lookup_texture(shape.depth.texture);
                if (texture == nullptr || texture->texture == nullptr)
                {
                    ok = false;
                }
                else
                {
                    describe_depth(texture->texture, shape.depth.mip_level, shape.depth.layer);
                }
            }
        }
        // The extent the pass's viewport and scissor start at and clamp to:
        // the target's, or through a rate map the screen's, since its
        // positions are in screen coordinates.
        uint32_t pass_width = target->descriptor.width;
        uint32_t pass_height = target->descriptor.height;
        if (ok && descriptor.rasterization_rate != nullptr)
        {
            // Null on a device without rate maps: the pass draws one to one.
            MTL::RasterizationRateMap* const rate = m_device.rate_map(*descriptor.rasterization_rate);
            pass->setRasterizationRateMap(rate);
            if (rate != nullptr)
            {
                pass_width = descriptor.rasterization_rate->screen_width;
                pass_height = descriptor.rasterization_rate->screen_height;
            }
        }
        MTL::RenderCommandEncoder* encoder = nullptr;
        MTL::ParallelRenderCommandEncoder* parallel = nullptr;
        if (ok && descriptor.parallel)
        {
            parallel = commands->parallelRenderCommandEncoder(pass);
            if (parallel != nullptr)
            {
                parallel->retain();
            }
        }
        else if (ok)
        {
            encoder = commands->renderCommandEncoder(pass);
            if (encoder != nullptr)
            {
                encoder->retain();
            }
        }
        if (encoder == nullptr && parallel == nullptr)
        {
            pool->release();
            LOG_ERR("metal: a render pass could not be begun (an attachment of its target is not live)");
            return std::make_unique<mtl_render_pass_encoder>(
                m_device, false, nullptr, descriptor.parallel, attachment_formats{}, 0, 0);
        }
        m_device.note_render_pass_opened(descriptor.target);
        const bool use_depth = descriptor.use_depth && (target->swapchain ? m_device.swapchain_depth() != nullptr
                                                                          : target->descriptor.with_depth);
        auto opened = std::make_unique<mtl_render_pass_encoder>(m_device,
                                                                true,
                                                                encoder,
                                                                descriptor.parallel,
                                                                m_device.target_formats(*target, use_depth),
                                                                pass_width,
                                                                pass_height);
        opened->set_parallel_encoder(parallel);
        opened->set_pass_descriptor(pass);
        opened->set_command_buffer(commands);
        pool->release();
        return opened;
    }

    std::unique_ptr<compute_pass_encoder> mtl_command_encoder::begin_compute_pass()
    {
        MTL::CommandBuffer* const commands = command_buffer();
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        MTL::ComputeCommandEncoder* encoder = commands != nullptr ? commands->computeCommandEncoder() : nullptr;
        if (encoder != nullptr)
        {
            encoder->retain();
        }
        pool->release();
        if (encoder == nullptr)
        {
            LOG_ERR("metal: a compute pass could not be begun");
        }
        return std::make_unique<mtl_compute_pass_encoder>(m_device, encoder);
    }

    MTL::BlitCommandEncoder* mtl_command_encoder::blit_encoder()
    {
        MTL::CommandBuffer* const commands = command_buffer();
        return commands != nullptr ? commands->blitCommandEncoder() : nullptr;
    }

    void mtl_command_encoder::build_bottom_level(acceleration_structure target, acceleration_structure_build_mode mode)
    {
        m_device.encode_bottom_level_build(command_buffer(), target, mode);
    }

    void mtl_command_encoder::build_top_level(acceleration_structure target,
                                              std::span<const acceleration_structure_instance> instances,
                                              acceleration_structure_build_mode mode)
    {
        m_device.encode_top_level_build(command_buffer(), target, instances, mode);
    }

    void mtl_command_encoder::compact_acceleration_structure(acceleration_structure target,
                                                             acceleration_structure source)
    {
        m_device.encode_acceleration_structure_compaction(command_buffer(), target, source);
    }

    void mtl_command_encoder::copy_buffer_to_buffer(
        buffer src, size_t src_offset, buffer dst, size_t dst_offset, size_t size)
    {
        const mtl_buffer* from = m_device.lookup_buffer(src);
        const mtl_buffer* to = m_device.lookup_buffer(dst);
        if (from == nullptr || to == nullptr || src_offset + size > from->size || dst_offset + size > to->size)
        {
            LOG_ERR("metal: copy_buffer_to_buffer: unknown buffers or a range past their end");
            return;
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        if (MTL::BlitCommandEncoder* const blit = blit_encoder(); blit != nullptr)
        {
            blit->copyFromBuffer(from->buffer, from->offset + src_offset, to->buffer, to->offset + dst_offset, size);
            blit->endEncoding();
        }
        pool->release();
    }

    void mtl_command_encoder::clear_buffer(buffer buffer_handle, size_t offset, size_t size, uint32_t value)
    {
        const mtl_buffer* target = m_device.lookup_buffer(buffer_handle);
        if (target == nullptr || offset + size > target->size)
        {
            LOG_ERR("metal: clear_buffer: an unknown buffer or a range past its end");
            return;
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        if (MTL::BlitCommandEncoder* const blit = blit_encoder(); blit != nullptr)
        {
            // A blit fills bytes; a pattern of four equal bytes is one.
            const auto byte = static_cast<uint8_t>(value & 0xFFu);
            if (value == byte * 0x01010101u)
            {
                blit->fillBuffer(target->buffer, NS::Range::Make(target->offset + offset, size), byte);
            }
            else
            {
                const std::vector<uint32_t> pattern((size + 3) / 4, value);
                MTL::Buffer* const source =
                    m_device.native_device()->newBuffer(pattern.data(), size, MTL::ResourceStorageModeShared);
                if (source != nullptr)
                {
                    blit->copyFromBuffer(source, 0, target->buffer, target->offset + offset, size);
                    m_device.release_deferred(source);
                }
            }
            blit->endEncoding();
        }
        pool->release();
    }

    void mtl_command_encoder::enter_states(std::span<const texture_state_use> /*uses*/)
    {
        // Metal tracks hazards on every resource of this backend itself.
    }

    void mtl_command_encoder::copy_buffer_to_texture(buffer src,
                                                     size_t src_offset,
                                                     texture dst,
                                                     const texture_copy_region& region)
    {
        const mtl_buffer* from = m_device.lookup_buffer(src);
        const mtl_texture* to = m_device.lookup_texture(dst);
        if (from == nullptr || to == nullptr || to->texture == nullptr)
        {
            LOG_ERR("metal: copy_buffer_to_texture: unknown buffer or texture");
            return;
        }
        const texture_format format = to->descriptor.format;
        const uint32_t block = texture_block_extent(format);
        const size_t row_bytes = static_cast<size_t>((region.width + block - 1) / block) * texel_size_bytes(format);
        const size_t image_bytes = row_bytes * ((region.height + block - 1) / block);
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        if (MTL::BlitCommandEncoder* const blit = blit_encoder(); blit != nullptr)
        {
            blit->copyFromBuffer(from->buffer,
                                 from->offset + src_offset,
                                 row_bytes,
                                 image_bytes,
                                 MTL::Size::Make(region.width, region.height, region.depth),
                                 to->texture,
                                 region.layer,
                                 region.mip_level,
                                 MTL::Origin::Make(region.x, region.y, region.z));
            blit->endEncoding();
        }
        pool->release();
    }

    void mtl_command_encoder::copy_texture_to_buffer(texture src,
                                                     const texture_copy_region& region,
                                                     buffer dst,
                                                     size_t dst_offset)
    {
        const mtl_texture* from = m_device.lookup_texture(src);
        const mtl_buffer* to = m_device.lookup_buffer(dst);
        if (from == nullptr || from->texture == nullptr || to == nullptr)
        {
            LOG_ERR("metal: copy_texture_to_buffer: unknown texture or buffer");
            return;
        }
        const texture_format format = from->descriptor.format;
        const uint32_t block = texture_block_extent(format);
        const size_t row_bytes = static_cast<size_t>((region.width + block - 1) / block) * texel_size_bytes(format);
        const size_t image_bytes = row_bytes * ((region.height + block - 1) / block);
        if (dst_offset + image_bytes * region.depth > to->size)
        {
            LOG_ERR("metal: copy_texture_to_buffer: the region does not fit the buffer");
            return;
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        if (MTL::BlitCommandEncoder* const blit = blit_encoder(); blit != nullptr)
        {
            blit->copyFromTexture(from->texture,
                                  region.layer,
                                  region.mip_level,
                                  MTL::Origin::Make(region.x, region.y, region.z),
                                  MTL::Size::Make(region.width, region.height, region.depth),
                                  to->buffer,
                                  to->offset + dst_offset,
                                  row_bytes,
                                  image_bytes);
            blit->endEncoding();
        }
        pool->release();
    }

    void mtl_command_encoder::push_debug_group(const char* name)
    {
        if (!m_device.debug_labels())
        {
            return;
        }
        if (MTL::CommandBuffer* const commands = command_buffer(); commands != nullptr)
        {
            NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
            commands->pushDebugGroup(NS::String::string(name, NS::UTF8StringEncoding));
            pool->release();
        }
    }

    void mtl_command_encoder::pop_debug_group()
    {
        if (!m_device.debug_labels())
        {
            return;
        }
        if (MTL::CommandBuffer* const commands = command_buffer(); commands != nullptr)
        {
            commands->popDebugGroup();
        }
    }

    void mtl_command_encoder::reset_queries(query_set /*set*/, uint32_t /*first*/, uint32_t /*count*/) {}

    void mtl_command_encoder::write_timestamp(query_set /*set*/, uint32_t /*index*/) {}
} // namespace rendering_engine::gpu::backend::metal
