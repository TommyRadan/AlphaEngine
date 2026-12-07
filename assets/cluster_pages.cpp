// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/cluster_pages.hpp>

#include <algorithm>
#include <cstring>
#include <map>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace assets
{
    namespace
    {
        // What tells one group from another: the error and sphere its
        // clusters carry as their parent's, the same as the clusters made
        // from it carry as their own.
        using group_key = std::tuple<float, float, float, float, float>;

        group_key parent_key(const mesh_cluster& cluster)
        {
            return {cluster.parent_error,
                    cluster.parent_radius,
                    cluster.parent_center.x,
                    cluster.parent_center.y,
                    cluster.parent_center.z};
        }

        group_key own_key(const mesh_cluster& cluster)
        {
            return {cluster.lod_error,
                    cluster.lod_radius,
                    cluster.lod_center.x,
                    cluster.lod_center.y,
                    cluster.lod_center.z};
        }

        // A group while the pages are built: its clusters, its parents and
        // its depth below the roots.
        struct work_group
        {
            std::vector<uint32_t> members;
            std::vector<uint32_t> parents;
            uint32_t depth{0};
        };

        // Appends @p cluster's geometry to @p words, its vertices as indices
        // into @p page_vertices, which takes those the page did not yet use.
        void append_geometry(const mesh_data& mesh,
                             const mesh_cluster& cluster,
                             std::unordered_map<uint32_t, uint32_t>& page_index,
                             std::vector<uint32_t>& page_vertices,
                             std::vector<uint32_t>& words)
        {
            std::vector<uint32_t> local;
            std::unordered_map<uint32_t, uint32_t> local_index;
            std::vector<uint32_t> triangles;
            for (uint32_t i = 0; i + 2 < cluster.index_count; i += 3)
            {
                uint32_t triangle = 0;
                for (uint32_t corner = 0; corner < 3; ++corner)
                {
                    const uint32_t vertex = mesh.indices[cluster.first_index + i + corner];
                    auto [at, added] = local_index.try_emplace(vertex, static_cast<uint32_t>(local.size()));
                    if (added)
                    {
                        local.push_back(vertex);
                    }
                    triangle |= at->second << (corner * 8);
                }
                triangles.push_back(triangle);
            }
            words.push_back(static_cast<uint32_t>(local.size()));
            for (const uint32_t vertex : local)
            {
                auto [at, added] = page_index.try_emplace(vertex, static_cast<uint32_t>(page_vertices.size()));
                if (added)
                {
                    page_vertices.push_back(vertex);
                }
                words.push_back(at->second);
            }
            words.insert(words.end(), triangles.begin(), triangles.end());
        }
    } // namespace

    uint32_t build_cluster_pages(mesh_data& mesh, const cluster_page_options& options)
    {
        const std::vector<mesh_cluster>& hierarchy = mesh.cluster_hierarchy;
        if (hierarchy.empty() || !mesh.cluster_pages.empty() || mesh.vertex_stride == 0)
        {
            return 0;
        }
        const auto cluster_count = static_cast<uint32_t>(hierarchy.size());
        const std::size_t full_level = mesh.clusters.size();

        // The groups, in the order their first cluster appears.
        std::map<group_key, uint32_t> group_of_key;
        std::vector<work_group> groups;
        std::vector<uint32_t> group(cluster_count);
        for (uint32_t c = 0; c < cluster_count; ++c)
        {
            auto [at, added] = group_of_key.try_emplace(parent_key(hierarchy[c]), static_cast<uint32_t>(groups.size()));
            if (added)
            {
                groups.emplace_back();
            }
            group[c] = at->second;
            groups[at->second].members.push_back(c);
        }
        std::vector<uint32_t> source(cluster_count, no_cluster_group);
        for (uint32_t c = static_cast<uint32_t>(full_level); c < cluster_count; ++c)
        {
            const auto found = group_of_key.find(own_key(hierarchy[c]));
            if (found == group_of_key.end() || found->second == group[c])
            {
                continue;
            }
            source[c] = found->second;
            std::vector<uint32_t>& parents = groups[found->second].parents;
            if (std::find(parents.begin(), parents.end(), group[c]) == parents.end())
            {
                parents.push_back(group[c]);
            }
        }

        // Each group's depth below the roots: one more than its deepest
        // parent's. The graph is acyclic, since errors only grow up it, so
        // relaxing it as many times as there are groups settles it.
        for (std::size_t pass = 0; pass < groups.size(); ++pass)
        {
            bool changed = false;
            for (work_group& item : groups)
            {
                for (const uint32_t parent : item.parents)
                {
                    if (groups[parent].depth + 1 > item.depth)
                    {
                        item.depth = groups[parent].depth + 1;
                        changed = true;
                    }
                }
            }
            if (!changed)
            {
                break;
            }
        }
        std::vector<uint32_t> order(groups.size());
        for (uint32_t g = 0; g < order.size(); ++g)
        {
            order[g] = g;
        }
        std::stable_sort(
            order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return groups[a].depth < groups[b].depth; });
        std::vector<uint32_t> placed(groups.size());
        for (uint32_t at = 0; at < order.size(); ++at)
        {
            placed[order[at]] = at;
        }

        cluster_paging paging;
        paging.group = std::vector<uint32_t>(cluster_count);
        paging.source = std::vector<uint32_t>(cluster_count, no_cluster_group);
        paging.geometry = std::vector<uint32_t>(cluster_count);
        for (uint32_t c = 0; c < cluster_count; ++c)
        {
            paging.group[c] = placed[group[c]];
            paging.source[c] = source[c] == no_cluster_group ? no_cluster_group : placed[source[c]];
        }

        // Fills pages with whole groups, coarsest first.
        std::unordered_map<uint32_t, uint32_t> page_index;
        std::vector<uint32_t> page_vertices;
        std::vector<uint32_t> words;
        const auto close_page = [&]()
        {
            cluster_page& page = paging.pages.back();
            page.vertex_count = static_cast<uint32_t>(page_vertices.size());
            page.geometry_words = static_cast<uint32_t>(words.size());
            page.bytes.resize(words.size() * sizeof(uint32_t) + page_vertices.size() * mesh.vertex_stride);
            std::memcpy(page.bytes.data(), words.data(), words.size() * sizeof(uint32_t));
            std::byte* vertices = page.bytes.data() + words.size() * sizeof(uint32_t);
            for (std::size_t v = 0; v < page_vertices.size(); ++v)
            {
                std::memcpy(vertices + v * mesh.vertex_stride,
                            mesh.vertex_bytes.data() + static_cast<std::size_t>(page_vertices[v]) * mesh.vertex_stride,
                            mesh.vertex_stride);
            }
            page.size = static_cast<uint32_t>(page.bytes.size());
            page_index.clear();
            page_vertices.clear();
            words.clear();
        };
        for (const uint32_t g : order)
        {
            const work_group& item = groups[g];
            const bool root = item.parents.empty();
            if (!paging.pages.empty())
            {
                // A root group shares no page with a group that has parents,
                // so the root pages are the ones a renderer always holds.
                const cluster_page& open = paging.pages.back();
                const bool open_root = paging.groups[open.first_group].parents.empty();
                const std::size_t estimate =
                    words.size() * sizeof(uint32_t) + page_vertices.size() * mesh.vertex_stride;
                if (root != open_root || estimate >= options.page_size)
                {
                    close_page();
                    paging.pages.emplace_back();
                    paging.pages.back().first_group = static_cast<uint32_t>(paging.groups.size());
                }
            }
            else
            {
                paging.pages.emplace_back();
            }
            const auto page_number = static_cast<uint32_t>(paging.pages.size() - 1);
            cluster_page& page = paging.pages.back();
            cluster_group& entry = paging.groups.emplace_back();
            entry.first_member = static_cast<uint32_t>(paging.members.size());
            entry.member_count = static_cast<uint32_t>(item.members.size());
            entry.page = page_number;
            for (const uint32_t parent : item.parents)
            {
                entry.parents.push_back(placed[parent]);
            }
            ++page.group_count;
            for (const uint32_t c : item.members)
            {
                paging.members.push_back(c);
                paging.geometry[c] = static_cast<uint32_t>(words.size());
                append_geometry(mesh, hierarchy[c], page_index, page_vertices, words);
            }
        }
        close_page();

        // The pages each depends on: those of its groups' parents, which the
        // order placed before it.
        for (uint32_t p = 0; p < paging.pages.size(); ++p)
        {
            cluster_page& page = paging.pages[p];
            for (uint32_t g = page.first_group; g < page.first_group + page.group_count; ++g)
            {
                for (const uint32_t parent : paging.groups[g].parents)
                {
                    if (paging.groups[parent].page != p)
                    {
                        page.dependencies.push_back(paging.groups[parent].page);
                    }
                }
            }
            std::sort(page.dependencies.begin(), page.dependencies.end());
            page.dependencies.erase(std::unique(page.dependencies.begin(), page.dependencies.end()),
                                    page.dependencies.end());
        }
        mesh.cluster_pages = std::move(paging);
        return static_cast<uint32_t>(mesh.cluster_pages.pages.size());
    }

    std::span<const uint32_t> cluster_page_geometry(const cluster_page& page,
                                                    std::span<const std::byte> payload) noexcept
    {
        const std::size_t bytes = static_cast<std::size_t>(page.geometry_words) * sizeof(uint32_t);
        if (payload.size() < bytes)
        {
            return {};
        }
        // The payload starts on an allocation's alignment, and its words come first.
        return {reinterpret_cast<const uint32_t*>(payload.data()), page.geometry_words};
    }

    std::span<const std::byte>
    cluster_page_vertices(const cluster_page& page, std::span<const std::byte> payload, uint32_t stride) noexcept
    {
        const std::size_t first = static_cast<std::size_t>(page.geometry_words) * sizeof(uint32_t);
        const std::size_t bytes = static_cast<std::size_t>(page.vertex_count) * stride;
        if (payload.size() < first + bytes)
        {
            return {};
        }
        return payload.subspan(first, bytes);
    }
} // namespace assets
