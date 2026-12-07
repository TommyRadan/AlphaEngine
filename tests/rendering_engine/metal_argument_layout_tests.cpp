// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>

#include <rendering_engine/gpu/backend/metal/mtl_argument_layout.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace metal = rendering_engine::gpu::backend::metal;

    gpu::bind_group_layout_entry entry(uint32_t binding, gpu::binding_kind kind, bool dynamic = false)
    {
        gpu::bind_group_layout_entry result{};
        result.binding = binding;
        result.kind = kind;
        result.has_dynamic_offset = dynamic;
        return result;
    }

    gpu::bind_group_layout_entry texture_without_sampler(uint32_t binding)
    {
        gpu::bind_group_layout_entry result = entry(binding, gpu::binding_kind::texture);
        result.own_sampler = false;
        return result;
    }
} // namespace

TEST_CASE("metal argument layout: slots take members in binding order, a texture two")
{
    gpu::bind_group_layout_descriptor descriptor{};
    descriptor.entries = {entry(3, gpu::binding_kind::storage_buffer),
                          entry(1, gpu::binding_kind::texture),
                          entry(0, gpu::binding_kind::uniform_buffer),
                          entry(1, gpu::binding_kind::sampler),
                          entry(5, gpu::binding_kind::storage_texture)};
    std::string error;
    const std::optional<metal::argument_layout> layout = metal::make_argument_layout(descriptor, error);
    REQUIRE(layout.has_value());
    REQUIRE(layout->slots.size() == 4);
    CHECK(layout->member_count == 5);

    CHECK(layout->slots[0].binding == 0);
    CHECK(layout->slots[0].member == 0);
    CHECK(layout->slots[1].binding == 1);
    CHECK(layout->slots[1].kind == gpu::binding_kind::texture);
    CHECK(layout->slots[1].member == 1);
    CHECK(layout->slots[1].has_sampler);
    CHECK(layout->slots[1].sampler_member == 2);
    CHECK(layout->slots[2].binding == 3);
    CHECK(layout->slots[2].member == 3);
    CHECK(layout->slots[3].binding == 5);
    CHECK(layout->slots[3].member == 4);
}

TEST_CASE("metal argument layout: dynamic offsets are numbered within the group, up to eight")
{
    gpu::bind_group_layout_descriptor descriptor{};
    descriptor.entries = {entry(2, gpu::binding_kind::uniform_buffer, true),
                          entry(0, gpu::binding_kind::uniform_buffer, true),
                          entry(1, gpu::binding_kind::storage_buffer)};
    std::string error;
    std::optional<metal::argument_layout> layout = metal::make_argument_layout(descriptor, error);
    REQUIRE(layout.has_value());
    CHECK(layout->dynamic_count == 2);
    CHECK(layout->slots[0].dynamic_offset);
    CHECK(layout->slots[0].dynamic_index == 0);
    CHECK_FALSE(layout->slots[1].dynamic_offset);
    CHECK(layout->slots[2].dynamic_index == 1);

    descriptor.entries.clear();
    for (uint32_t binding = 0; binding <= metal::max_dynamic_offsets_per_group; ++binding)
    {
        descriptor.entries.push_back(entry(binding, gpu::binding_kind::uniform_buffer, true));
    }
    layout = metal::make_argument_layout(descriptor, error);
    CHECK_FALSE(layout.has_value());
    CHECK_FALSE(error.empty());
}

TEST_CASE("metal argument layout: an empty layout has no members")
{
    std::string error;
    const std::optional<metal::argument_layout> layout = metal::make_argument_layout({}, error);
    REQUIRE(layout.has_value());
    CHECK(layout->member_count == 0);
    CHECK(layout->slots.empty());
}

TEST_CASE("metal argument layout: a texture without its own sampler takes one member")
{
    gpu::bind_group_layout_descriptor descriptor{};
    descriptor.entries = {entry(4, gpu::binding_kind::texture), texture_without_sampler(6), texture_without_sampler(7)};
    std::string error;
    const std::optional<metal::argument_layout> layout = metal::make_argument_layout(descriptor, error);
    REQUIRE(layout.has_value());
    REQUIRE(layout->slots.size() == 3);
    CHECK(layout->member_count == 4);
    CHECK(layout->slots[0].has_sampler);
    CHECK(layout->slots[0].sampler_member == 1);
    CHECK_FALSE(layout->slots[1].has_sampler);
    CHECK(layout->slots[1].member == 2);
    CHECK_FALSE(layout->slots[2].has_sampler);
    CHECK(layout->slots[2].member == 3);
}

TEST_CASE("metal argument layout: an acceleration structure takes one member and no sampler")
{
    gpu::bind_group_layout_descriptor descriptor{};
    gpu::bind_group_layout_entry results{};
    results.binding = 0;
    results.kind = gpu::binding_kind::storage_buffer;
    gpu::bind_group_layout_entry structure{};
    structure.binding = 1;
    structure.kind = gpu::binding_kind::acceleration_structure;
    descriptor.entries = {structure, results};
    std::string error;
    const std::optional<metal::argument_layout> layout = metal::make_argument_layout(descriptor, error);
    REQUIRE(layout.has_value());
    REQUIRE(layout->slots.size() == 2);
    CHECK(layout->slots[1].kind == gpu::binding_kind::acceleration_structure);
    CHECK(layout->slots[1].member == 1);
    CHECK_FALSE(layout->slots[1].has_sampler);
    CHECK(layout->member_count == 2);
}

TEST_CASE("metal argument layout: an acceleration structure member read through a pointer is held directly")
{
    // What SPIRV-Cross 1.3.296 emits for a structure in an argument buffer.
    const std::string pointer_form = "struct spvDescriptorSetBuffer0\n"
                                     "{\n"
                                     "    device type_RWStructuredBuffer_uint* hits [[id(0)]];\n"
                                     "    constant raytracing::acceleration_structure<raytracing::instancing>* scene "
                                     "[[id(1)]];\n"
                                     "};\n"
                                     "    q.reset(r, (*spvDescriptorSet0.scene), 255u, p);\n"
                                     "    q.reset(r, (*spvDescriptorSet0.scene_two), 255u, p);\n";
    // What newer releases emit, and what a bind group writes: the
    // structure itself, read directly.
    const std::string direct_form = "struct spvDescriptorSetBuffer0\n"
                                    "{\n"
                                    "    device type_RWStructuredBuffer_uint* hits [[id(0)]];\n"
                                    "    raytracing::acceleration_structure<raytracing::instancing> scene [[id(1)]];\n"
                                    "};\n"
                                    "    q.reset(r, spvDescriptorSet0.scene, 255u, p);\n"
                                    "    q.reset(r, (*spvDescriptorSet0.scene_two), 255u, p);\n";
    CHECK(metal::inline_acceleration_structure_members(pointer_form) == direct_form);
    // The direct form, and source with no structure, stay as they are.
    CHECK(metal::inline_acceleration_structure_members(direct_form) == direct_form);
    const std::string plain = "struct spvDescriptorSetBuffer0 { device float* data [[id(0)]]; };\n";
    CHECK(metal::inline_acceleration_structure_members(plain) == plain);
}
