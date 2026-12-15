// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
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

TEST_CASE("wireframe edges: a run's edges are written once and kept while draws ask for them")
{
    re::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    const re::gpu::buffer indices = make_indices(device);
    re::wireframe_edges edges;

    const re::wireframe_edges::edges first = edges.prepare(device, indices, 0, 6);
    for (const std::string& error : device.pipeline_errors())
    {
        FAIL_CHECK(error);
    }
    REQUIRE(first.buffer.valid());
    CHECK(first.index_count == 12);
    // The same run is the same buffer; another run of the same indices is another.
    CHECK(edges.prepare(device, indices, 0, 6).buffer == first.buffer);
    const re::wireframe_edges::edges second = edges.prepare(device, indices, 3, 3);
    CHECK(second.buffer != first.buffer);
    CHECK(second.index_count == 6);
    CHECK(edges.size() == 2);

    // A run asked for again stays; one no draw asks for goes after the idle frames.
    for (uint64_t frame = 0; frame < re::wireframe_edges::idle_frames; ++frame)
    {
        edges.end_frame(device);
        CHECK(edges.prepare(device, indices, 0, 6).buffer == first.buffer);
    }
    edges.end_frame(device);
    CHECK(edges.size() == 1);
    edges.quit(device);
    CHECK(edges.size() == 0);
}

TEST_CASE("wireframe edges: no run is kept on a device without compute")
{
    re::gpu::backend::null::null_device device;
    const re::gpu::buffer indices = make_indices(device);
    re::wireframe_edges edges;
    CHECK_FALSE(edges.prepare(device, indices, 0, 6).buffer.valid());
    CHECK(edges.size() == 0);

    // Nor for a run of no whole triangle.
    re::gpu::backend::null::null_device computing;
    computing.set_runs_compute(true);
    re::wireframe_edges computed;
    CHECK_FALSE(computed.prepare(computing, make_indices(computing), 0, 2).buffer.valid());
    CHECK(computed.prepare(computing, make_indices(computing), 0, 3).buffer.valid());
    CHECK(computed.size() == 1);
    computed.quit(computing);
}
