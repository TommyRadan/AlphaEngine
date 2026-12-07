// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>

#include <rendering_engine/gpu/backend/metal/mtl_mesh_dispatch.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace metal = rendering_engine::gpu::backend::metal;
} // namespace

TEST_CASE("metal mesh dispatch: a vertex pipeline's resources are used in the vertex and fragment stages")
{
    CHECK(metal::render_stages_for(gpu::shader_stages_vertex, false) == metal::render_stage_vertex);
    CHECK(metal::render_stages_for(gpu::shader_stages_fragment, false) == metal::render_stage_fragment);
    CHECK(metal::render_stages_for(gpu::shader_stages_default, false) ==
          (metal::render_stage_vertex | metal::render_stage_fragment));
    // Stages that name no render stage stand for every one.
    CHECK(metal::render_stages_for(gpu::shader_stages_compute, false) ==
          (metal::render_stage_vertex | metal::render_stage_fragment));
}

TEST_CASE("metal mesh dispatch: a mesh pipeline's resources are used in its object and mesh stages")
{
    CHECK(metal::render_stages_for(gpu::shader_stages_task, true) == metal::render_stage_object);
    CHECK(metal::render_stages_for(gpu::shader_stages_mesh, true) == metal::render_stage_mesh);
    CHECK(metal::render_stages_for(gpu::shader_stages_mesh | gpu::shader_stages_fragment, true) ==
          (metal::render_stage_mesh | metal::render_stage_fragment));
    // A layout's default names the vertex stage, which stands for both.
    CHECK(metal::render_stages_for(gpu::shader_stages_default, true) ==
          (metal::render_stage_object | metal::render_stage_mesh | metal::render_stage_fragment));
    CHECK(metal::render_stages_for(0, true) ==
          (metal::render_stage_object | metal::render_stage_mesh | metal::render_stage_fragment));
}

TEST_CASE("metal mesh dispatch: indirect launches are read at their stride, packed below twelve bytes")
{
    CHECK(metal::mesh_draw_record_offset(0, 0, 12) == 0);
    CHECK(metal::mesh_draw_record_offset(64, 2, 12) == 88);
    CHECK(metal::mesh_draw_record_offset(64, 2, 16) == 96);
    CHECK(metal::mesh_draw_record_offset(0, 3, 0) == 36);
}
