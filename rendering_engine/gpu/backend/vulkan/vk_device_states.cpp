// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_device_states.cpp
 * @brief @c vk_device's resource states: the tracker keys and
 *        descriptions of its textures, buffers and swapchain images,
 *        and the barriers around a render pass, a compute binding or
 *        a copy.
 */

#include <rendering_engine/gpu/backend/vulkan/vk_device.hpp>

#include <rendering_engine/gpu/backend/vulkan/vk_barriers.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    namespace
    {
        // A handle id carries its generation in the upper 32 bits and
        // never reaches these tags, which name what has no handle.
        constexpr uint64_t k_key_tag_mask = 0xFFFF000000000000ull;
        constexpr uint64_t k_swapchain_image_tag = 0xFFFF000000000000ull;
        constexpr uint64_t k_swapchain_depth_tag = 0xFFFE000000000000ull;

        bool discards(load_op op) noexcept
        {
            return op != load_op::load;
        }
    } // namespace

    gpu::texture_track_desc vk_device::track_desc(const vk_texture& tex) noexcept
    {
        return {tex.mip_levels, tex.array_layers, tex.resting, tex.resting};
    }

    uint64_t vk_device::swapchain_image_key(uint32_t index) noexcept
    {
        return k_swapchain_image_tag | index;
    }

    uint64_t vk_device::swapchain_depth_key(uint32_t slot) noexcept
    {
        return k_swapchain_depth_tag | slot;
    }

    void vk_device::record_transitions(VkCommandBuffer cmd, gpu::resource_state_tracker& states)
    {
        const std::vector<gpu::transition_batch> batches = states.take();
        if (batches.empty() || cmd == VK_NULL_HANDLE)
        {
            return;
        }
        const auto images = [this](uint64_t key) -> vk_image_ref
        {
            const uint64_t tag = key & k_key_tag_mask;
            const auto index = static_cast<uint32_t>(key & ~k_key_tag_mask);
            if (tag == k_swapchain_image_tag)
            {
                return {m_swapchain.image(index), VK_IMAGE_ASPECT_COLOR_BIT};
            }
            if (tag == k_swapchain_depth_tag)
            {
                return {m_swapchain.depth_image(index), m_swapchain.depth_aspect()};
            }
            const vk_texture* tex = m_textures.lookup(key);
            return tex != nullptr ? vk_image_ref{tex->image, tex->aspect} : vk_image_ref{};
        };
        const auto buffers = [this](uint64_t key) -> VkBuffer
        {
            const vk_buffer* buf = m_buffers.lookup(key);
            return buf != nullptr ? buf->object : VK_NULL_HANDLE;
        };
        // One queue family serves every queue kind until an async
        // compute or transfer queue exists, so ownership transfers
        // translate to plain barriers.
        const auto families = [this](gpu::queue_kind) { return m_physical_device.graphics_queue_family(); };
        vulkan::record_transitions(m_device.cmd_pipeline_barrier2(),
                                   cmd,
                                   batches,
                                   images,
                                   buffers,
                                   families,
                                   records_for_compute_only_queue(states));
    }

    void vk_device::transition_render_pass_attachments(VkCommandBuffer cmd,
                                                       gpu::resource_state_tracker& states,
                                                       const vk_render_target& target,
                                                       const render_pass_descriptor& descriptor,
                                                       bool use_depth,
                                                       bool use_shading_rate_image)
    {
        // Nothing can be sampled while it is an attachment, and nothing
        // can be transitioned once the pass is open: whatever an earlier
        // pass or dispatch of this command buffer left out of rest goes
        // back now, in the same barrier that opens this pass's
        // attachments (an attachment of the previous pass that this one
        // loads stays an attachment, ordered write after write).
        states.rest_all();
        if (target.is_swapchain)
        {
            const uint32_t image = m_swapchain.current_image_index();
            states.use_texture(swapchain_image_key(image),
                               m_swapchain.image_track_desc(image),
                               {},
                               gpu::resource_state::render_target,
                               discards(descriptor.color[0].load));
            m_swapchain.note_image_used(image);
            if (use_depth)
            {
                const uint32_t slot = m_frame.frame_slot();
                states.use_texture(swapchain_depth_key(slot),
                                   m_swapchain.depth_track_desc(slot),
                                   {},
                                   gpu::resource_state::depth_write,
                                   discards(descriptor.depth.load));
                m_swapchain.note_depth_used(slot);
            }
        }
        else
        {
            for (size_t i = 0; i < target.color.size() && i < max_color_attachments; ++i)
            {
                const vk_attachment& attachment = target.color[i];
                if (const vk_texture* tex = m_textures.lookup(attachment.tex.id))
                {
                    states.use_texture(attachment.tex.id,
                                       track_desc(*tex),
                                       gpu::single_subresource(attachment.mip_level, attachment.layer),
                                       gpu::resource_state::render_target,
                                       discards(descriptor.color[i].load));
                }
            }
            if (use_depth)
            {
                if (const vk_texture* tex = m_textures.lookup(target.depth.tex.id))
                {
                    states.use_texture(target.depth.tex.id,
                                       track_desc(*tex),
                                       gpu::single_subresource(target.depth.mip_level, target.depth.layer),
                                       gpu::resource_state::depth_write,
                                       discards(descriptor.depth.load));
                }
            }
        }
        // The shading rate image is read, at its one level, by the
        // pass's rasterisation.
        if (use_shading_rate_image)
        {
            if (const vk_texture* tex = m_textures.lookup(descriptor.shading_rate_image.id))
            {
                states.use_texture(descriptor.shading_rate_image.id,
                                   track_desc(*tex),
                                   gpu::single_subresource(0, 0),
                                   gpu::resource_state::shading_rate);
            }
        }
        record_transitions(cmd, states);
    }

    void vk_device::transition_compute_bindings(VkCommandBuffer cmd,
                                                gpu::resource_state_tracker& states,
                                                const vk_bind_group& group)
    {
        for (const binding_value& entry : group.entries)
        {
            switch (entry.kind)
            {
            case binding_kind::storage_texture:
                if (const vk_texture* tex = m_textures.lookup(entry.texture_value.id))
                {
                    // The descriptor names one level, every layer.
                    states.use_texture(
                        entry.texture_value.id,
                        track_desc(*tex),
                        gpu::subresource_range{entry.storage_level, 1, 0, gpu::subresource_range::remaining},
                        gpu::resource_state::storage);
                }
                break;
            case binding_kind::texture:
                if (const vk_texture* tex = m_textures.lookup(entry.texture_value.id))
                {
                    states.use_texture(entry.texture_value.id, track_desc(*tex), {}, gpu::resource_state::shader_read);
                }
                break;
            case binding_kind::storage_buffer:
                if (m_buffers.lookup(entry.buffer_value.id) != nullptr)
                {
                    states.use_buffer(entry.buffer_value.id,
                                      gpu::buffer_read_states,
                                      gpu::buffer_read_states,
                                      gpu::resource_state::storage);
                }
                break;
            case binding_kind::uniform_buffer:
                if (m_buffers.lookup(entry.buffer_value.id) != nullptr)
                {
                    states.use_buffer(entry.buffer_value.id,
                                      gpu::buffer_read_states,
                                      gpu::buffer_read_states,
                                      gpu::resource_state::uniform_buffer);
                }
                break;
            case binding_kind::sampler:
            case binding_kind::acceleration_structure:
                // A structure's builds carry their own barriers.
                break;
            }
        }
        record_transitions(cmd, states);
    }
} // namespace rendering_engine::gpu::backend::vulkan
