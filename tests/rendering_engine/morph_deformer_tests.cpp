// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/morph_targets.hpp>
#include <core/math/aabb.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/morph_deformer.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <tests/support/test_support.hpp>

TEST_CASE("morph deformer: the parameters and weight entries match the kernel's layouts")
{
    using rendering_engine::gpu_morph_params;
    using rendering_engine::gpu_morph_weight;
    CHECK(offsetof(gpu_morph_params, vertex_count) == 0);
    CHECK(offsetof(gpu_morph_params, stride_words) == 4);
    CHECK(offsetof(gpu_morph_params, first_weight) == 8);
    CHECK(offsetof(gpu_morph_params, weight_count) == 12);
    CHECK(offsetof(gpu_morph_weight, target) == 0);
    CHECK(offsetof(gpu_morph_weight, weight) == 4);
    // The kernel reads the normal and the tangent at these words of a record.
    CHECK(assets::morph_normal_offset == 5 * sizeof(uint32_t));
    CHECK(assets::morph_tangent_offset == 8 * sizeof(uint32_t));
}

TEST_CASE("morph deformer: the offsets are packed per target, per vertex, as position, normal and tangent")
{
    assets::mesh_data mesh = assets::mesh_generators::generate(assets::mesh_generators::box{});
    const std::size_t vertices = mesh.vertex_bytes.size() / mesh.vertex_stride;
    CHECK(rendering_engine::pack_morph_offsets(mesh).empty());

    assets::morph_target first;
    first.positions.assign(vertices, core::math::vec3{0.0f, 0.0f, 0.0f});
    first.positions[2] = core::math::vec3{1.0f, 2.0f, 3.0f};
    assets::morph_target second;
    second.normals.assign(vertices, core::math::vec3{0.0f, 0.0f, 0.0f});
    second.tangents.assign(vertices, core::math::vec3{0.0f, 0.0f, 0.0f});
    second.normals[1] = core::math::vec3{4.0f, 5.0f, 6.0f};
    second.tangents[1] = core::math::vec3{7.0f, 8.0f, 9.0f};
    mesh.morph_targets = {first, second};

    constexpr std::size_t stride = rendering_engine::mesh_asset::morph_offset_floats;
    const std::vector<float> packed = rendering_engine::pack_morph_offsets(mesh);
    REQUIRE(packed.size() == 2 * vertices * stride);
    const std::size_t a = 2 * stride;
    CHECK(packed[a] == 1.0f);
    CHECK(packed[a + 1] == 2.0f);
    CHECK(packed[a + 2] == 3.0f);
    CHECK(packed[a + 3] == 0.0f);
    const std::size_t b = (vertices + 1) * stride;
    CHECK(packed[b] == 0.0f);
    CHECK(packed[b + 3] == 4.0f);
    CHECK(packed[b + 5] == 6.0f);
    CHECK(packed[b + 6] == 7.0f);
    CHECK(packed[b + 8] == 9.0f);
}

TEST_CASE("morph deformer: the kernel compiles")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const std::vector<uint32_t> spirv = rendering_engine::gpu::compile_library_shader(
        "passes/morph.hlsl", rendering_engine::gpu::shader_stage::compute);
    CHECK_FALSE(spirv.empty());
}

TEST_CASE("morph deformer: a morphed proxy is culled by its rest box grown by its targets' reach")
{
    const core::math::aabb rest{core::math::vec3{-1.0f, -1.0f, 0.0f}, core::math::vec3{1.0f, 1.0f, 2.0f}};
    const core::math::aabb reach{core::math::vec3{-0.5f, 0.0f, 0.0f}, core::math::vec3{0.0f, 0.25f, 3.0f}};

    const core::math::aabb culled = rendering_engine::morph_cull_bounds(reach, rest);
    CHECK(culled.min == core::math::vec3{-1.5f, -1.0f, 0.0f});
    CHECK(culled.max == core::math::vec3{1.0f, 1.25f, 5.0f});

    // Geometry without targets is culled by its rest box as it is.
    const core::math::aabb plain = rendering_engine::morph_cull_bounds(std::nullopt, rest);
    CHECK(plain.min == rest.min);
    CHECK(plain.max == rest.max);
}
