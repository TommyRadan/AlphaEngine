// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_breadcrumbs.hpp>

namespace
{
    namespace d3d12 = rendering_engine::gpu::backend::d3d12;

    // D3D12_AUTO_BREADCRUMB_OP values.
    constexpr int32_t set_marker = 0;
    constexpr int32_t begin_event = 1;
    constexpr int32_t end_event = 2;
    constexpr int32_t draw_indexed = 4;
    constexpr int32_t execute_indirect = 5;
    constexpr int32_t dispatch = 6;
    constexpr int32_t copy_buffer = 7;
    constexpr int32_t barrier = 15;
    constexpr int32_t dispatch_mesh = 42;

    // A frame's list: the culling pass, then the scene pass, whose mesh
    // launch is the GPU's last operation.
    d3d12::breadcrumb_trail scene_trail(uint32_t finished)
    {
        d3d12::breadcrumb_trail trail;
        trail.list_name = "frame";
        trail.queue_name = "direct queue";
        trail.operations = {begin_event,
                            barrier,
                            dispatch,
                            end_event,
                            begin_event,
                            barrier,
                            set_marker,
                            draw_indexed,
                            dispatch_mesh,
                            execute_indirect,
                            end_event};
        trail.finished = finished;
        trail.contexts = {{0, "gpu_culling"}, {4, "scene"}, {6, "opaque"}};
        return trail;
    }
} // namespace

TEST_CASE("d3d12 breadcrumbs: an operation is named, and one the build does not know is named by its value")
{
    CHECK(d3d12::breadcrumb_operation_name(dispatch_mesh) == "DispatchMesh");
    CHECK(d3d12::breadcrumb_operation_name(execute_indirect) == "ExecuteIndirect");
    CHECK(d3d12::breadcrumb_operation_name(copy_buffer) == "CopyBufferRegion");
    CHECK(d3d12::breadcrumb_operation_name(48) == "SetProgram");
    CHECK(d3d12::breadcrumb_operation_name(200) == "operation 200");
    CHECK(d3d12::breadcrumb_operation_name(-1) == "operation -1");
}

TEST_CASE("d3d12 breadcrumbs: the groups open at an operation are its passes, outermost first")
{
    const d3d12::breadcrumb_trail trail = scene_trail(8);
    CHECK(d3d12::breadcrumb_groups_at(trail, 0).empty());
    CHECK(d3d12::breadcrumb_groups_at(trail, 2) == "gpu_culling");
    // The culling's group closed before the scene's opened.
    CHECK(d3d12::breadcrumb_groups_at(trail, 5) == "scene");
    // A marker is no group.
    CHECK(d3d12::breadcrumb_groups_at(trail, 8) == "scene");
    CHECK(d3d12::breadcrumb_groups_at(trail, 11).empty());
    // Past the end, as far as the operations go.
    CHECK(d3d12::breadcrumb_groups_at(trail, 50).empty());

    d3d12::breadcrumb_trail nested;
    nested.operations = {begin_event, begin_event, dispatch, end_event, begin_event, draw_indexed};
    nested.contexts = {{0, "post"}, {1, "bloom"}};
    CHECK(d3d12::breadcrumb_groups_at(nested, 2) == "post / bloom");
    // A group that recorded no string.
    CHECK(d3d12::breadcrumb_groups_at(nested, 5) == "post / ?");
}

TEST_CASE("d3d12 breadcrumbs: a list the GPU stopped in names the pass and the operation it stopped at")
{
    const d3d12::breadcrumb_trail stopped = scene_trail(8);
    CHECK(d3d12::breadcrumb_trail_stopped(stopped));
    CHECK(d3d12::describe_unfinished(stopped) ==
          "'frame' command list on 'direct queue' queue finished 8 of 11 operations, in scene: the next was "
          "DispatchMesh, after DrawIndexedInstanced");

    // Neither started nor finished lists stopped part way.
    CHECK_FALSE(d3d12::breadcrumb_trail_stopped(scene_trail(0)));
    CHECK_FALSE(d3d12::breadcrumb_trail_stopped(scene_trail(11)));
    CHECK(d3d12::describe_unfinished(scene_trail(0)) ==
          "'frame' command list on 'direct queue' queue finished 0 of 11 operations: the next was BeginEvent");
    CHECK(d3d12::describe_unfinished(scene_trail(11)) ==
          "'frame' command list on 'direct queue' queue finished 11 of 11 operations");

    d3d12::breadcrumb_trail unnamed;
    unnamed.operations = {copy_buffer, copy_buffer};
    unnamed.finished = 1;
    CHECK(d3d12::describe_unfinished(unnamed) == "an unnamed command list on an unnamed queue finished 1 of 2 "
                                                 "operations: the next was CopyBufferRegion, after CopyBufferRegion");
}

TEST_CASE("d3d12 breadcrumbs: lists none of which stopped part way are summed up")
{
    const std::vector<d3d12::breadcrumb_trail> trails = {scene_trail(11), scene_trail(11), scene_trail(0)};
    CHECK(d3d12::describe_breadcrumb_summary(trails) ==
          "breadcrumbs of 3 command lists: 2 finished, 1 not started, none stopped part way");
    CHECK(d3d12::describe_breadcrumb_summary({}) == "no command list was in flight");
}
