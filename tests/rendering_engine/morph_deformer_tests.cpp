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

TEST_CASE("morph deformer: the kernel compiles" * doctest::skip(!rendering_engine::gpu::has_shader_compiler))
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

namespace
{
    // A request of proxy generation 1 for geometry whose buffers are 5 and 6, a stream of 480 bytes, with weights
    // that move a target, on a device that can morph it.
    rendering_engine::morph_stream_request weighted_request(uint64_t revision)
    {
        rendering_engine::morph_stream_request request{};
        request.generation = 1;
        request.source = rendering_engine::gpu::buffer{5};
        request.offsets = rendering_engine::gpu::buffer{6};
        request.size = 480;
        request.revision = revision;
        request.weighted = true;
        request.supported = true;
        return request;
    }

    // What a slot holds once it was written for @p request.
    rendering_engine::morph_stream_state written_for(const rendering_engine::morph_stream_request& request)
    {
        rendering_engine::morph_stream_state state{};
        state.generation = request.generation;
        state.allocated = true;
        state.size = request.size;
        state.source = request.source;
        state.offsets = request.offsets;
        state.written = true;
        state.written_revision = request.revision;
        return state;
    }
} // namespace

TEST_CASE("morph deformer: a proxy at rest or beyond the device draws its geometry and leaves its slot alone")
{
    using rendering_engine::plan_morph_stream;
    const rendering_engine::morph_stream_state empty{};

    rendering_engine::morph_stream_request rest = weighted_request(1);
    rest.weighted = false;
    rendering_engine::morph_stream_plan plan = plan_morph_stream(empty, rest);
    CHECK(plan.draw_base);
    CHECK_FALSE(plan.allocate);
    CHECK_FALSE(plan.dispatch);

    rendering_engine::morph_stream_request unsupported = weighted_request(1);
    unsupported.supported = false;
    plan = plan_morph_stream(written_for(weighted_request(1)), unsupported);
    CHECK(plan.draw_base);
    CHECK_FALSE(plan.reset);
    CHECK_FALSE(plan.release_stream);
    CHECK_FALSE(plan.dispatch);
}

TEST_CASE("morph deformer: a stream is written when it is new, when the weights move and after a failed write")
{
    using rendering_engine::plan_morph_stream;
    const rendering_engine::morph_stream_request request = weighted_request(3);

    // A slot no proxy used yet: reset to this one, allocated and written.
    rendering_engine::morph_stream_plan plan = plan_morph_stream(rendering_engine::morph_stream_state{}, request);
    CHECK_FALSE(plan.draw_base);
    CHECK(plan.reset);
    CHECK(plan.allocate);
    CHECK_FALSE(plan.release_stream);
    CHECK(plan.dispatch);

    // Written for these weights: drawn as it is, with no dispatch.
    rendering_engine::morph_stream_state state = written_for(request);
    plan = plan_morph_stream(state, request);
    CHECK_FALSE(plan.draw_base);
    CHECK_FALSE(plan.reset);
    CHECK_FALSE(plan.allocate);
    CHECK_FALSE(plan.dispatch);

    // The weights moved.
    plan = plan_morph_stream(state, weighted_request(4));
    CHECK(plan.dispatch);
    CHECK_FALSE(plan.allocate);

    // The frame's upload failed after the stream was handed out: written
    // again with the same weights.
    state.written = false;
    plan = plan_morph_stream(state, request);
    CHECK(plan.dispatch);
    CHECK_FALSE(plan.reset);
}

TEST_CASE("morph deformer: another proxy or geometry in a slot resets it, and another size reallocates the stream")
{
    using rendering_engine::plan_morph_stream;
    const rendering_engine::morph_stream_request request = weighted_request(3);
    const rendering_engine::morph_stream_state state = written_for(request);

    // A later proxy in the slot, with the same weights stamp by chance.
    rendering_engine::morph_stream_request next_proxy = request;
    next_proxy.generation = 2;
    rendering_engine::morph_stream_plan plan = plan_morph_stream(state, next_proxy);
    CHECK(plan.reset);
    CHECK_FALSE(plan.allocate);
    CHECK(plan.dispatch);

    // Other geometry of the same size.
    rendering_engine::morph_stream_request other_geometry = request;
    other_geometry.offsets = rendering_engine::gpu::buffer{9};
    plan = plan_morph_stream(state, other_geometry);
    CHECK(plan.reset);
    CHECK(plan.dispatch);

    // Other geometry of another size.
    other_geometry.source = rendering_engine::gpu::buffer{8};
    other_geometry.size = 960;
    plan = plan_morph_stream(state, other_geometry);
    CHECK(plan.reset);
    CHECK(plan.release_stream);
    CHECK(plan.allocate);
    CHECK(plan.dispatch);
}
