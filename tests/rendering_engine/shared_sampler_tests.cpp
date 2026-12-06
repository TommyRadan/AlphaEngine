// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <alpha/config.hpp>

#include <cstdint>
#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_layout_tables.hpp>
#include <rendering_engine/gpu/bind_group.hpp>

#if ALPHA_WITH_VULKAN
#include <rendering_engine/gpu/backend/vulkan/vk_translate.hpp>
#endif

// Texture slots that read through another slot's sampler
// (bind_group_layout_entry::own_sampler off): no sampler binding on any
// backend, and none counted against a stage's sampler limit.

namespace
{
    namespace gpu = rendering_engine::gpu;

    gpu::bind_group_layout_entry entry(uint32_t binding, gpu::binding_kind kind, bool own_sampler = true)
    {
        gpu::bind_group_layout_entry result{};
        result.binding = binding;
        result.kind = kind;
        result.own_sampler = own_sampler;
        return result;
    }

    // A params block, two textures with their own samplers and two that
    // read through the first one's, and a standalone sampler for the
    // second texture.
    gpu::bind_group_layout_descriptor shared_layout()
    {
        gpu::bind_group_layout_descriptor descriptor{};
        descriptor.entries = {entry(3, gpu::binding_kind::uniform_buffer),
                              entry(4, gpu::binding_kind::texture),
                              entry(5, gpu::binding_kind::texture),
                              entry(6, gpu::binding_kind::texture, false),
                              entry(7, gpu::binding_kind::texture, false),
                              entry(5, gpu::binding_kind::sampler)};
        return descriptor;
    }
} // namespace

TEST_CASE("shared samplers: a texture slot has a sampler binding unless it reads through another's")
{
    CHECK(gpu::has_sampler_binding(entry(4, gpu::binding_kind::texture)));
    CHECK_FALSE(gpu::has_sampler_binding(entry(4, gpu::binding_kind::texture, false)));
    // The flag means nothing to the other kinds, which never have one.
    CHECK_FALSE(gpu::has_sampler_binding(entry(4, gpu::binding_kind::sampler)));
    CHECK_FALSE(gpu::has_sampler_binding(entry(4, gpu::binding_kind::storage_texture)));
    CHECK_FALSE(gpu::has_sampler_binding(entry(4, gpu::binding_kind::uniform_buffer)));
    CHECK(gpu::bind_group_layout_entry{}.own_sampler);
}

TEST_CASE("shared samplers: a layout counts one sampler binding per texture slot with its own")
{
    CHECK(gpu::sampler_binding_count(shared_layout()) == 2);
    CHECK(gpu::sampler_binding_count(gpu::bind_group_layout_descriptor{}) == 0);
}

TEST_CASE("shared samplers: direct3d 12 gives a texture without its own sampler no sampler-table slot")
{
    namespace d3d12 = rendering_engine::gpu::backend::d3d12;
    const d3d12::d3d12_layout_tables tables = d3d12::make_layout_tables(shared_layout());
    // The standalone sampler entry takes no slot of its own.
    REQUIRE(tables.slots.size() == 5);
    CHECK(tables.table_size == 5);
    CHECK(tables.sampler_table_size == 2);
    CHECK(tables.slots[1].sampler_slot == 0);
    CHECK(tables.slots[2].sampler_slot == 1);
    CHECK(tables.slots[3].table_slot == 3);
    CHECK(tables.slots[3].sampler_slot == UINT32_MAX);
    CHECK(tables.slots[4].table_slot == 4);
    CHECK(tables.slots[4].sampler_slot == UINT32_MAX);
}

TEST_CASE("shared samplers: with every texture at the default, direct3d 12's tables are as before")
{
    namespace d3d12 = rendering_engine::gpu::backend::d3d12;
    gpu::bind_group_layout_descriptor descriptor{};
    descriptor.entries = {entry(4, gpu::binding_kind::texture), entry(5, gpu::binding_kind::texture)};
    const d3d12::d3d12_layout_tables tables = d3d12::make_layout_tables(descriptor);
    CHECK(tables.table_size == 2);
    CHECK(tables.sampler_table_size == 2);
}

#if ALPHA_WITH_VULKAN
TEST_CASE("shared samplers: vulkan's set layout holds no sampler for a texture without its own")
{
    namespace vulkan = rendering_engine::gpu::backend::vulkan;
    const std::vector<VkDescriptorSetLayoutBinding> bindings = vulkan::to_vk_set_layout_bindings(shared_layout());
    // The block, the two textures each with its sampler, and the two
    // textures without.
    REQUIRE(bindings.size() == 7);
    CHECK(bindings[0].descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
    CHECK(bindings[1].binding == 4);
    CHECK(bindings[1].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
    CHECK(bindings[2].binding == gpu::sampler_binding(4));
    CHECK(bindings[2].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER);
    CHECK(bindings[3].binding == 5);
    CHECK(bindings[4].binding == gpu::sampler_binding(5));
    CHECK(bindings[4].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER);
    CHECK(bindings[5].binding == 6);
    CHECK(bindings[5].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
    CHECK(bindings[6].binding == 7);
    CHECK(bindings[6].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
    for (const VkDescriptorSetLayoutBinding& binding : bindings)
    {
        CHECK(binding.binding != gpu::sampler_binding(6));
        CHECK(binding.binding != gpu::sampler_binding(7));
    }
}
#endif
