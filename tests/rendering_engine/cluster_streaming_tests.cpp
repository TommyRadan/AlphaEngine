// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <assets/cluster_hierarchy.hpp>
#include <assets/cluster_pages.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/mesh_optimize.hpp>
#include <assets/vertex.hpp>
#include <rendering_engine/foliage/foliage_material.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/mesh_draws.hpp>
#include <rendering_engine/passes/cluster_lod.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/cluster_streaming.hpp>
#include <rendering_engine/resources/mesh_arena.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <tests/support/material_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    using position = std::array<float, 3>;

    // A UV sphere welded into a closed surface, with its cluster hierarchy
    // cut into small pages, as the cook builds them.
    assets::mesh_data paged_sphere()
    {
        const assets::mesh_data source = assets::mesh_generators::generate(assets::mesh_generators::sphere{48, 96});
        std::map<position, uint32_t> welded;
        std::vector<assets::vertex_position> vertices;
        std::vector<uint32_t> indices;
        for (std::size_t t = 0; t < source.indices.size(); t += 3)
        {
            std::array<uint32_t, 3> corners{};
            for (std::size_t c = 0; c < 3; ++c)
            {
                position p{};
                std::memcpy(p.data(),
                            source.vertex_bytes.data() + std::size_t{source.indices[t + c]} * source.vertex_stride,
                            sizeof(p));
                const position key{std::round(p[0] * 1.0e4f), std::round(p[1] * 1.0e4f), std::round(p[2] * 1.0e4f)};
                const auto [found, added] = welded.emplace(key, static_cast<uint32_t>(vertices.size()));
                if (added)
                {
                    vertices.push_back(assets::vertex_position{core::math::vec3{p[0], p[1], p[2]}});
                }
                corners[c] = found->second;
            }
            if (corners[0] != corners[1] && corners[1] != corners[2] && corners[0] != corners[2])
            {
                indices.insert(indices.end(), corners.begin(), corners.end());
            }
        }
        assets::mesh_data mesh = assets::mesh_data::from_vertices(vertices, std::move(indices));
        assets::optimize_mesh(mesh);
        assets::build_clusters(mesh);
        assets::build_cluster_hierarchy(mesh);
        assets::build_cluster_pages(mesh, {.page_size = 8 * 1024});
        return mesh;
    }

    // What the GPU holds of a streamed mesh, read back through the device:
    // the cluster records, the geometry words and the arena page's vertices
    // and indices.
    struct gpu_view
    {
        std::vector<uint32_t> records;
        std::vector<uint32_t> words;
        std::vector<std::byte> vertices;
        std::vector<uint32_t> indices;
    };

    std::vector<std::byte> read_all(rendering_engine::gpu::backend::null::null_device& device,
                                    rendering_engine::gpu::buffer buffer)
    {
        // The buffer's size, to four bytes, found by reading one word at a
        // time, so the only allocation is the one the whole read fills: a
        // value-initialised vector the size of a guess costs seconds in an
        // unoptimised build.
        std::byte word[4]{};
        std::size_t size = 0;
        for (std::size_t step = std::size_t{1} << 28u; step >= sizeof(word); step /= 2)
        {
            if (device.read_buffer(buffer, word, sizeof(word), size + step - sizeof(word)))
            {
                size += step;
            }
        }
        std::vector<std::byte> bytes(size);
        if (size == 0 || !device.read_buffer(buffer, bytes.data(), size))
        {
            return {};
        }
        return bytes;
    }

    template<typename T>
    std::vector<T> as(const std::vector<std::byte>& bytes)
    {
        std::vector<T> out(bytes.size() / sizeof(T));
        std::memcpy(out.data(), bytes.data(), out.size() * sizeof(T));
        return out;
    }

    gpu_view read_back(rendering_engine::gpu::backend::null::null_device& device,
                       const rendering_engine::mesh_arena& arena,
                       const rendering_engine::mesh_asset& asset)
    {
        gpu_view view;
        view.records = as<uint32_t>(read_all(device, arena.cluster_buffer()));
        view.words = as<uint32_t>(read_all(device, arena.cluster_geometry_buffer()));
        view.vertices = read_all(device, arena.vertex_buffer(asset.allocation.page));
        view.indices = as<uint32_t>(read_all(device, arena.index_buffer(asset.allocation.page)));
        return view;
    }

    constexpr uint32_t record_words = sizeof(rendering_engine::gpu_cluster) / sizeof(uint32_t);

    // The cut the GPU selection draws at object-space error @p threshold,
    // from the records' flags, as triangles of positions read through both
    // the geometry words (the mesh shader's path) and the index runs (the
    // indexed path), which must agree.
    std::vector<std::array<position, 3>>
    drawn_cut(const gpu_view& gpu, const rendering_engine::mesh_asset& asset, float threshold, bool& paths_agree)
    {
        std::vector<std::array<position, 3>> triangles;
        const auto vertex_at = [&](uint32_t vertex)
        {
            position p{};
            REQUIRE((std::size_t{vertex} + 1) * asset.vertex_stride <= gpu.vertices.size());
            std::memcpy(p.data(), gpu.vertices.data() + std::size_t{vertex} * asset.vertex_stride, sizeof(p));
            return p;
        };
        for (uint32_t c = 0; c < asset.cluster_hierarchy.size(); ++c)
        {
            const std::size_t record = (std::size_t{asset.first_cluster} + c) * record_words;
            const uint32_t flags = gpu.records[record + static_cast<uint32_t>(rendering_engine::cluster_word::flags)];
            const assets::mesh_cluster& cluster = asset.cluster_hierarchy[c];
            if (!rendering_engine::cluster_cut_selected(cluster.lod_error,
                                                        cluster.parent_error,
                                                        threshold,
                                                        rendering_engine::cluster_residency_of_flags(flags)))
            {
                continue;
            }
            const uint32_t geometry =
                gpu.records[record + static_cast<uint32_t>(rendering_engine::cluster_word::geometry)];
            const uint32_t run =
                asset.first_index +
                gpu.records[record + static_cast<uint32_t>(rendering_engine::cluster_word::first_index)];
            REQUIRE(geometry != rendering_engine::no_cluster_geometry);
            REQUIRE(geometry < gpu.words.size());
            const uint32_t used = gpu.words[geometry];
            for (uint32_t t = 0; t < cluster.index_count / 3; ++t)
            {
                const uint32_t packed = gpu.words[geometry + 1 + used + t];
                std::array<position, 3> corners{};
                for (uint32_t corner = 0; corner < 3; ++corner)
                {
                    const uint32_t vertex = gpu.words[geometry + 1 + ((packed >> (corner * 8)) & 0xffu)];
                    corners[corner] = vertex_at(vertex);
                    REQUIRE(std::size_t{run} + t * 3 + corner < gpu.indices.size());
                    paths_agree = paths_agree && gpu.indices[run + t * 3 + corner] + asset.base_vertex == vertex;
                }
                triangles.push_back(corners);
            }
        }
        return triangles;
    }

    bool closed(const std::vector<std::array<position, 3>>& triangles)
    {
        std::map<std::pair<position, position>, int> edges;
        for (const std::array<position, 3>& corners : triangles)
        {
            for (uint32_t c = 0; c < 3; ++c)
            {
                position a = corners[c];
                position b = corners[(c + 1) % 3];
                if (b < a)
                {
                    std::swap(a, b);
                }
                if (a != b)
                {
                    ++edges[{a, b}];
                }
            }
        }
        for (const auto& [edge, count] : edges)
        {
            if (count != 2)
            {
                return false;
            }
        }
        return !edges.empty();
    }

    // Checks, for every threshold, that what the GPU holds draws a closed
    // surface the same through both paths.
    void check_cut(rendering_engine::gpu::backend::null::null_device& device,
                   const rendering_engine::mesh_arena& arena,
                   const rendering_engine::mesh_asset& asset)
    {
        const gpu_view gpu = read_back(device, arena, asset);
        float largest = 0.0f;
        for (const assets::mesh_cluster& cluster : asset.cluster_hierarchy)
        {
            largest = std::max(largest, cluster.lod_error);
        }
        for (const float fraction : {0.0f, 0.05f, 0.25f, 1.0f})
        {
            bool paths_agree = true;
            const auto triangles = drawn_cut(gpu, asset, largest * fraction, paths_agree);
            INFO("threshold ", largest * fraction);
            CHECK(closed(triangles));
            CHECK(paths_agree);
        }
    }

    // Asks for every page each update until the streamer holds what the
    // budget allows and nothing loads.
    void stream_all(rendering_engine::cluster_streaming& streaming,
                    const rendering_engine::mesh_asset& asset,
                    std::size_t pages)
    {
        for (int frame = 0; frame < 64; ++frame)
        {
            for (uint32_t page = 0; page < pages; ++page)
            {
                streaming.request(asset, page, static_cast<float>(pages - page));
            }
            streaming.update();
        }
    }
} // namespace

TEST_CASE("cluster streaming: a streamed mesh holds its root page, and whatever streams in or out the cut stays closed")
{
    rendering_engine::gpu::backend::null::null_device device;
    auto arena = std::make_shared<rendering_engine::mesh_arena>(device);
    rendering_engine::cluster_streaming streaming;
    streaming.init(device, nullptr, true, 1ull << 30u, 8);

    const assets::mesh_data data = paged_sphere();
    const std::size_t pages = data.cluster_pages.pages.size();
    REQUIRE(pages > 4);
    CHECK(streaming.refusal(data).empty());
    std::uint64_t total = 0;
    for (const assets::cluster_page& page : data.cluster_pages.pages)
    {
        total += page.size;
    }

    std::shared_ptr<rendering_engine::mesh_asset> asset =
        rendering_engine::upload_mesh(device, data, data.format, "sphere", arena, &streaming);
    REQUIRE(asset != nullptr);
    REQUIRE(asset->streamed);
    CHECK(asset->has_gpu_clusters());
    CHECK(asset->has_mesh_cluster_geometry());
    CHECK(asset->base_vertex == 0);
    CHECK(streaming.mesh_count() == 1);

    // The root page alone: the coarse clusters stand in for everything.
    check_cut(device, *arena, *asset);
    const uint64_t root_bytes = arena->used_bytes();

    // Everything streamed in.
    stream_all(streaming, *asset, pages);
    CHECK(streaming.stats().residency.resident_pages == pages);
    CHECK(streaming.stats().uploaded_pages + streaming.stats().residency.resident_pages > 0);
    check_cut(device, *arena, *asset);
    CHECK(arena->used_bytes() > root_bytes);

    // Half the payload's budget: pages go, least recently asked first, and
    // what stays still draws a closed surface.
    streaming.set_budget(total / 2);
    for (int frame = 0; frame < 4; ++frame)
    {
        streaming.update();
    }
    CHECK(streaming.stats().residency.resident_bytes <= total / 2);
    CHECK(streaming.stats().residency.resident_pages < pages);
    check_cut(device, *arena, *asset);

    // Asked for again, they come back under the budget.
    stream_all(streaming, *asset, pages);
    CHECK(streaming.stats().residency.resident_bytes <= total / 2);
    check_cut(device, *arena, *asset);

    // The asset gone, its pages give their ranges back.
    asset.reset();
    streaming.update();
    CHECK(streaming.mesh_count() == 0);
    CHECK(arena->used_bytes() == 0);
    streaming.quit();
}

TEST_CASE("cluster streaming: geometry that cannot stream says why and is placed whole")
{
    rendering_engine::gpu::backend::null::null_device device;
    auto arena = std::make_shared<rendering_engine::mesh_arena>(device);
    rendering_engine::cluster_streaming streaming;

    assets::mesh_data data = paged_sphere();
    // Off until started.
    CHECK_FALSE(streaming.refusal(data).empty());
    streaming.init(device, nullptr, true, 1ull << 30u, 8);
    CHECK(streaming.refusal(data).empty());

    assets::mesh_data lightmapped = data;
    lightmapped.lightmap_uvs.assign(lightmapped.vertex_bytes.size() / lightmapped.vertex_stride, {});
    CHECK_FALSE(streaming.refusal(lightmapped).empty());
    const auto whole = rendering_engine::upload_mesh(device, lightmapped, lightmapped.format, "lit", arena, &streaming);
    REQUIRE(whole != nullptr);
    CHECK_FALSE(whole->streamed);
    CHECK(whole->has_gpu_clusters());

    assets::mesh_data unread = data;
    unread.cluster_pages.pages.front().bytes.clear();
    CHECK_FALSE(streaming.refusal(unread).empty());

    assets::mesh_data unpaged = data;
    unpaged.cluster_pages = {};
    CHECK_FALSE(streaming.refusal(unpaged).empty());
    streaming.quit();
}

TEST_CASE("cluster streaming: a view asks for the finer pages it would draw, near more than far, within the budget")
{
    rendering_engine::gpu::backend::null::null_device device;
    auto arena = std::make_shared<rendering_engine::mesh_arena>(device);
    const assets::mesh_data data = paged_sphere();
    const std::size_t pages = data.cluster_pages.pages.size();
    std::uint64_t total = 0;
    for (const assets::cluster_page& page : data.cluster_pages.pages)
    {
        total += page.size;
    }
    const core::math::mat4 world = core::math::mat4{};

    // The pages held after a view at @p distance has asked for 32 frames
    // under @p budget.
    const auto streamed_at = [&](float distance, std::uint64_t budget)
    {
        rendering_engine::cluster_streaming streaming;
        streaming.init(device, nullptr, true, budget, 8);
        auto asset = rendering_engine::upload_mesh(device, data, data.format, "sphere", arena, &streaming);
        REQUIRE(asset != nullptr);
        REQUIRE(asset->streamed);
        rendering_engine::cluster_lod_view view;
        view.eye = core::math::vec3{0.0f, 0.0f, distance};
        view.scale = 540.0f;
        view.threshold = 1.0f;
        for (int frame = 0; frame < 32; ++frame)
        {
            rendering_engine::request_cluster_pages(streaming, *asset, view, world, 1.0f);
            streaming.update();
            CHECK(streaming.stats().residency.resident_bytes + streaming.stats().residency.loading_bytes <=
                  std::max(budget, std::uint64_t{data.cluster_pages.pages.front().size}));
        }
        check_cut(device, *arena, *asset);
        const auto held = streaming.stats().residency.resident_pages;
        asset.reset();
        streaming.update();
        streaming.quit();
        return held;
    };

    const auto far = streamed_at(1000.0f, 1ull << 30u);
    const auto near = streamed_at(2.0f, 1ull << 30u);
    CHECK(far == 1);
    CHECK(near > far);
    CHECK(near <= pages);
    // A budget of a third of the pages: the near view holds what fits.
    const auto tight = streamed_at(2.0f, total / 3);
    CHECK(tight > 1);
    CHECK(tight <= near);
}

TEST_CASE("cluster streaming: a streamed mesh drawn whole, instanced or without cluster culling, is held whole")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    rendering_engine::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    rendering_engine::material_library library;
    layouts.init(library);
    {
        const std::shared_ptr<rendering_engine::material_template> plants =
            rendering_engine::foliage_material_template(library);
        REQUIRE(plants != nullptr);
        const std::unique_ptr<rendering_engine::material> plant = rendering_engine::make_foliage_material(plants);
        REQUIRE(plant != nullptr);

        const assets::mesh_data data = paged_sphere();
        uint32_t full_level_indices = 0;
        for (std::size_t c = 0; c < data.clusters.size(); ++c)
        {
            full_level_indices += data.cluster_hierarchy[c].index_count;
        }

        for (const bool instanced : {true, false})
        {
            CAPTURE(instanced);
            auto arena = std::make_shared<rendering_engine::mesh_arena>(device);
            rendering_engine::cluster_streaming streaming;
            streaming.init(device, nullptr, true, 1ull << 30u, 8);
            std::shared_ptr<rendering_engine::mesh_asset> asset =
                rendering_engine::upload_mesh(device, data, data.format, "sphere", arena, &streaming);
            REQUIRE(asset != nullptr);
            REQUIRE(asset->streamed);
            // A few finer pages streamed in first.
            rendering_engine::cluster_lod_view near;
            near.eye = core::math::vec3{0.0f, 0.0f, 2.0f};
            near.scale = 540.0f;
            for (int frame = 0; frame < 4; ++frame)
            {
                rendering_engine::request_cluster_pages(streaming, *asset, near, core::math::mat4{}, 1.0f);
                streaming.update();
            }
            CHECK(streaming.stats().residency.resident_pages > 1);
            CHECK(asset->index_count < full_level_indices);

            // One frame of the mesh drawn whole: instanced, or with the
            // cluster culling off.
            rendering_engine::render_world world;
            rendering_engine::mesh_description description{};
            description.mesh = asset;
            description.mat = plant.get();
            description.check_format = false;
            description.instanced = instanced;
            description.bounds = asset->bounds;
            const auto handle = world.create_mesh(description, core::math::mat4{});
            if (instanced)
            {
                const std::vector<rendering_engine::mesh_instance> records(1);
                world.write_mesh_instances(
                    handle,
                    records,
                    0,
                    1,
                    rendering_engine::mesh_indirect_args{.index_count = asset->index_count, .instance_count = 1});
            }
            rendering_engine::mesh_draw_builder builder;
            builder.init(device);
            builder.set_cluster_culling(instanced);
            world.update_spatial_index();
            builder.build(world, device, rendering_engine::lod_view{});
            CHECK(asset->wants_whole.load());
            CHECK_FALSE(streaming.held_whole(*asset));

            // The next update holds it whole: the whole-mesh range is the
            // full level, every record held, and the cut closed at every
            // threshold through both paths.
            streaming.update();
            CHECK(streaming.held_whole(*asset));
            CHECK(asset->index_count == full_level_indices);
            for (uint32_t c = 0; c < asset->cluster_hierarchy.size(); ++c)
            {
                CHECK(arena->cluster_word_of(asset->allocation, c, rendering_engine::cluster_word::flags) == 0u);
            }
            check_cut(device, *arena, *asset);

            // The whole-mesh range draws the full level's triangles: a
            // closed surface over as many triangles.
            const gpu_view gpu = read_back(device, *arena, *asset);
            std::vector<std::array<position, 3>> whole;
            for (uint32_t i = 0; i < asset->index_count; i += 3)
            {
                std::array<position, 3> corners{};
                for (uint32_t corner = 0; corner < 3; ++corner)
                {
                    const uint32_t vertex = gpu.indices[asset->first_index + i + corner] + asset->base_vertex;
                    REQUIRE(vertex < asset->vertex_count);
                    std::memcpy(corners[corner].data(),
                                gpu.vertices.data() + std::size_t{vertex} * asset->vertex_stride,
                                sizeof(position));
                }
                whole.push_back(corners);
            }
            CHECK(whole.size() * 3 == full_level_indices);
            CHECK(closed(whole));

            // It streams no more: asking for pages and updating changes
            // nothing, and its ranges go with it.
            const uint64_t held_bytes = arena->used_bytes();
            rendering_engine::request_cluster_pages(streaming, *asset, near, core::math::mat4{}, 1.0f);
            streaming.update();
            CHECK(streaming.held_whole(*asset));
            CHECK(arena->used_bytes() == held_bytes);
            builder.release(device);
            world.destroy_mesh(handle);
            description = {};
            asset.reset();
            streaming.update();
            CHECK(streaming.mesh_count() == 0);
            CHECK(arena->used_bytes() == 0);
            streaming.quit();
        }
    }
    library.quit();
}
