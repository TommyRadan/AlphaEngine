// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <assets/cluster_hierarchy.hpp>
#include <assets/cluster_pages.hpp>
#include <assets/cooked_model.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/mesh_optimize.hpp>
#include <assets/vertex.hpp>
#include <core/math/vec3.hpp>

namespace
{
    using position = std::array<float, 3>;

    position position_at(const std::byte* record)
    {
        position p{};
        std::memcpy(p.data(), record, sizeof(p));
        return p;
    }

    // A UV sphere welded into a closed surface, clustered with its
    // hierarchy the way the cook builds them.
    assets::mesh_data sphere_hierarchy()
    {
        const assets::mesh_data source = assets::mesh_generators::generate(assets::mesh_generators::sphere{64, 128});
        std::map<position, uint32_t> welded;
        std::vector<assets::vertex_position> vertices;
        std::vector<uint32_t> indices;
        for (std::size_t t = 0; t < source.indices.size(); t += 3)
        {
            std::array<uint32_t, 3> corners{};
            for (std::size_t c = 0; c < 3; ++c)
            {
                const position p =
                    position_at(source.vertex_bytes.data() + std::size_t{source.indices[t + c]} * source.vertex_stride);
                // The seam's two columns meet within rounding, not bit for bit.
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
        return mesh;
    }

    // A cluster's triangles, as the corners' positions, read from its page's
    // payload @p payload.
    std::vector<std::array<position, 3>>
    page_triangles(const assets::mesh_data& mesh, uint32_t cluster, std::span<const std::byte> payload)
    {
        const assets::cluster_paging& paging = mesh.cluster_pages;
        const assets::cluster_page& page = paging.pages[paging.groups[paging.group[cluster]].page];
        const std::span<const uint32_t> words = assets::cluster_page_geometry(page, payload);
        const std::span<const std::byte> vertices = assets::cluster_page_vertices(page, payload, mesh.vertex_stride);
        REQUIRE(!words.empty());
        REQUIRE(!vertices.empty());
        const uint32_t at = paging.geometry[cluster];
        const uint32_t used = words[at];
        const uint32_t triangles = mesh.cluster_hierarchy[cluster].index_count / 3;
        REQUIRE(at + 1 + used + triangles <= words.size());
        std::vector<std::array<position, 3>> out;
        for (uint32_t t = 0; t < triangles; ++t)
        {
            const uint32_t packed = words[at + 1 + used + t];
            std::array<position, 3> corners{};
            for (uint32_t c = 0; c < 3; ++c)
            {
                const uint32_t local = (packed >> (c * 8)) & 0xffu;
                REQUIRE(local < used);
                const uint32_t vertex = words[at + 1 + local];
                REQUIRE(vertex < page.vertex_count);
                corners[c] = position_at(vertices.data() + std::size_t{vertex} * mesh.vertex_stride);
            }
            out.push_back(corners);
        }
        return out;
    }

    // The clusters a renderer streaming the pages @p resident holds draws at
    // object-space error @p threshold: those of a held group whose parent's
    // error is above it and whose own is within it, or whose finer source
    // group is not held, so it stands in for it.
    std::vector<uint32_t>
    streamed_cut(const assets::mesh_data& mesh, const std::set<uint32_t>& resident, float threshold)
    {
        const assets::cluster_paging& paging = mesh.cluster_pages;
        const auto held = [&](uint32_t group) { return resident.contains(paging.groups[group].page); };
        std::vector<uint32_t> drawn;
        for (uint32_t c = 0; c < mesh.cluster_hierarchy.size(); ++c)
        {
            const assets::mesh_cluster& cluster = mesh.cluster_hierarchy[c];
            const uint32_t source = paging.source[c];
            const bool finer_held = source != assets::no_cluster_group && held(source);
            const bool fine_enough =
                cluster.lod_error <= threshold || (source != assets::no_cluster_group && !finer_held);
            if (held(paging.group[c]) && cluster.parent_error > threshold && fine_enough)
            {
                drawn.push_back(c);
            }
        }
        return drawn;
    }

    // Whether every edge of the triangles is shared by exactly two of them.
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

    // The pages @p resident with every page each depends on.
    std::set<uint32_t> with_dependencies(const assets::mesh_data& mesh, std::set<uint32_t> resident)
    {
        for (auto page = resident.rbegin(); page != resident.rend(); ++page)
        {
            for (const uint32_t dependency : mesh.cluster_pages.pages[*page].dependencies)
            {
                resident.insert(dependency);
            }
        }
        // Dependencies come before their pages, so one pass from the last
        // page down misses only those added below the page it reached.
        std::set<uint32_t> closed_set;
        std::vector<uint32_t> pending(resident.begin(), resident.end());
        while (!pending.empty())
        {
            const uint32_t page = pending.back();
            pending.pop_back();
            if (!closed_set.insert(page).second)
            {
                continue;
            }
            for (const uint32_t dependency : mesh.cluster_pages.pages[page].dependencies)
            {
                pending.push_back(dependency);
            }
        }
        return closed_set;
    }
} // namespace

TEST_CASE("cluster pages: every cluster of the hierarchy lies in one group of one page, groups whole")
{
    assets::mesh_data mesh = sphere_hierarchy();
    REQUIRE(!mesh.cluster_hierarchy.empty());
    const uint32_t pages = assets::build_cluster_pages(mesh, {.page_size = 16 * 1024});
    REQUIRE(pages > 2);
    const assets::cluster_paging& paging = mesh.cluster_pages;
    CHECK(paging.pages.size() == pages);
    const std::size_t clusters = mesh.cluster_hierarchy.size();
    REQUIRE(paging.members.size() == clusters);
    REQUIRE(paging.group.size() == clusters);

    std::set<uint32_t> seen;
    uint32_t next_group = 0;
    for (uint32_t p = 0; p < paging.pages.size(); ++p)
    {
        const assets::cluster_page& page = paging.pages[p];
        CHECK(page.first_group == next_group);
        CHECK(page.group_count > 0);
        next_group += page.group_count;
        CHECK(page.size == page.bytes.size());
        CHECK(page.size == page.geometry_words * 4 + page.vertex_count * mesh.vertex_stride);
        for (uint32_t g = page.first_group; g < page.first_group + page.group_count; ++g)
        {
            const assets::cluster_group& group = paging.groups[g];
            CHECK(group.page == p);
            for (uint32_t m = group.first_member; m < group.first_member + group.member_count; ++m)
            {
                const uint32_t c = paging.members[m];
                CHECK(seen.insert(c).second);
                CHECK(paging.group[c] == g);
                // A group's clusters share their parent.
                const assets::mesh_cluster& first = mesh.cluster_hierarchy[paging.members[group.first_member]];
                CHECK(mesh.cluster_hierarchy[c].parent_error == first.parent_error);
            }
        }
    }
    CHECK(next_group == paging.groups.size());
    CHECK(seen.size() == clusters);

    // Built once: a second call leaves the pages alone.
    CHECK(assets::build_cluster_pages(mesh) == 0);
    CHECK(mesh.cluster_pages.pages.size() == pages);

    // Geometry without a hierarchy gets no pages.
    assets::mesh_data flat = assets::mesh_generators::generate(assets::mesh_generators::box{});
    CHECK(assets::build_cluster_pages(flat) == 0);
    CHECK(flat.cluster_pages.empty());
}

TEST_CASE("cluster pages: a page depends only on pages before it, and the root pages on none")
{
    assets::mesh_data mesh = sphere_hierarchy();
    assets::build_cluster_pages(mesh, {.page_size = 16 * 1024});
    const assets::cluster_paging& paging = mesh.cluster_pages;
    REQUIRE(!paging.empty());

    // The root group, whose clusters no group simplified further, is first
    // and in a page with no dependencies.
    CHECK(paging.groups.front().parents.empty());
    CHECK(paging.pages.front().dependencies.empty());
    std::size_t root_pages = 0;
    for (uint32_t p = 0; p < paging.pages.size(); ++p)
    {
        const assets::cluster_page& page = paging.pages[p];
        bool root = true;
        for (uint32_t g = page.first_group; g < page.first_group + page.group_count; ++g)
        {
            root = root && paging.groups[g].parents.empty();
            for (const uint32_t parent : paging.groups[g].parents)
            {
                // A parent shares the group's page, which is held whole, or
                // lies in a page before it that the page depends on.
                const uint32_t parent_page = paging.groups[parent].page;
                CHECK(parent_page <= p);
                if (parent_page != p)
                {
                    CHECK(std::find(page.dependencies.begin(), page.dependencies.end(), parent_page) !=
                          page.dependencies.end());
                }
            }
        }
        CHECK(root == page.dependencies.empty());
        root_pages += root ? 1 : 0;
        for (const uint32_t dependency : page.dependencies)
        {
            CHECK(dependency < p);
        }
        // A page stays within its size, but for its last group.
        const std::size_t size = page.bytes.size();
        if (page.group_count > 1)
        {
            CHECK(size < 2 * 16 * 1024);
        }
    }
    CHECK(root_pages >= 1);
    CHECK(root_pages < paging.pages.size());

    // A coarser cluster's source group lists the cluster's group among its
    // parents; a full-level cluster has none.
    for (uint32_t c = 0; c < mesh.cluster_hierarchy.size(); ++c)
    {
        const uint32_t source = paging.source[c];
        if (c < mesh.clusters.size())
        {
            CHECK(source == assets::no_cluster_group);
            continue;
        }
        REQUIRE(source != assets::no_cluster_group);
        const std::vector<uint32_t>& parents = paging.groups[source].parents;
        CHECK(std::find(parents.begin(), parents.end(), paging.group[c]) != parents.end());
        CHECK(mesh.cluster_hierarchy[c].lod_error >=
              mesh.cluster_hierarchy[paging.members[paging.groups[source].first_member]].lod_error);
    }
}

TEST_CASE("cluster pages: a page's geometry draws its clusters' triangles")
{
    assets::mesh_data mesh = sphere_hierarchy();
    assets::build_cluster_pages(mesh);
    const assets::cluster_paging& paging = mesh.cluster_pages;
    REQUIRE(!paging.empty());
    for (uint32_t c = 0; c < mesh.cluster_hierarchy.size(); ++c)
    {
        const assets::mesh_cluster& cluster = mesh.cluster_hierarchy[c];
        const assets::cluster_page& page = paging.pages[paging.groups[paging.group[c]].page];
        const std::vector<std::array<position, 3>> triangles = page_triangles(mesh, c, page.bytes);
        REQUIRE(triangles.size() == cluster.index_count / 3);
        for (uint32_t t = 0; t < triangles.size(); ++t)
        {
            for (uint32_t corner = 0; corner < 3; ++corner)
            {
                const uint32_t vertex = mesh.indices[cluster.first_index + t * 3 + corner];
                CHECK(triangles[t][corner] ==
                      position_at(mesh.vertex_bytes.data() + std::size_t{vertex} * mesh.vertex_stride));
            }
        }
    }

    // A payload too short for its page reads as nothing.
    const assets::cluster_page& first = paging.pages.front();
    CHECK(assets::cluster_page_geometry(first, std::span{first.bytes}.first(2)).empty());
    CHECK(assets::cluster_page_vertices(first, std::span{first.bytes}.first(first.bytes.size() - 1), mesh.vertex_stride)
              .empty());
}

TEST_CASE("cluster pages: any held set of pages with their dependencies draws a closed surface at every error")
{
    assets::mesh_data mesh = sphere_hierarchy();
    assets::build_cluster_pages(mesh, {.page_size = 8 * 1024});
    const assets::cluster_paging& paging = mesh.cluster_pages;
    REQUIRE(paging.pages.size() > 4);
    float largest = 0.0f;
    for (const assets::mesh_cluster& cluster : mesh.cluster_hierarchy)
    {
        largest = std::max(largest, cluster.lod_error);
    }

    // The root pages alone, a prefix of the pages, every page, and every
    // third page with its dependencies: each a set a renderer can hold.
    std::vector<std::set<uint32_t>> held;
    held.push_back(with_dependencies(mesh, {0}));
    held.push_back(with_dependencies(mesh, {static_cast<uint32_t>(paging.pages.size() / 2)}));
    std::set<uint32_t> all;
    std::set<uint32_t> thirds;
    for (uint32_t p = 0; p < paging.pages.size(); ++p)
    {
        all.insert(p);
        if (p % 3 == 2)
        {
            thirds.insert(p);
        }
    }
    held.push_back(all);
    held.push_back(with_dependencies(mesh, thirds));

    for (const std::set<uint32_t>& resident : held)
    {
        for (const float fraction : {0.0f, 0.05f, 0.25f, 1.0f})
        {
            const float threshold = largest * fraction;
            std::vector<std::array<position, 3>> triangles;
            for (const uint32_t c : streamed_cut(mesh, resident, threshold))
            {
                const assets::cluster_page& page = paging.pages[paging.groups[paging.group[c]].page];
                const auto drawn = page_triangles(mesh, c, page.bytes);
                triangles.insert(triangles.end(), drawn.begin(), drawn.end());
            }
            INFO("held pages: ", resident.size(), " of ", paging.pages.size(), ", threshold ", threshold);
            CHECK(closed(triangles));
        }
    }
}

TEST_CASE("cluster pages: a cooked model holds the payloads in its page section and reads back the pages")
{
    assets::gltf_document document;
    document.identity = "gltf:pages.glb";
    assets::gltf_primitive& primitive = document.primitives.emplace_back();
    primitive.key = document.identity + "#mesh0/0";
    primitive.geometry = sphere_hierarchy();
    assets::build_cluster_pages(primitive.geometry, {.page_size = 16 * 1024});
    const assets::cluster_paging& written = primitive.geometry.cluster_pages;
    REQUIRE(!written.empty());

    const std::vector<std::byte> bytes = assets::write_cooked_model(document, {});
    const std::optional<uint64_t> section = assets::cooked_model_page_section(bytes);
    REQUIRE(section.has_value());
    REQUIRE(*section < bytes.size());

    const assets::gltf_document read = assets::read_cooked_model(
        std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()}, "pages.glb", {});
    const assets::cluster_paging& paging = read.primitives.at(0).geometry.cluster_pages;
    REQUIRE(paging.pages.size() == written.pages.size());
    CHECK(paging.members == written.members);
    CHECK(paging.group == written.group);
    CHECK(paging.source == written.source);
    CHECK(paging.geometry == written.geometry);
    REQUIRE(paging.groups.size() == written.groups.size());
    for (std::size_t g = 0; g < paging.groups.size(); ++g)
    {
        CHECK(paging.groups[g].parents == written.groups[g].parents);
        CHECK(paging.groups[g].page == written.groups[g].page);
    }
    for (std::size_t p = 0; p < paging.pages.size(); ++p)
    {
        const assets::cluster_page& page = paging.pages[p];
        CHECK(page.bytes.empty());
        CHECK(page.dependencies == written.pages[p].dependencies);
        REQUIRE(*section + page.offset + page.size <= bytes.size() - assets::cooked_model_trailer_size);
        // The page's payload, read as a range of the file.
        CHECK(std::memcmp(bytes.data() + *section + page.offset, written.pages[p].bytes.data(), page.size) == 0);
    }

    // The document alone, without its page section, reads the same.
    const assets::gltf_document document_only = assets::read_cooked_model(
        std::string_view{reinterpret_cast<const char*>(bytes.data()), static_cast<std::size_t>(*section)},
        "pages.glb",
        {});
    CHECK(document_only.primitives.at(0).geometry.cluster_pages.pages.size() == paging.pages.size());

    // A model without pages has no page section.
    primitive.geometry.cluster_pages = {};
    const std::vector<std::byte> plain = assets::write_cooked_model(document, {});
    CHECK_FALSE(assets::cooked_model_page_section(plain).has_value());
}
