// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_barriers.cpp
 * @brief Resource states as Vulkan layouts, stages and accesses, and
 *        the barriers a resource-state tracker's transitions become.
 */

#include <rendering_engine/gpu/backend/vulkan/vk_barriers.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    namespace
    {
        // Every shader stage a resource can be read or written from:
        // the pre-rasterisation stages (vertex, tessellation, geometry),
        // the fragment and the compute stage.
        constexpr VkPipelineStageFlags2KHR k_shader_stages = VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT_KHR |
                                                             VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR |
                                                             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR;

        vk_state_sync single_state_sync(gpu::resource_state state) noexcept
        {
            using gpu::resource_state;
            switch (state)
            {
            case resource_state::render_target:
                return {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT_KHR,
                        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT_KHR | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT_KHR};
            case resource_state::depth_write:
                // A depth write completes at the late tests; the load op
                // and the early tests touch the attachment first.
                return {VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT_KHR |
                            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT_KHR,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT_KHR |
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT_KHR};
            case resource_state::depth_read:
                return {VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT_KHR |
                            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT_KHR | k_shader_stages,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT_KHR};
            case resource_state::shader_read:
                return {k_shader_stages, VK_ACCESS_2_SHADER_READ_BIT_KHR};
            case resource_state::storage:
                return {k_shader_stages, VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR};
            case resource_state::copy_src:
                return {VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_READ_BIT_KHR};
            case resource_state::copy_dst:
                return {VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR};
            case resource_state::present:
                // The presentation engine reads the image outside the
                // queue: the acquire's semaphore wait (at the
                // colour-attachment stage, which this covers) orders the
                // way in and the render-finished signal (all commands)
                // the way out, so both directions name every stage and
                // no access.
                return {VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT_KHR, VK_ACCESS_2_NONE_KHR};
            case resource_state::vertex_buffer:
                return {VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT_KHR, VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT_KHR};
            case resource_state::index_buffer:
                return {VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT_KHR, VK_ACCESS_2_INDEX_READ_BIT_KHR};
            case resource_state::uniform_buffer:
                return {k_shader_stages, VK_ACCESS_2_UNIFORM_READ_BIT_KHR};
            case resource_state::indirect_buffer:
                return {VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT_KHR, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT_KHR};
            case resource_state::host_read:
                return {VK_PIPELINE_STAGE_2_HOST_BIT_KHR, VK_ACCESS_2_HOST_READ_BIT_KHR};
            case resource_state::shading_rate:
                return {VK_PIPELINE_STAGE_2_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR,
                        VK_ACCESS_2_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR};
            case resource_state::undefined:
                // Nothing was written, but a semaphore wait may guard the
                // image (a swapchain image's acquire, waited at the
                // colour-attachment stage): every stage keeps the first
                // transition chained behind it.
                return {VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT_KHR, VK_ACCESS_2_NONE_KHR};
            default:
                return {};
            }
        }
    } // namespace

    vk_state_sync state_sync(gpu::resource_state state) noexcept
    {
        if (state == gpu::resource_state::undefined)
        {
            return single_state_sync(state);
        }
        vk_state_sync out{};
        auto bits = static_cast<uint32_t>(state);
        while (bits != 0u)
        {
            const uint32_t bit = bits & (~bits + 1u);
            bits &= ~bit;
            const vk_state_sync one = single_state_sync(static_cast<gpu::resource_state>(bit));
            out.stages |= one.stages;
            out.access |= one.access;
        }
        return out;
    }

    VkImageLayout state_layout(gpu::resource_state state) noexcept
    {
        using gpu::resource_state;
        switch (state)
        {
        case resource_state::render_target:
            return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        case resource_state::depth_write:
            return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        case resource_state::depth_read:
            return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        case resource_state::shader_read:
            return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        case resource_state::storage:
            return VK_IMAGE_LAYOUT_GENERAL;
        case resource_state::copy_src:
            return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        case resource_state::copy_dst:
            return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        case resource_state::present:
            return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        case resource_state::shading_rate:
            return VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
        case resource_state::undefined:
        default:
            return VK_IMAGE_LAYOUT_UNDEFINED;
        }
    }

    vk_state_sync compute_queue_sync(vk_state_sync sync) noexcept
    {
        constexpr VkPipelineStageFlags2KHR k_compute_queue_stages =
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT_KHR |
            VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT_KHR | VK_PIPELINE_STAGE_2_COPY_BIT_KHR |
            VK_PIPELINE_STAGE_2_HOST_BIT_KHR | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT_KHR;
        constexpr VkAccessFlags2KHR k_compute_queue_access =
            VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR |
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT_KHR | VK_ACCESS_2_SHADER_STORAGE_READ_BIT_KHR |
            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT_KHR | VK_ACCESS_2_UNIFORM_READ_BIT_KHR |
            VK_ACCESS_2_TRANSFER_READ_BIT_KHR | VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR |
            VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT_KHR | VK_ACCESS_2_HOST_READ_BIT_KHR | VK_ACCESS_2_HOST_WRITE_BIT_KHR |
            VK_ACCESS_2_MEMORY_READ_BIT_KHR | VK_ACCESS_2_MEMORY_WRITE_BIT_KHR;
        sync.stages &= k_compute_queue_stages;
        sync.access =
            sync.stages == VK_PIPELINE_STAGE_2_NONE_KHR ? VK_ACCESS_2_NONE_KHR : sync.access & k_compute_queue_access;
        return sync;
    }

    void record_transitions(PFN_vkCmdPipelineBarrier2KHR pipeline_barrier2,
                            VkCommandBuffer cmd,
                            const std::vector<gpu::transition_batch>& batches,
                            const image_resolver& images,
                            const buffer_resolver& buffers,
                            const queue_family_resolver& families,
                            bool compute_only)
    {
        const auto sync_of = [compute_only](gpu::resource_state state)
        { return compute_only ? compute_queue_sync(state_sync(state)) : state_sync(state); };
        if (cmd == VK_NULL_HANDLE || pipeline_barrier2 == nullptr)
        {
            return;
        }
        std::vector<VkImageMemoryBarrier2KHR> image_barriers;
        std::vector<VkBufferMemoryBarrier2KHR> buffer_barriers;
        for (const gpu::transition_batch& batch : batches)
        {
            image_barriers.clear();
            buffer_barriers.clear();
            for (const gpu::texture_transition& t : batch.textures)
            {
                const vk_image_ref ref = images(t.key);
                if (ref.image == VK_NULL_HANDLE)
                {
                    continue;
                }
                const vk_state_sync src = sync_of(t.before);
                const vk_state_sync dst = sync_of(t.after);
                VkImageMemoryBarrier2KHR b{};
                b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2_KHR;
                b.srcStageMask = src.stages;
                b.srcAccessMask = src.access;
                b.dstStageMask = dst.stages;
                b.dstAccessMask = dst.access;
                // A discard keeps the execution and memory dependency on
                // the previous use (the transition still writes the
                // image) but lets the contents go.
                b.oldLayout = t.discard ? VK_IMAGE_LAYOUT_UNDEFINED : state_layout(t.before);
                b.newLayout = state_layout(t.after);
                const uint32_t src_family = families(t.src_queue);
                const uint32_t dst_family = families(t.dst_queue);
                b.srcQueueFamilyIndex = src_family != dst_family ? src_family : VK_QUEUE_FAMILY_IGNORED;
                b.dstQueueFamilyIndex = src_family != dst_family ? dst_family : VK_QUEUE_FAMILY_IGNORED;
                b.image = ref.image;
                b.subresourceRange.aspectMask = ref.aspect;
                b.subresourceRange.baseMipLevel = t.range.base_mip;
                b.subresourceRange.levelCount = t.range.mip_count;
                b.subresourceRange.baseArrayLayer = t.range.base_layer;
                b.subresourceRange.layerCount = t.range.layer_count;
                image_barriers.push_back(b);
            }
            for (const gpu::buffer_transition& t : batch.buffers)
            {
                const VkBuffer buffer = buffers(t.key);
                if (buffer == VK_NULL_HANDLE)
                {
                    continue;
                }
                const vk_state_sync src = sync_of(t.before);
                const vk_state_sync dst = sync_of(t.after);
                VkBufferMemoryBarrier2KHR b{};
                b.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2_KHR;
                b.srcStageMask = src.stages;
                b.srcAccessMask = src.access;
                b.dstStageMask = dst.stages;
                b.dstAccessMask = dst.access;
                const uint32_t src_family = families(t.src_queue);
                const uint32_t dst_family = families(t.dst_queue);
                b.srcQueueFamilyIndex = src_family != dst_family ? src_family : VK_QUEUE_FAMILY_IGNORED;
                b.dstQueueFamilyIndex = src_family != dst_family ? dst_family : VK_QUEUE_FAMILY_IGNORED;
                b.buffer = buffer;
                b.offset = 0;
                b.size = VK_WHOLE_SIZE;
                buffer_barriers.push_back(b);
            }
            if (image_barriers.empty() && buffer_barriers.empty())
            {
                continue;
            }
            VkDependencyInfoKHR dependency{};
            dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR;
            dependency.bufferMemoryBarrierCount = static_cast<uint32_t>(buffer_barriers.size());
            dependency.pBufferMemoryBarriers = buffer_barriers.data();
            dependency.imageMemoryBarrierCount = static_cast<uint32_t>(image_barriers.size());
            dependency.pImageMemoryBarriers = image_barriers.data();
            pipeline_barrier2(cmd, &dependency);
        }
    }
} // namespace rendering_engine::gpu::backend::vulkan
