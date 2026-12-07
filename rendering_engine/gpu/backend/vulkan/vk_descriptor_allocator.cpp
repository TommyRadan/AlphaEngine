// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_descriptor_allocator.cpp
 * @brief @c vk_descriptor_allocator: the descriptor pool chain.
 */

#include <rendering_engine/gpu/backend/vulkan/vk_descriptor_allocator.hpp>

#include <algorithm>
#include <array>
#include <cstdint>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_check.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_logical_device.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_negotiate.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    vk_descriptor_allocator::vk_descriptor_allocator(const vk_logical_device& device) : m_device{device} {}

    bool vk_descriptor_allocator::create_descriptor_pool()
    {
        const uint32_t index = static_cast<uint32_t>(m_descriptor_pools.size());
        const descriptor_pool_budget budget = descriptor_pool_budget_for(index);
        std::array<VkDescriptorPoolSize, 7> sizes{};
        sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        sizes[0].descriptorCount = budget.uniform_buffers;
        sizes[1].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        sizes[1].descriptorCount = budget.sampled_images;
        sizes[2].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        sizes[2].descriptorCount = budget.storage_buffers;
        sizes[3].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        sizes[3].descriptorCount = budget.storage_images;
        sizes[4].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        sizes[4].descriptorCount = budget.dynamic_uniform_buffers;
        sizes[5].type = VK_DESCRIPTOR_TYPE_SAMPLER;
        sizes[5].descriptorCount = budget.samplers;
        sizes[6].type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        sizes[6].descriptorCount = budget.acceleration_structures;
        // The acceleration structure type exists only with its extension.
        const uint32_t size_count = m_device.ray_query_enabled() ? 7u : 6u;

        VkDescriptorPoolCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        info.maxSets = budget.max_sets;
        info.poolSizeCount = size_count;
        info.pPoolSizes = sizes.data();
        VkDescriptorPool pool = VK_NULL_HANDLE;
        if (!vk_check(vkCreateDescriptorPool(m_device.handle(), &info, nullptr, &pool), "vkCreateDescriptorPool"))
        {
            return false;
        }
        m_descriptor_pools.push_back(pool);
        m_occupancy.add_pool();
        LOG_INF("Vulkan descriptor pool %u: %u sets (%u uniform buffers, %u dynamic uniform buffers, "
                "%u sampled images, %u samplers, %u storage buffers, %u storage images)",
                index,
                budget.max_sets,
                budget.uniform_buffers,
                budget.dynamic_uniform_buffers,
                budget.sampled_images,
                budget.samplers,
                budget.storage_buffers,
                budget.storage_images);
        return true;
    }

    VkResult
    vk_descriptor_allocator::try_allocate(uint32_t index, VkDescriptorSetLayout layout, VkDescriptorSet& out_set)
    {
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = m_descriptor_pools[index];
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &layout;
        const VkResult r = vkAllocateDescriptorSets(m_device.handle(), &ai, &out_set);
        if (r == VK_SUCCESS)
        {
            m_occupancy.on_allocated(index);
        }
        else
        {
            out_set = VK_NULL_HANDLE;
        }
        return r;
    }

    bool vk_descriptor_allocator::allocate_descriptor_set(VkDescriptorSetLayout layout,
                                                          VkDescriptorSet& out_set,
                                                          VkDescriptorPool& out_pool)
    {
        out_set = VK_NULL_HANDLE;
        out_pool = VK_NULL_HANDLE;
        if (m_descriptor_pools.empty() && !create_descriptor_pool())
        {
            return false;
        }
        // Newest (largest) pool first, then the older ones in turn.
        // Out-of-pool-memory and fragmentation are the two "this pool is
        // full" answers: the pool is skipped until a set is freed to it.
        // Anything else is a real failure.
        for (uint32_t index = pool_count(); index-- > 0;)
        {
            if (!m_occupancy.may_allocate(index))
            {
                continue;
            }
            const VkResult r = try_allocate(index, layout, out_set);
            if (r == VK_SUCCESS)
            {
                out_pool = m_descriptor_pools[index];
                return true;
            }
            if (r != VK_ERROR_OUT_OF_POOL_MEMORY && r != VK_ERROR_FRAGMENTED_POOL)
            {
                vk_check(r, "vkAllocateDescriptorSets");
                return false;
            }
            m_occupancy.on_refused(index);
        }
        // Every pool is full: grow the chain. The fresh pool is larger
        // than any before it, so a refusal from it is not retried.
        if (!create_descriptor_pool())
        {
            return false;
        }
        const uint32_t fresh = pool_count() - 1;
        const VkResult r = try_allocate(fresh, layout, out_set);
        if (r != VK_SUCCESS)
        {
            vk_check(r, "vkAllocateDescriptorSets");
            m_occupancy.on_refused(fresh);
            return false;
        }
        out_pool = m_descriptor_pools[fresh];
        return true;
    }

    void vk_descriptor_allocator::free_descriptor_set(VkDescriptorSet set, VkDescriptorPool pool)
    {
        if (set == VK_NULL_HANDLE || pool == VK_NULL_HANDLE)
        {
            return;
        }
        vk_check(vkFreeDescriptorSets(m_device.handle(), pool, 1, &set), "vkFreeDescriptorSets");
        const auto it = std::find(m_descriptor_pools.begin(), m_descriptor_pools.end(), pool);
        if (it == m_descriptor_pools.end())
        {
            return;
        }
        const uint32_t index = static_cast<uint32_t>(it - m_descriptor_pools.begin());
        if (m_occupancy.on_freed(index))
        {
            // Every set of the pool is back, so a reset frees nothing
            // live and returns the pool to one unfragmented block.
            vk_check(vkResetDescriptorPool(m_device.handle(), pool, 0), "vkResetDescriptorPool");
        }
    }

    void vk_descriptor_allocator::destroy()
    {
        for (VkDescriptorPool pool : m_descriptor_pools)
        {
            if (pool != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorPool(m_device.handle(), pool, nullptr);
            }
        }
        m_descriptor_pools.clear();
        m_occupancy.clear();
    }
} // namespace rendering_engine::gpu::backend::vulkan
