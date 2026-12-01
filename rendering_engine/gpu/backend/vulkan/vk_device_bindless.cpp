// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_device_bindless.cpp
 * @brief @c vk_device member functions of the bindless tier: the
 *        descriptor-indexing set that holds every sampled texture and
 *        every sampler (see gpu/bindless.hpp).
 *
 * The set has a @c SAMPLED_IMAGE array and a @c SAMPLER array, both
 * partially bound and update-after-bind, allocated once from a pool of
 * its own. It is registered in the bind-group tables like any other
 * group, so a pipeline lists its layout and a pass binds it through the
 * ordinary @c set_bind_group path. A texture's slot is written when the
 * texture is created and released through the deferred-destroy queue
 * when it is destroyed, so a frame in flight never reads a slot that has
 * been handed to another texture; a sampler's slot is written when the
 * sampler cache creates it and lives as long as the cache entry.
 */

#include <rendering_engine/gpu/backend/vulkan/vk_device.hpp>

#include <array>
#include <bit>
#include <cstdint>

#include <core/log.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    static_assert(shader_bindings::bindless_set == bindless_group &&
                      shader_bindings::bindless_textures == bindless_texture_binding &&
                      shader_bindings::bindless_samplers == bindless_sampler_binding,
                  "shaders/include/bindless.hlsli must name the bindless group the device builds");

    void vk_device::create_bindless_tables()
    {
        if (!m_features.bindless)
        {
            return;
        }
        const VkDevice dev = m_device.handle();

        std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
        bindings[0].binding = bindless_texture_binding;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        bindings[0].descriptorCount = m_limits.max_bindless_textures;
        bindings[0].stageFlags = VK_SHADER_STAGE_ALL;
        bindings[1].binding = bindless_sampler_binding;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        bindings[1].descriptorCount = m_limits.max_bindless_samplers;
        bindings[1].stageFlags = VK_SHADER_STAGE_ALL;

        // Partially bound: only the slots a shader reads must be valid.
        // Update-after-bind and unused-while-pending: a slot is written
        // while command buffers that bind the set are still pending.
        constexpr VkDescriptorBindingFlags binding_flags = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
                                                           VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                                                           VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
        const std::array<VkDescriptorBindingFlags, 2> flags{binding_flags, binding_flags};
        VkDescriptorSetLayoutBindingFlagsCreateInfo flags_info{};
        flags_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
        flags_info.bindingCount = static_cast<uint32_t>(flags.size());
        flags_info.pBindingFlags = flags.data();

        VkDescriptorSetLayoutCreateInfo layout_info{};
        layout_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layout_info.pNext = &flags_info;
        layout_info.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
        layout_info.bindingCount = static_cast<uint32_t>(bindings.size());
        layout_info.pBindings = bindings.data();
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        if (!vk_check(vkCreateDescriptorSetLayout(dev, &layout_info, nullptr, &layout),
                      "vkCreateDescriptorSetLayout (bindless)"))
        {
            LOG_WRN("Vulkan bindless tier disabled: its descriptor-set layout could not be created");
            m_features.bindless = false;
            return;
        }

        std::array<VkDescriptorPoolSize, 2> sizes{};
        sizes[0].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        sizes[0].descriptorCount = m_limits.max_bindless_textures;
        sizes[1].type = VK_DESCRIPTOR_TYPE_SAMPLER;
        sizes[1].descriptorCount = m_limits.max_bindless_samplers;
        VkDescriptorPoolCreateInfo pool_info{};
        pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
        pool_info.maxSets = 1;
        pool_info.poolSizeCount = static_cast<uint32_t>(sizes.size());
        pool_info.pPoolSizes = sizes.data();
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (!vk_check(vkCreateDescriptorPool(dev, &pool_info, nullptr, &m_bindless_pool),
                      "vkCreateDescriptorPool (bindless)"))
        {
            m_bindless_pool = VK_NULL_HANDLE;
        }
        else
        {
            VkDescriptorSetAllocateInfo allocate_info{};
            allocate_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            allocate_info.descriptorPool = m_bindless_pool;
            allocate_info.descriptorSetCount = 1;
            allocate_info.pSetLayouts = &layout;
            if (!vk_check(vkAllocateDescriptorSets(dev, &allocate_info, &set), "vkAllocateDescriptorSets (bindless)"))
            {
                set = VK_NULL_HANDLE;
            }
        }
        if (set == VK_NULL_HANDLE)
        {
            LOG_WRN("Vulkan bindless tier disabled: its descriptor set could not be allocated");
            if (m_bindless_pool != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorPool(dev, m_bindless_pool, nullptr);
                m_bindless_pool = VK_NULL_HANDLE;
            }
            vkDestroyDescriptorSetLayout(dev, layout, nullptr);
            m_features.bindless = false;
            return;
        }

        // In the ordinary tables, with no entries of its own: the layout
        // is destroyed with the rest at quit, and the set goes with its
        // pool (destroy_bindless_tables).
        vk_bind_group_layout layout_record{};
        layout_record.object = layout;
        // The two tables, as the pipelines that bind the group are checked
        // against: every stage may read them.
        bind_group_layout_entry textures{};
        textures.binding = bindless_texture_binding;
        textures.kind = binding_kind::texture;
        textures.stages = shader_stages_all_graphics | shader_stages_compute;
        bind_group_layout_entry samplers{};
        samplers.binding = bindless_sampler_binding;
        samplers.kind = binding_kind::sampler;
        samplers.stages = textures.stages;
        layout_record.descriptor.entries = {textures, samplers};
        m_bindless_layout.id = m_bind_group_layouts.insert(layout_record);
        vk_bind_group group_record{};
        group_record.layout = m_bindless_layout;
        group_record.descriptor_sets[0] = set;
        group_record.pools[0] = m_bindless_pool;
        group_record.set_count = 1;
        m_bindless_group.id = m_bind_groups.insert(group_record);
        m_bindless_set = set;

        m_bindless_textures = gpu::bindless_slot_allocator{m_limits.max_bindless_textures};
        m_bindless_samplers = gpu::bindless_slot_allocator{m_limits.max_bindless_samplers};
        LOG_INF("Vulkan bindless tier: %u texture slots, %u sampler slots",
                m_limits.max_bindless_textures,
                m_limits.max_bindless_samplers);
    }

    void vk_device::destroy_bindless_tables()
    {
        if (m_bindless_pool != VK_NULL_HANDLE)
        {
            LOG_INF("Vulkan bindless tier: at most %u textures and %u samplers were in the tables at once",
                    m_bindless_textures.high_water(),
                    m_bindless_samplers.high_water());
            // Frees the set; the layout went with the resource tables.
            vkDestroyDescriptorPool(m_device.handle(), m_bindless_pool, nullptr);
            m_bindless_pool = VK_NULL_HANDLE;
        }
        m_bindless_set = VK_NULL_HANDLE;
        m_bindless_layout = {};
        m_bindless_group = {};
        m_sampler_bindless_slots.clear();
    }

    bindless_index vk_device::add_bindless_texture(VkImageView view)
    {
        if (m_bindless_set == VK_NULL_HANDLE || view == VK_NULL_HANDLE)
        {
            return invalid_bindless_index;
        }
        const std::lock_guard lock{m_bindless_mutex};
        const bindless_index index = m_bindless_textures.allocate();
        if (index == invalid_bindless_index)
        {
            if (!m_bindless_textures_full_reported)
            {
                m_bindless_textures_full_reported = true;
                LOG_ERR("vk_device: the bindless texture table is full (%u slots); later textures are reachable "
                        "through bind groups only",
                        m_bindless_textures.capacity());
            }
            return invalid_bindless_index;
        }
        VkDescriptorImageInfo image{};
        image.imageView = view;
        image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = m_bindless_set;
        write.dstBinding = bindless_texture_binding;
        write.dstArrayElement = index;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        write.pImageInfo = &image;
        vkUpdateDescriptorSets(m_device.handle(), 1, &write, 0, nullptr);
        return index;
    }

    void vk_device::release_bindless_texture(bindless_index index)
    {
        if (index == invalid_bindless_index)
        {
            return;
        }
        // Deferred like the texture itself: a frame in flight may still
        // read the slot, which must not name another texture until it
        // retires.
        enqueue_destroy(
            [this, index]
            {
                const std::lock_guard lock{m_bindless_mutex};
                m_bindless_textures.release(index);
            });
    }

    void vk_device::add_bindless_sampler(VkSampler sampler)
    {
        if (m_bindless_set == VK_NULL_HANDLE || sampler == VK_NULL_HANDLE)
        {
            return;
        }
        const std::lock_guard lock{m_bindless_mutex};
        const bindless_index index = m_bindless_samplers.allocate();
        if (index == invalid_bindless_index)
        {
            if (!m_bindless_samplers_full_reported)
            {
                m_bindless_samplers_full_reported = true;
                LOG_ERR("vk_device: the bindless sampler table is full (%u slots)", m_bindless_samplers.capacity());
            }
            return;
        }
        VkDescriptorImageInfo image{};
        image.sampler = sampler;
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = m_bindless_set;
        write.dstBinding = bindless_sampler_binding;
        write.dstArrayElement = index;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        write.pImageInfo = &image;
        vkUpdateDescriptorSets(m_device.handle(), 1, &write, 0, nullptr);
        m_sampler_bindless_slots[std::bit_cast<uint64_t>(sampler)] = index;
    }

    bindless_index vk_device::bindless_slot_of(VkSampler sampler) const
    {
        const std::lock_guard lock{m_bindless_mutex};
        const auto found = m_sampler_bindless_slots.find(std::bit_cast<uint64_t>(sampler));
        return found != m_sampler_bindless_slots.end() ? found->second : invalid_bindless_index;
    }

    bind_group_layout vk_device::bindless_bind_group_layout() const noexcept
    {
        return m_bindless_layout;
    }

    bind_group vk_device::bindless_bind_group() const noexcept
    {
        return m_bindless_group;
    }

    bindless_index vk_device::texture_bindless_index(texture texture_handle) const
    {
        const vk_texture* record = m_textures.lookup(texture_handle.id);
        return record != nullptr ? record->bindless_slot : invalid_bindless_index;
    }

    bindless_index vk_device::texture_sampler_bindless_index(texture texture_handle) const
    {
        const vk_texture* record = m_textures.lookup(texture_handle.id);
        return record != nullptr ? bindless_slot_of(record->default_sampler) : invalid_bindless_index;
    }

    bindless_index vk_device::sampler_bindless_index(sampler sampler_handle) const
    {
        const vk_sampler* record = m_samplers.lookup(sampler_handle.id);
        return record != nullptr ? bindless_slot_of(record->object) : invalid_bindless_index;
    }
} // namespace rendering_engine::gpu::backend::vulkan
