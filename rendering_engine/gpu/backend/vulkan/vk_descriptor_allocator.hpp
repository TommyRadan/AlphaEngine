// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_descriptor_allocator.hpp
 * @brief The grow-on-demand chain of descriptor pools every bind
 *        group's descriptor sets come from.
 */

#pragma once

#include <vector>

#include <vulkan/vulkan.h>

#include <rendering_engine/gpu/backend/vulkan/vk_negotiate.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    class vk_logical_device;

    // An allocation tries the newest pool, then the older pools that
    // have room since a set was last freed to them, and grows the chain
    // only when none does; sets are freed through @ref free_descriptor_set
    // to the pool recorded on their bind group, a pool left empty is
    // reset, and the whole chain is destroyed at quit, after every
    // descriptor set.
    class vk_descriptor_allocator
    {
    public:
        explicit vk_descriptor_allocator(const vk_logical_device& device);

        // Append one pool to the chain, sized by
        // descriptor_pool_budget_for(chain length). Returns false with
        // an error logged when the driver refuses.
        bool create_descriptor_pool();

        // Allocate one descriptor set of @p layout from the pool chain:
        // the newest pool first, then each older pool that has not
        // refused an allocation since a set was last freed to it, and
        // only when every pool is exhausted
        // (VK_ERROR_OUT_OF_POOL_MEMORY / VK_ERROR_FRAGMENTED_POOL) is a
        // fresh, larger pool appended and the allocation retried once.
        // @p out_pool receives the pool the set came from, which is the
        // only pool it may be freed back to. Returns false, with an error
        // logged, when even the fresh pool refuses.
        bool
        allocate_descriptor_set(VkDescriptorSetLayout layout, VkDescriptorSet& out_set, VkDescriptorPool& out_pool);

        // Free @p set back to @p pool, the pool allocate_descriptor_set
        // returned for it, once no command buffer can reference it. A
        // pool left holding no set is reset, which undoes its
        // fragmentation.
        void free_descriptor_set(VkDescriptorSet set, VkDescriptorPool pool);

        // Pools in the chain.
        uint32_t pool_count() const noexcept
        {
            return static_cast<uint32_t>(m_descriptor_pools.size());
        }

        // Destroy every pool of the chain (and with them any set still
        // allocated from one).
        void destroy();

    private:
        const vk_logical_device& m_device;
        // Tries pool @p index; on success records the set on it.
        VkResult try_allocate(uint32_t index, VkDescriptorSetLayout layout, VkDescriptorSet& out_set);

        std::vector<VkDescriptorPool> m_descriptor_pools;
        // Parallel to m_descriptor_pools.
        descriptor_pool_occupancy m_occupancy;
    };
} // namespace rendering_engine::gpu::backend::vulkan
