// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_barriers.hpp
 * @brief The Vulkan side of the resource-state tracker: the layout,
 *        stages and accesses of each @ref gpu::resource_state, and the
 *        synchronization2 barriers a tracker's transitions become.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include <vulkan/vulkan.h>

#include <rendering_engine/gpu/resource_state.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    // The stages that run while a resource is in a state and the
    // accesses they make: the destination of the barrier that moves it
    // into the state and the source of the one that moves it out, so
    // consecutive barriers always chain.
    struct vk_state_sync
    {
        VkPipelineStageFlags2KHR stages{VK_PIPELINE_STAGE_2_NONE_KHR};
        VkAccessFlags2KHR access{VK_ACCESS_2_NONE_KHR};
    };

    // The union of the stages and accesses of every bit of @p state.
    vk_state_sync state_sync(gpu::resource_state state) noexcept;

    // @p sync as a queue without graphics (a dedicated compute queue)
    // can record it: only the compute, transfer, indirect and host stages
    // and the accesses they make. What the graphics stages of the other
    // queue do on either side is ordered by the semaphores between the
    // two queues' submissions, which carry the memory dependency.
    vk_state_sync compute_queue_sync(vk_state_sync sync) noexcept;

    // The image layout of a texture in @p state, which is a single state.
    VkImageLayout state_layout(gpu::resource_state state) noexcept;

    // What a tracker key names, resolved by the caller of
    // record_transitions: the image and every aspect of its format, or
    // the buffer. A null handle drops the transition (the resource was
    // destroyed while the command buffer was recorded).
    struct vk_image_ref
    {
        VkImage image{VK_NULL_HANDLE};
        VkImageAspectFlags aspect{VK_IMAGE_ASPECT_COLOR_BIT};
    };
    using image_resolver = std::function<vk_image_ref(uint64_t key)>;
    using buffer_resolver = std::function<VkBuffer(uint64_t key)>;
    // The queue family index of a queue kind.
    using queue_family_resolver = std::function<uint32_t(gpu::queue_kind queue)>;

    // Record every batch of @p batches into @p cmd as one
    // vkCmdPipelineBarrier2 each, in order; @p compute_only for a command
    // buffer of a queue without graphics (see compute_queue_sync).
    void record_transitions(PFN_vkCmdPipelineBarrier2KHR pipeline_barrier2,
                            VkCommandBuffer cmd,
                            const std::vector<gpu::transition_batch>& batches,
                            const image_resolver& images,
                            const buffer_resolver& buffers,
                            const queue_family_resolver& families,
                            bool compute_only = false);
} // namespace rendering_engine::gpu::backend::vulkan
