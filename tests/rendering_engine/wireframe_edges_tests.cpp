// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/mesh_draws.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <rendering_engine/wireframe_edges.hpp>

namespace re = rendering_engine;

namespace
{
    re::gpu::buffer make_indices(re::gpu::device& device)
    {
        const std::vector<uint32_t> indices{0, 1, 2, 2, 1, 3};
        re::gpu::buffer_descriptor descriptor{};
        descriptor.size = indices.size() * sizeof(uint32_t);
        descriptor.usage = re::gpu::buffer_usage_index | re::gpu::buffer_usage_storage;
        descriptor.initial_data = indices.data();
        return device.create_buffer(descriptor);
    }

    // Records the edge dispatches into an encoder of @p device's and
    // returns how many it dispatched.
    std::size_t record(re::wireframe_edges& edges, re::gpu::backend::null::null_device& device)
    {
        const std::size_t before = device.dispatch_count();
        auto encoder = device.create_command_encoder();
        REQUIRE(encoder != nullptr);
        edges.record(device, *encoder);
        return device.dispatch_count() - before;
    }
} // namespace

TEST_CASE("wireframe edges: each triangle gives its three edges in its winding")
{
    const std::vector<uint32_t> triangles{0, 1, 2, 2, 1, 3, 7};
    std::vector<uint32_t> edges{42};
    re::triangle_edges(triangles, edges);
    // The trailing index of no whole triangle gives no edge.
    const std::vector<uint32_t> expected{0, 1, 1, 2, 2, 0, 2, 1, 1, 3, 3, 2};
    CHECK(edges == expected);
}

TEST_CASE("wireframe edges: only a device without non-solid fill draws wireframes as lines")
{
    re::gpu::device_features features{};
    features.fill_mode_non_solid = false;
    CHECK(re::draws_wireframe_as_lines(features));
    features.fill_mode_non_solid = true;
    CHECK_FALSE(re::draws_wireframe_as_lines(features));
}

TEST_CASE("wireframe edges: the kernel binds the run's own indices from an aligned offset")
{
    re::gpu::device_limits limits{};
    limits.storage_buffer_offset_alignment = 256;
    // 100 triangles from index 1000: bytes 4000 to 5200, bound from 3840.
    const re::wireframe_edge_plan plan = re::plan_wireframe_edges(1000, 301, limits);
    REQUIRE(plan.fits);
    CHECK(plan.index_offset == 3840);
    CHECK(plan.index_size == 5200 - 3840);
    CHECK(plan.params.first_index == 40);
    CHECK(plan.params.triangle_count == 100);
    CHECK(plan.workgroups == 2);
    CHECK(plan.edge_size == 100 * 6 * sizeof(uint32_t));
    // The bound range holds exactly the run's indices past its first.
    CHECK(plan.index_offset / sizeof(uint32_t) + plan.params.first_index == 1000);
    CHECK(plan.index_size / sizeof(uint32_t) - plan.params.first_index == 3 * plan.params.triangle_count);

    CHECK_FALSE(re::plan_wireframe_edges(0, 2, limits).fits);
}

TEST_CASE("wireframe edges: a run past the device's workgroups or binding size is not written")
{
    re::gpu::device_limits limits{};
    limits.storage_buffer_offset_alignment = 256;
    limits.max_compute_workgroup_count[0] = 65535;
    limits.max_storage_buffer_range = 128ull << 20u;
    // 4 194 240 triangles fill 65 535 workgroups exactly, their edges
    // within the binding size.
    CHECK(re::plan_wireframe_edges(0, 65535u * 64u * 3u, limits).fits);
    // One workgroup more is past the dispatch's limit.
    CHECK_FALSE(re::plan_wireframe_edges(0, (65535u * 64u + 1u) * 3u, limits).fits);
    // Within the workgroups, edges past the binding size are refused too.
    limits.max_compute_workgroup_count[0] = 1u << 20u;
    const uint32_t triangles = (128u << 20u) / 24u + 1u;
    CHECK_FALSE(re::plan_wireframe_edges(0, triangles * 3u, limits).fits);
    // A limit of 0 reads as none.
    CHECK(re::plan_wireframe_edges(0, triangles * 3u, re::gpu::device_limits{}).fits);
}

TEST_CASE("wireframe edges: a run is drawn from the frame after its dispatch, and written once")
{
    re::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    const re::gpu::buffer indices = make_indices(device);
    const auto mesh = std::make_shared<const re::mesh_asset>(device);
    re::wireframe_edges edges;

    // The first frame a run is asked for, and until its dispatch is
    // recorded, it hands out nothing, so the draw keeps its triangles.
    CHECK_FALSE(edges.prepare(device, mesh, indices, 0, 6).buffer.valid());
    CHECK_FALSE(edges.prepare(device, mesh, indices, 0, 6).buffer.valid());
    for (const std::string& error : device.pipeline_errors())
    {
        FAIL_CHECK(error);
    }
    CHECK(edges.size() == 1);
    CHECK(record(edges, device) == 1);
    const re::wireframe_edges::edges written = edges.prepare(device, mesh, indices, 0, 6);
    REQUIRE(written.buffer.valid());
    CHECK(written.index_count == 12);
    // A written run is not dispatched again.
    CHECK(record(edges, device) == 0);
    CHECK(edges.prepare(device, mesh, indices, 0, 6).buffer == written.buffer);

    // Another run of the same indices is another dispatch and buffer.
    CHECK_FALSE(edges.prepare(device, mesh, indices, 3, 3).buffer.valid());
    CHECK(record(edges, device) == 1);
    const re::wireframe_edges::edges second = edges.prepare(device, mesh, indices, 3, 3);
    CHECK(second.buffer.valid());
    CHECK(second.buffer != written.buffer);
    CHECK(second.index_count == 6);
    CHECK(edges.size() == 2);

    // A run asked for again stays; one no draw asks for goes after the idle frames.
    for (uint64_t frame = 0; frame < re::wireframe_edges::idle_frames; ++frame)
    {
        edges.end_frame(device);
        CHECK(edges.prepare(device, mesh, indices, 0, 6).buffer == written.buffer);
    }
    edges.end_frame(device);
    CHECK(edges.size() == 1);
    edges.quit(device);
    CHECK(edges.size() == 0);
}

TEST_CASE("wireframe edges: a run goes with its mesh, and another mesh's run of the same range is new")
{
    re::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    const re::gpu::buffer indices = make_indices(device);
    re::wireframe_edges edges;

    auto first = std::make_shared<const re::mesh_asset>(device);
    CHECK_FALSE(edges.prepare(device, first, indices, 0, 6).buffer.valid());
    CHECK(record(edges, device) == 1);
    REQUIRE(edges.prepare(device, first, indices, 0, 6).buffer.valid());
    first.reset();
    edges.end_frame(device);
    CHECK(edges.size() == 0);

    // A mesh that takes the same range of the same buffer gets its own
    // edges, written for it.
    const auto second = std::make_shared<const re::mesh_asset>(device);
    CHECK_FALSE(edges.prepare(device, second, indices, 0, 6).buffer.valid());
    CHECK(record(edges, device) == 1);
    CHECK(edges.prepare(device, second, indices, 0, 6).buffer.valid());
    edges.quit(device);
}

TEST_CASE("wireframe edges: no run is kept on a device without compute, nor for no whole triangle")
{
    re::gpu::backend::null::null_device device;
    const re::gpu::buffer indices = make_indices(device);
    const auto mesh = std::make_shared<const re::mesh_asset>(device);
    re::wireframe_edges edges;
    CHECK_FALSE(edges.prepare(device, mesh, indices, 0, 6).buffer.valid());
    CHECK(edges.size() == 0);

    re::gpu::backend::null::null_device computing;
    computing.set_runs_compute(true);
    re::wireframe_edges computed;
    CHECK_FALSE(computed.prepare(computing, mesh, make_indices(computing), 0, 2).buffer.valid());
    CHECK(computed.size() == 0);
    computed.quit(computing);
}

TEST_CASE("wireframe edges: a draw with edges draws them through its material's edges twin")
{
    re::mesh_draw draw{};
    draw.item.index_buffer = re::gpu::buffer{7};
    draw.item.first_index = 30;
    draw.item.index_count = 36;
    draw.item.vertex_offset = 5;

    // Without edges the item is the draw's own.
    re::draw_item item = re::drawn_item(draw);
    CHECK(item.index_buffer == draw.item.index_buffer);
    CHECK(item.first_index == 30);
    CHECK(item.index_count == 36);
    CHECK_FALSE(item.wireframe_edges);

    draw.wireframe_edges = re::gpu::buffer{9};
    draw.wireframe_edge_count = 72;
    item = re::drawn_item(draw);
    CHECK(item.index_buffer == draw.wireframe_edges);
    CHECK(item.first_index == 0);
    CHECK(item.index_count == 72);
    CHECK(item.wireframe_edges);
    // The base vertex stays the geometry's: the edges hold its indices.
    CHECK(item.vertex_offset == 5);
}
