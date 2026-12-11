// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_command_encoder.cpp
 * @brief @c vk_command_encoder: a primary command buffer, the passes
 *        it begins, the declared states it enters, and the copies,
 *        timestamp queries and debug groups recorded outside a pass.
 */

#include <rendering_engine/gpu/backend/vulkan/vk_command_encoder.hpp>

#include <algorithm>
#include <array>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_device.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_translate.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    using gpu::buffer_read_states;
    using gpu::resource_state;
    using gpu::single_subresource;

    namespace
    {
        // True when @p region lies inside @p record and @p size bytes
        // from @p offset stay inside @p buffer; logs the first problem
        // otherwise.
        bool copy_region_fits(const char* where,
                              const vk_texture& record,
                              const texture_copy_region& region,
                              const vk_buffer& buffer,
                              size_t offset)
        {
            if (record.samples > 1)
            {
                LOG_WRN("%s: a multisampled texture cannot be copied", where);
                return false;
            }
            if (region.mip_level >= record.mip_levels || region.layer >= record.array_layers)
            {
                LOG_WRN("%s: level %u / layer %u is outside the texture (%u levels, %u layers)",
                        where,
                        region.mip_level,
                        region.layer,
                        record.mip_levels,
                        record.array_layers);
                return false;
            }
            const uint32_t level_width = std::max(1u, record.width >> region.mip_level);
            const uint32_t level_height = std::max(1u, record.height >> region.mip_level);
            const uint32_t level_depth = std::max(1u, record.depth >> region.mip_level);
            if (region.width == 0 || region.height == 0 || region.depth == 0 ||
                static_cast<uint64_t>(region.x) + region.width > level_width ||
                static_cast<uint64_t>(region.y) + region.height > level_height ||
                static_cast<uint64_t>(region.z) + region.depth > level_depth)
            {
                LOG_WRN("%s: region does not fit level %u", where, region.mip_level);
                return false;
            }
            const size_t bytes = texture_region_bytes(record.format, region);
            if (offset > buffer.size || bytes > buffer.size - offset)
            {
                LOG_WRN("%s: %zu bytes at offset %zu exceed the %zu-byte buffer", where, bytes, offset, buffer.size);
                return false;
            }
            return true;
        }

        VkBufferImageCopy
        make_buffer_image_copy(const vk_texture& record, const texture_copy_region& region, size_t offset)
        {
            VkBufferImageCopy copy{};
            copy.bufferOffset = offset;
            copy.imageSubresource.aspectMask = (record.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0u
                                                   ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                   : VK_IMAGE_ASPECT_COLOR_BIT;
            copy.imageSubresource.mipLevel = region.mip_level;
            copy.imageSubresource.baseArrayLayer = region.layer;
            copy.imageSubresource.layerCount = 1;
            copy.imageOffset = {
                static_cast<int32_t>(region.x), static_cast<int32_t>(region.y), static_cast<int32_t>(region.z)};
            copy.imageExtent = {region.width, region.height, region.depth};
            return copy;
        }
    } // namespace

    // -- vk_command_encoder -----------------------------------------

    vk_command_encoder::vk_command_encoder(vk_device& device, gpu::queue_kind queue) : m_device{device}, m_states{queue}
    {
        // The buffer comes from the device's frame command pool, which
        // hands it out reset and takes it back with the pool reset at
        // the next begin_frame: nothing is allocated or freed per frame
        // once the pool has grown to the frame's encoder count. A null
        // buffer (lost device, failed allocation — logged there) leaves
        // the encoder inert: every pass it begins records nothing.
        m_cmd = queue == gpu::queue_kind::compute ? device.acquire_compute_command_buffer()
                                                  : device.acquire_frame_command_buffer();
        if (m_cmd == VK_NULL_HANDLE)
        {
            return;
        }
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        const VkResult begin_result = vkBeginCommandBuffer(m_cmd, &bi);
        if (begin_result != VK_SUCCESS)
        {
            LOG_ERR("vkBeginCommandBuffer failed: %s", vk_result_to_string(begin_result));
            m_cmd = VK_NULL_HANDLE;
            return;
        }
        m_began = true;
    }

    vk_command_encoder::~vk_command_encoder()
    {
        // An encoder dropped without a submit leaves its buffer to the
        // pool: the reset at the next begin_frame reclaims it along with
        // the frame's submitted one.
        m_cmd = VK_NULL_HANDLE;
        if (m_uses_swapchain_image)
        {
            m_device.note_swapchain_encoder(-1);
        }
    }

    std::unique_ptr<render_pass_encoder> vk_command_encoder::begin_render_pass(const render_pass_descriptor& descriptor)
    {
        auto pass = std::make_unique<vk_render_pass_encoder>(m_device, m_cmd, descriptor, m_states);
        if (!m_uses_swapchain_image && pass->renders_swapchain_image())
        {
            m_uses_swapchain_image = true;
            m_device.note_swapchain_encoder(1);
        }
        return pass;
    }

    std::unique_ptr<compute_pass_encoder> vk_command_encoder::begin_compute_pass()
    {
        return std::make_unique<vk_compute_pass_encoder>(m_device, m_cmd, m_states);
    }

    void
    vk_command_encoder::copy_buffer_to_buffer(buffer src, size_t src_offset, buffer dst, size_t dst_offset, size_t size)
    {
        if (m_cmd == VK_NULL_HANDLE)
        {
            return;
        }
        auto* src_buf = m_device.lookup_buffer(src);
        auto* dst_buf = m_device.lookup_buffer(dst);
        if (src_buf == nullptr || dst_buf == nullptr || src_buf->object == VK_NULL_HANDLE ||
            dst_buf->object == VK_NULL_HANDLE)
        {
            return;
        }
        // Both sides go through this frame slot's copy. A GPU write
        // into a multi-buffered destination reaches that copy alone:
        // the device carries host writes across the copies, not what
        // the GPU wrote (see vk_buffer::region_count).
        m_device.ensure_host_region_current(*src_buf);
        m_states.use_buffer(src.id, buffer_read_states, buffer_read_states, resource_state::copy_src);
        m_states.use_buffer(dst.id, buffer_read_states, buffer_read_states, resource_state::copy_dst);
        m_device.record_transitions(m_cmd, m_states);
        VkBufferCopy region{};
        region.srcOffset = m_device.host_region_offset(*src_buf) + src_offset;
        region.dstOffset = m_device.host_region_offset(*dst_buf) + dst_offset;
        region.size = size;
        vkCmdCopyBuffer(m_cmd, src_buf->object, dst_buf->object, 1, &region);
    }

    void vk_command_encoder::clear_buffer(buffer buffer_handle, size_t offset, size_t size, uint32_t value)
    {
        if (m_cmd == VK_NULL_HANDLE)
        {
            return;
        }
        auto* buf = m_device.lookup_buffer(buffer_handle);
        if (buf == nullptr || buf->object == VK_NULL_HANDLE)
        {
            return;
        }
        // See copy_buffer_to_buffer on a multi-buffered destination.
        m_states.use_buffer(buffer_handle.id, buffer_read_states, buffer_read_states, resource_state::copy_dst);
        m_device.record_transitions(m_cmd, m_states);
        vkCmdFillBuffer(m_cmd, buf->object, m_device.host_region_offset(*buf) + offset, size, value);
    }

    void vk_command_encoder::enter_states(std::span<const texture_state_use> uses)
    {
        // The holds of the previous call have served their purpose if no
        // barrier took them since: those textures may rest again.
        m_states.release_holds();
        if (m_cmd == VK_NULL_HANDLE)
        {
            return;
        }
        for (const texture_state_use& use : uses)
        {
            const vk_texture* tex = m_device.lookup_texture(use.tex);
            if (tex == nullptr)
            {
                continue;
            }
            const gpu::texture_track_desc desc = vk_device::track_desc(*tex);
            if (m_states.use_texture(use.tex.id, desc, {}, use.state))
            {
                m_states.hold_texture(use.tex.id, desc, {});
            }
        }
    }

    void vk_command_encoder::copy_buffer_to_texture(buffer src,
                                                    size_t src_offset,
                                                    texture dst,
                                                    const texture_copy_region& region)
    {
        if (m_cmd == VK_NULL_HANDLE)
        {
            return;
        }
        auto* src_buf = m_device.lookup_buffer(src);
        auto* dst_tex = m_device.lookup_texture(dst);
        if (src_buf == nullptr || src_buf->object == VK_NULL_HANDLE || dst_tex == nullptr ||
            dst_tex->image == VK_NULL_HANDLE)
        {
            LOG_WRN("copy_buffer_to_texture: invalid src buffer / dst texture");
            return;
        }
        if ((dst_tex->usage & texture_usage_copy_dst) == 0u)
        {
            LOG_WRN("copy_buffer_to_texture: the texture was created without texture_usage_copy_dst");
            return;
        }
        if (!copy_region_fits("copy_buffer_to_texture", *dst_tex, region, *src_buf, src_offset))
        {
            return;
        }
        // The buffer is read by the transfer and the copied level and
        // layer of the image written; the barriers order both against
        // their previous uses in the command buffer (host writes before
        // the submission are visible to it without one).
        m_device.ensure_host_region_current(*src_buf);
        m_states.use_buffer(src.id, buffer_read_states, buffer_read_states, resource_state::copy_src);
        m_states.use_texture(dst.id,
                             vk_device::track_desc(*dst_tex),
                             single_subresource(region.mip_level, region.layer),
                             resource_state::copy_dst);
        m_device.record_transitions(m_cmd, m_states);
        const VkBufferImageCopy copy =
            make_buffer_image_copy(*dst_tex, region, m_device.host_region_offset(*src_buf) + src_offset);
        vkCmdCopyBufferToImage(m_cmd, src_buf->object, dst_tex->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    }

    void vk_command_encoder::copy_texture_to_buffer(texture src,
                                                    const texture_copy_region& region,
                                                    buffer dst,
                                                    size_t dst_offset)
    {
        if (m_cmd == VK_NULL_HANDLE)
        {
            return;
        }
        auto* src_tex = m_device.lookup_texture(src);
        auto* dst_buf = m_device.lookup_buffer(dst);
        if (src_tex == nullptr || src_tex->image == VK_NULL_HANDLE || dst_buf == nullptr ||
            dst_buf->object == VK_NULL_HANDLE)
        {
            LOG_WRN("copy_texture_to_buffer: invalid src texture / dst buffer");
            return;
        }
        if ((src_tex->usage & texture_usage_copy_src) == 0u)
        {
            LOG_WRN("copy_texture_to_buffer: the texture was created without texture_usage_copy_src");
            return;
        }
        if (!copy_region_fits("copy_texture_to_buffer", *src_tex, region, *dst_buf, dst_offset))
        {
            return;
        }
        // A host read of the destination (a mapped readback buffer)
        // follows once the queue has finished: the buffer returns to its
        // resting read states, host reads included, before the command
        // buffer ends.
        m_states.use_texture(src.id,
                             vk_device::track_desc(*src_tex),
                             single_subresource(region.mip_level, region.layer),
                             resource_state::copy_src);
        m_states.use_buffer(dst.id, buffer_read_states, buffer_read_states, resource_state::copy_dst);
        m_device.record_transitions(m_cmd, m_states);
        // See copy_buffer_to_buffer on a multi-buffered destination.
        const VkBufferImageCopy copy =
            make_buffer_image_copy(*src_tex, region, m_device.host_region_offset(*dst_buf) + dst_offset);
        vkCmdCopyImageToBuffer(m_cmd, src_tex->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_buf->object, 1, &copy);
    }

    void vk_command_encoder::push_debug_group(const char* name)
    {
        const PFN_vkCmdBeginDebugUtilsLabelEXT begin_label = m_device.cmd_begin_debug_label();
        if (m_cmd == VK_NULL_HANDLE || begin_label == nullptr)
        {
            return;
        }
        VkDebugUtilsLabelEXT label{};
        label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
        label.pLabelName = name != nullptr ? name : "";
        begin_label(m_cmd, &label);
        ++m_debug_label_depth;
    }

    void vk_command_encoder::pop_debug_group()
    {
        const PFN_vkCmdEndDebugUtilsLabelEXT end_label = m_device.cmd_end_debug_label();
        if (m_cmd == VK_NULL_HANDLE || end_label == nullptr || m_debug_label_depth == 0)
        {
            return;
        }
        end_label(m_cmd);
        --m_debug_label_depth;
    }

    void vk_command_encoder::build_bottom_level(acceleration_structure target, acceleration_structure_build_mode mode)
    {
        if (m_cmd != VK_NULL_HANDLE)
        {
            m_device.record_bottom_level_build(m_cmd, target, mode);
        }
    }

    void vk_command_encoder::build_top_level(acceleration_structure target,
                                             std::span<const acceleration_structure_instance> instances,
                                             acceleration_structure_build_mode mode)
    {
        if (m_cmd != VK_NULL_HANDLE)
        {
            m_device.record_top_level_build(m_cmd, target, instances, mode);
        }
    }

    void vk_command_encoder::compact_acceleration_structure(acceleration_structure target,
                                                            acceleration_structure source)
    {
        if (m_cmd != VK_NULL_HANDLE)
        {
            m_device.record_acceleration_structure_compaction(m_cmd, target, source);
        }
    }

    void vk_command_encoder::reset_queries(query_set set, uint32_t first, uint32_t count)
    {
        if (m_cmd == VK_NULL_HANDLE || count == 0)
        {
            return;
        }
        auto* record = m_device.lookup_query_set(set);
        if (record == nullptr || record->pool == VK_NULL_HANDLE)
        {
            return;
        }
        if (first > record->count || count > record->count - first)
        {
            LOG_WRN("reset_queries: %u queries from %u exceed the %u-query set", count, first, record->count);
            return;
        }
        // Must be recorded outside a render pass; the caller resets a
        // frame's queries at its top, before any pass opens.
        vkCmdResetQueryPool(m_cmd, record->pool, first, count);
    }

    void vk_command_encoder::write_timestamp(query_set set, uint32_t index)
    {
        if (m_cmd == VK_NULL_HANDLE)
        {
            return;
        }
        auto* record = m_device.lookup_query_set(set);
        if (record == nullptr || record->pool == VK_NULL_HANDLE)
        {
            return;
        }
        if (index >= record->count)
        {
            LOG_WRN("write_timestamp: query %u of a %u-query set", index, record->count);
            return;
        }
        // Bottom of pipe: the stamp lands once everything recorded
        // before it has executed, which is what a per-pass interval
        // wants.
        vkCmdWriteTimestamp(m_cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, record->pool, index);
    }

    void vk_command_encoder::finish()
    {
        if (m_cmd == VK_NULL_HANDLE)
        {
            return;
        }
        m_states.release_holds();
        m_states.rest_all();
        m_device.record_transitions(m_cmd, m_states);
    }

    VkCommandBuffer vk_command_encoder::release_command_buffer() noexcept
    {
        VkCommandBuffer released = m_cmd;
        m_cmd = VK_NULL_HANDLE;
        m_began = false;
        return released;
    }
} // namespace rendering_engine::gpu::backend::vulkan
