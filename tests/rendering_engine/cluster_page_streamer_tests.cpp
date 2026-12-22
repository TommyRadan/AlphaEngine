// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

#include <assets/cluster_hierarchy.hpp>
#include <assets/cluster_pages.hpp>
#include <assets/cooked_model.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/mesh_optimize.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/directory_mount.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/resources/cluster_page_streamer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    using rendering_engine::cluster_page_ref;

    // A sphere's geometry clustered, with its hierarchy cut into small pages.
    assets::mesh_data paged_sphere()
    {
        assets::mesh_data mesh = assets::mesh_generators::generate(assets::mesh_generators::sphere{48, 96});
        assets::optimize_mesh(mesh);
        assets::build_clusters(mesh);
        assets::build_cluster_hierarchy(mesh);
        assets::build_cluster_pages(mesh, {.page_size = 8 * 1024});
        return mesh;
    }

    // The renderer's side, as a test sees it: each uploaded page's payload
    // kept by its base, which counts up.
    struct pool
    {
        std::map<std::uint32_t, std::vector<std::byte>> pages;
        std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> base_of;
        std::uint32_t next{0};
        std::uint32_t released{0};

        rendering_engine::cluster_page_streamer::upload_step upload()
        {
            return [this](cluster_page_ref ref,
                          const assets::cluster_page&,
                          std::span<const std::byte> payload) -> std::optional<std::uint32_t>
            {
                const std::uint32_t base = next;
                next += static_cast<std::uint32_t>(payload.size());
                pages[base].assign(payload.begin(), payload.end());
                base_of[{ref.mesh, ref.page}] = base;
                return base;
            };
        }

        rendering_engine::cluster_page_streamer::release_step release()
        {
            return [this](cluster_page_ref ref)
            {
                pages.erase(base_of.at({ref.mesh, ref.page}));
                base_of.erase({ref.mesh, ref.page});
                ++released;
            };
        }
    };

    // Runs updates, asking for every page, until every page is resident or
    // the patience is spent. @p io, null for pages in memory, is served
    // between two updates as the engine does between two frames, which a
    // build without an I/O thread needs.
    bool stream_everything(rendering_engine::cluster_page_streamer& streamer,
                           rendering_engine::cluster_mesh_id mesh,
                           std::size_t pages,
                           core::async_io* io)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{20};
        while (std::chrono::steady_clock::now() < deadline)
        {
            for (std::uint32_t page = 0; page < pages; ++page)
            {
                streamer.request(mesh, page, 1.0f);
            }
            streamer.update();
            if (streamer.stats().residency.resident_pages == pages)
            {
                return true;
            }
            if (io != nullptr)
            {
                io->serve_pending();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        return false;
    }
} // namespace

TEST_CASE("cluster page streamer: pages read as ranges of the cooked model arrive with their payloads")
{
    assets::gltf_document document;
    document.identity = "gltf:sphere.glb";
    assets::gltf_primitive& primitive = document.primitives.emplace_back();
    primitive.key = document.identity + "#mesh0/0";
    primitive.geometry = paged_sphere();
    const assets::cluster_paging& written = primitive.geometry.cluster_pages;
    REQUIRE(written.pages.size() > 3);
    const std::vector<std::byte> bytes = assets::write_cooked_model(document, {});
    const std::optional<std::uint64_t> section = assets::cooked_model_page_section(bytes);
    REQUIRE(section.has_value());

    const tests::temporary_directory directory;
    directory.write_file("sphere.amodel", std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    core::vfs files;
    files.mount(std::make_unique<core::directory_mount>(directory.path()));
    core::async_io io{files};

    // The pages as the loader reads them: without their payloads.
    const assets::gltf_document read = assets::read_cooked_model(
        std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()}, "sphere.glb", {});
    auto paging = std::make_shared<const assets::cluster_paging>(read.primitives.at(0).geometry.cluster_pages);
    REQUIRE(paging->pages.front().bytes.empty());

    pool gpu;
    rendering_engine::cluster_page_streamer streamer;
    streamer.init(&io, 1u << 30u, 4, gpu.upload(), gpu.release());
    const auto mesh = streamer.add_mesh(paging, {.file = "sphere.amodel", .section = *section});
    REQUIRE(stream_everything(streamer, mesh, paging->pages.size(), &io));
    CHECK(streamer.stats().read_bytes_total > 0);

    const std::span<const std::uint32_t> bases = streamer.page_bases(mesh);
    for (std::uint32_t page = 0; page < paging->pages.size(); ++page)
    {
        CHECK(gpu.pages.at(bases[page]) == written.pages[page].bytes);
    }
    std::vector<std::uint32_t> table;
    streamer.write_group_table(mesh, table);
    REQUIRE(table.size() == paging->groups.size());
    for (std::size_t g = 0; g < table.size(); ++g)
    {
        CHECK(table[g] == bases[paging->groups[g].page]);
    }

    // Removing the mesh releases every page it held.
    streamer.remove_mesh(mesh);
    CHECK(gpu.released == paging->pages.size());
    CHECK(gpu.pages.empty());
    streamer.quit();
}

TEST_CASE("cluster page streamer: in-memory pages stream within the budget, and a failed upload is asked for again")
{
    auto paging = std::make_shared<const assets::cluster_paging>(paged_sphere().cluster_pages);
    std::uint64_t roots = 0;
    std::uint64_t total = 0;
    for (const assets::cluster_page& page : paging->pages)
    {
        roots += page.dependencies.empty() ? page.size : 0;
        total += page.size;
    }
    REQUIRE(total > roots * 2);

    pool gpu;
    bool refuse = true;
    rendering_engine::cluster_page_streamer streamer;
    const auto upload = gpu.upload();
    streamer.init(
        nullptr,
        total,
        64,
        [&](cluster_page_ref ref,
            const assets::cluster_page& page,
            std::span<const std::byte> payload) -> std::optional<std::uint32_t>
        {
            // The first non-root page is refused once: the pool was full.
            if (refuse && !page.dependencies.empty())
            {
                refuse = false;
                return std::nullopt;
            }
            return upload(ref, page, payload);
        },
        gpu.release());
    const auto mesh = streamer.add_mesh(paging, {});
    REQUIRE(stream_everything(streamer, mesh, paging->pages.size(), nullptr));
    CHECK_FALSE(refuse);

    // Half the budget: the next update evicts down to it, the roots kept.
    streamer.set_budget(total / 2);
    streamer.update();
    CHECK(streamer.stats().residency.resident_bytes <= total / 2);
    CHECK(streamer.stats().released_pages > 0);
    CHECK(gpu.released == streamer.stats().released_pages);
    for (std::uint32_t page = 0; page < paging->pages.size(); ++page)
    {
        if (paging->pages[page].dependencies.empty())
        {
            CHECK(streamer.residency().is_resident(mesh, page));
        }
    }
    streamer.quit();
}
