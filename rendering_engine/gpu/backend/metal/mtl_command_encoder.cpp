// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/metal/mtl_command_encoder.hpp>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <vector>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_device.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_translate.hpp>

namespace rendering_engine::gpu::backend::metal
{
    // -- Render pass ---------------------------------------------------------

    mtl_render_pass_encoder::mtl_render_pass_encoder(mtl_device& device,
                                                     bool open,
                                                     MTL::RenderCommandEncoder* encoder,
                                                     bool parallel)
        : m_device(device), m_encoder(encoder), m_open(open), m_parallel(parallel)
    {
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

    mtl_render_pass_encoder::~mtl_render_pass_encoder()
    {
        if (!m_ended)
        {
            end();
        }
    }

    void mtl_render_pass_encoder::set_pipeline(pipeline /*pipeline_handle*/) {}

    void mtl_render_pass_encoder::set_vertex_buffer(uint32_t /*slot*/,
                                                    buffer /*buffer_handle*/,
                                                    size_t /*offset*/,
                                                    uint32_t /*stride_override*/)
    {
    }

    void mtl_render_pass_encoder::set_index_buffer(buffer /*buffer_handle*/, index_format /*format*/) {}

    void mtl_render_pass_encoder::set_bind_group(uint32_t /*group*/,
                                                 bind_group /*bind_group_handle*/,
                                                 std::span<const uint32_t> /*dynamic_offsets*/)
    {
    }

    void mtl_render_pass_encoder::push_constants(shader_stages /*stages*/,
                                                 uint32_t /*offset*/,
                                                 uint32_t /*size*/,
                                                 const void* /*data*/)
    {
    }

    void mtl_render_pass_encoder::set_viewport(int /*x*/, int /*y*/, int /*width*/, int /*height*/) {}

    void mtl_render_pass_encoder::set_scissor(int /*x*/, int /*y*/, int /*width*/, int /*height*/) {}

    void mtl_render_pass_encoder::set_stencil_reference(uint32_t /*reference*/) {}

    void mtl_render_pass_encoder::draw(uint32_t vertex_count,
                                       uint32_t /*instance_count*/,
                                       uint32_t /*first_vertex*/,
                                       uint32_t /*first_instance*/)
    {
        if (inline_recording())
        {
            tally_draw(vertex_count);
        }
    }

    void mtl_render_pass_encoder::draw_indexed(uint32_t index_count,
                                               uint32_t /*instance_count*/,
                                               uint32_t /*first_index*/,
                                               int32_t /*base_vertex*/,
                                               uint32_t /*first_instance*/)
    {
        if (inline_recording())
        {
            tally_draw_indexed(index_count);
        }
    }

    void mtl_render_pass_encoder::draw_indexed_indirect(buffer /*indirect_buffer*/, size_t /*offset*/) {}

    void mtl_render_pass_encoder::multi_draw_indexed_indirect(buffer /*indirect_buffer*/,
                                                              size_t /*offset*/,
                                                              uint32_t /*draw_count*/,
                                                              uint32_t /*stride*/)
    {
    }

    void mtl_render_pass_encoder::draw_indexed_indirect_count(buffer /*indirect_buffer*/,
                                                              size_t /*offset*/,
                                                              buffer /*count_buffer*/,
                                                              size_t /*count_offset*/,
                                                              uint32_t /*max_draw_count*/,
                                                              uint32_t /*stride*/)
    {
    }

    std::unique_ptr<render_pass_encoder> mtl_render_pass_encoder::begin_secondary(uint32_t /*lane*/)
    {
        if (!m_open || !m_parallel || m_secondary)
        {
            LOG_ERR("metal: begin_secondary needs an open render pass begun with render_pass_descriptor::parallel");
            return nullptr;
        }
        // A secondary records the pass's draws, which the device does not
        // encode; it shares nothing with the pass.
        auto secondary = std::make_unique<mtl_render_pass_encoder>(m_device, true, nullptr, false);
        secondary->m_secondary = true;
        return secondary;
    }

    void mtl_render_pass_encoder::execute_secondary(render_pass_encoder& secondary)
    {
        auto* const ours = dynamic_cast<mtl_render_pass_encoder*>(&secondary);
        if (ours == nullptr || !ours->m_secondary || !ours->m_ended || ours->m_executed)
        {
            LOG_ERR("metal: execute_secondary needs an ended secondary encoder of this pass, executed once");
            return;
        }
        ours->m_executed = true;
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
    }

    // -- Compute pass --------------------------------------------------------

    void mtl_compute_pass_encoder::set_pipeline(pipeline /*pipeline_handle*/) {}

    void mtl_compute_pass_encoder::set_bind_group(uint32_t /*group*/,
                                                  bind_group /*bind_group_handle*/,
                                                  std::span<const uint32_t> /*dynamic_offsets*/)
    {
    }

    void mtl_compute_pass_encoder::dispatch(uint32_t /*group_count_x*/,
                                            uint32_t /*group_count_y*/,
                                            uint32_t /*group_count_z*/)
    {
    }

    void mtl_compute_pass_encoder::end() {}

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
            m_command_buffer = m_device.queue()->commandBuffer();
            if (m_command_buffer != nullptr)
            {
                m_command_buffer->retain();
            }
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
            return std::make_unique<mtl_render_pass_encoder>(m_device, false, nullptr, descriptor.parallel);
        }
        MTL::Texture* drawable = nullptr;
        if (target->swapchain)
        {
            drawable = m_device.acquire_drawable();
            if (drawable == nullptr)
            {
                // Suspended, or no drawable this frame: the pass records nothing.
                return std::make_unique<mtl_render_pass_encoder>(m_device, false, nullptr, descriptor.parallel);
            }
        }
        MTL::CommandBuffer* const commands = command_buffer();
        if (commands == nullptr)
        {
            return std::make_unique<mtl_render_pass_encoder>(m_device, false, nullptr, descriptor.parallel);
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
        MTL::RenderCommandEncoder* const encoder = ok ? commands->renderCommandEncoder(pass) : nullptr;
        if (encoder != nullptr)
        {
            encoder->retain();
        }
        pool->release();
        if (encoder == nullptr)
        {
            LOG_ERR("metal: a render pass could not be begun (an attachment of its target is not live)");
            return std::make_unique<mtl_render_pass_encoder>(m_device, false, nullptr, descriptor.parallel);
        }
        m_device.note_render_pass_opened(descriptor.target);
        return std::make_unique<mtl_render_pass_encoder>(m_device, true, encoder, descriptor.parallel);
    }

    std::unique_ptr<compute_pass_encoder> mtl_command_encoder::begin_compute_pass()
    {
        return std::make_unique<mtl_compute_pass_encoder>();
    }

    MTL::BlitCommandEncoder* mtl_command_encoder::blit_encoder()
    {
        MTL::CommandBuffer* const commands = command_buffer();
        return commands != nullptr ? commands->blitCommandEncoder() : nullptr;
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
            blit->copyFromBuffer(from->buffer, src_offset, to->buffer, dst_offset, size);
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
                blit->fillBuffer(target->buffer, NS::Range::Make(offset, size), byte);
            }
            else
            {
                const std::vector<uint32_t> pattern((size + 3) / 4, value);
                MTL::Buffer* const source =
                    m_device.native_device()->newBuffer(pattern.data(), size, MTL::ResourceStorageModeShared);
                if (source != nullptr)
                {
                    blit->copyFromBuffer(source, 0, target->buffer, offset, size);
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
                                 src_offset,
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
                                  dst_offset,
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
