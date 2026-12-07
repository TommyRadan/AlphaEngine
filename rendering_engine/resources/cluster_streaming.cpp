// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/cluster_streaming.hpp>

#include <algorithm>
#include <cmath>

#include <assets/cluster_pages.hpp>
#include <core/log.hpp>
#include <core/profiler.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace rendering_engine
{
    namespace
    {
        // A page's absolute geometry and indices: each cluster's vertex list
        // turned from page vertices into vertices of the arena page's buffer
        // from @p first_vertex, and its triangles as indices into the same,
        // with where each cluster's run starts among them.
        struct page_geometry
        {
            std::vector<std::uint32_t> words;
            std::vector<std::uint32_t> indices;
            std::vector<std::uint32_t> run_start;
        };

        // False when the payload's geometry does not hold the page's
        // clusters.
        bool build_page_geometry(const assets::cluster_paging& paging,
                                 const std::vector<assets::mesh_cluster>& clusters,
                                 std::uint32_t page,
                                 std::span<const std::uint32_t> words,
                                 std::uint32_t first_vertex,
                                 page_geometry& out)
        {
            const assets::cluster_page& entry = paging.pages[page];
            out.words.assign(words.begin(), words.end());
            for (std::uint32_t g = entry.first_group; g < entry.first_group + entry.group_count; ++g)
            {
                const assets::cluster_group& group = paging.groups[g];
                for (std::uint32_t m = group.first_member; m < group.first_member + group.member_count; ++m)
                {
                    const std::uint32_t c = paging.members[m];
                    const std::uint32_t at = paging.geometry[c];
                    if (at >= words.size())
                    {
                        return false;
                    }
                    const std::uint32_t used = words[at];
                    const std::uint32_t triangles = clusters[c].index_count / 3;
                    if (static_cast<std::size_t>(at) + 1 + used + triangles > words.size())
                    {
                        return false;
                    }
                    for (std::uint32_t v = 0; v < used; ++v)
                    {
                        if (words[at + 1 + v] >= entry.vertex_count)
                        {
                            return false;
                        }
                        out.words[at + 1 + v] = words[at + 1 + v] + first_vertex;
                    }
                    out.run_start.push_back(static_cast<std::uint32_t>(out.indices.size()));
                    for (std::uint32_t t = 0; t < triangles; ++t)
                    {
                        const std::uint32_t packed = words[at + 1 + used + t];
                        for (std::uint32_t corner = 0; corner < 3; ++corner)
                        {
                            const std::uint32_t local = (packed >> (corner * 8)) & 0xffu;
                            if (local >= used)
                            {
                                return false;
                            }
                            out.indices.push_back(out.words[at + 1 + local]);
                        }
                    }
                }
            }
            return true;
        }
    } // namespace

    cluster_streaming::~cluster_streaming()
    {
        quit();
    }

    void cluster_streaming::init(
        gpu::device& device, core::async_io* io, bool enabled, std::uint64_t budget_bytes, std::uint32_t max_loading)
    {
        quit();
        m_device = &device;
        m_enabled = enabled;
        m_streamer.init(
            io,
            budget_bytes,
            max_loading,
            [this](cluster_page_ref ref, const assets::cluster_page&, std::span<const std::byte> payload)
            { return upload(m_meshes[ref.mesh], ref.page, payload); },
            [this](cluster_page_ref ref) { release(m_meshes[ref.mesh], ref.page); });
    }

    void cluster_streaming::quit()
    {
        for (mesh_entry& entry : m_meshes)
        {
            entry.expired = true;
        }
        m_streamer.quit();
        m_meshes.clear();
        m_device = nullptr;
        m_enabled = false;
    }

    std::string_view cluster_streaming::refusal(const assets::mesh_data& data) const
    {
        if (!enabled())
        {
            return "cluster streaming is off";
        }
        const assets::cluster_paging& paging = data.cluster_pages;
        if (paging.empty() || data.cluster_hierarchy.empty())
        {
            return "it has no cluster pages";
        }
        if (!paging.pages.front().dependencies.empty() || paging.pages.front().bytes.empty())
        {
            return "its root page is not in memory";
        }
        if (!data.lightmap_uvs.empty())
        {
            return "it has lightmap UVs, which address its vertices";
        }
        if (!data.morph_targets.empty())
        {
            return "it has morph targets";
        }
        return {};
    }

    bool cluster_streaming::place(const std::shared_ptr<mesh_asset>& asset,
                                  const assets::mesh_data& data,
                                  const std::shared_ptr<mesh_arena>& arena)
    {
        if (asset == nullptr || arena == nullptr || !refusal(data).empty())
        {
            return false;
        }
        const assets::cluster_paging& paging = data.cluster_pages;
        const assets::cluster_page& root = paging.pages.front();
        const std::span<const std::byte> payload = root.bytes;
        const std::span<const std::uint32_t> words = assets::cluster_page_geometry(root, payload);
        const std::span<const std::byte> vertices = assets::cluster_page_vertices(root, payload, data.vertex_stride);
        if (words.empty() || vertices.empty())
        {
            return false;
        }

        // The root page first: it picks the arena page every other page of
        // the mesh goes to.
        page_geometry geometry;
        // A first pass only counts the indices; the vertices' place is not
        // known yet.
        if (!build_page_geometry(paging, data.cluster_hierarchy, 0, words, 0, geometry))
        {
            return false;
        }
        const std::optional<cluster_page_placement> placed = arena->reserve_cluster_page(
            std::nullopt, vertices.size(), data.vertex_stride, geometry.indices.size(), words.size());
        if (!placed.has_value())
        {
            return false;
        }
        const std::optional<mesh_arena_allocation> records =
            arena->place_cluster_records(placed->page, data.cluster_hierarchy, cluster_absent);
        if (!records.has_value())
        {
            arena->free_cluster_page(*placed);
            return false;
        }

        const cluster_mesh_id id =
            m_streamer.add_mesh(std::make_shared<const assets::cluster_paging>(paging), {paging.file, paging.section});
        if (id >= m_meshes.size())
        {
            m_meshes.resize(id + 1);
        }
        mesh_entry& entry = m_meshes[id];
        entry = mesh_entry{};
        entry.asset = asset;
        entry.key = asset.get();
        entry.paging = asset->cluster_pages != nullptr ? asset->cluster_pages
                                                       : std::make_shared<const assets::cluster_paging>(paging);
        entry.arena = arena;
        entry.records = *records;
        entry.clusters = data.cluster_hierarchy;
        entry.vertex_stride = data.vertex_stride;
        entry.first_index = static_cast<std::uint32_t>(placed->indices.offset / sizeof(std::uint32_t));
        entry.sourced_by.assign(paging.groups.size(), {});
        entry.placements.assign(paging.pages.size(), std::nullopt);
        entry.live = true;
        for (std::uint32_t c = 0; c < paging.source.size(); ++c)
        {
            if (paging.source[c] != assets::no_cluster_group)
            {
                entry.sourced_by[paging.source[c]].push_back(c);
                arena->patch_cluster(entry.records, c, cluster_word::flags, cluster_absent | cluster_source_absent);
            }
        }

        // The root page, placed in what was reserved.
        geometry = {};
        const std::uint32_t first_vertex = mesh_arena::first_vertex_of(*placed, data.vertex_stride);
        build_page_geometry(paging, data.cluster_hierarchy, 0, words, first_vertex, geometry);
        arena->write_cluster_page(*placed, vertices.data(), geometry.indices, geometry.words);
        entry.placements[0] = *placed;
        std::uint32_t run = 0;
        for (std::uint32_t g = root.first_group; g < root.first_group + root.group_count; ++g)
        {
            const assets::cluster_group& group = paging.groups[g];
            for (std::uint32_t m = group.first_member; m < group.first_member + group.member_count; ++m)
            {
                const std::uint32_t c = paging.members[m];
                arena->patch_cluster(entry.records, c, cluster_word::first_index, geometry.run_start[run++]);
                arena->patch_cluster(entry.records,
                                     c,
                                     cluster_word::geometry,
                                     static_cast<std::uint32_t>(placed->geometry.offset) + paging.geometry[c]);
                const std::uint32_t flags = arena->cluster_word_of(entry.records, c, cluster_word::flags);
                arena->patch_cluster(entry.records, c, cluster_word::flags, flags & ~cluster_absent);
            }
            for (const std::uint32_t standing : entry.sourced_by[g])
            {
                const std::uint32_t flags = arena->cluster_word_of(entry.records, standing, cluster_word::flags);
                arena->patch_cluster(entry.records, standing, cluster_word::flags, flags & ~cluster_source_absent);
            }
        }
        m_streamer.adopt(id, 0, static_cast<std::uint32_t>(placed->geometry.offset));
        arena->flush_cluster_patches();

        // The mesh draws its root page whole, from vertex 0 of the arena page.
        asset->arena = arena;
        asset->allocation = *records;
        asset->streamed = true;
        asset->vertex_buffer = arena->vertex_buffer(placed->page);
        asset->index_buffer = arena->index_buffer(placed->page);
        asset->base_vertex = 0;
        asset->first_index = entry.first_index;
        asset->index_count = static_cast<std::uint32_t>(geometry.indices.size());
        asset->vertex_count = first_vertex + root.vertex_count;
        asset->first_cluster = static_cast<std::uint32_t>(records->clusters.offset);
        asset->lods.clear();
        return true;
    }

    std::optional<std::uint32_t>
    cluster_streaming::upload(mesh_entry& entry, std::uint32_t page, std::span<const std::byte> payload)
    {
        if (!entry.live || entry.expired || entry.whole.has_value() || entry.asset.expired() ||
            page >= entry.placements.size())
        {
            return std::nullopt;
        }
        const assets::cluster_paging& paging = *entry.paging;
        const assets::cluster_page& description = paging.pages[page];
        const std::span<const std::uint32_t> words = assets::cluster_page_geometry(description, payload);
        const std::span<const std::byte> vertices =
            assets::cluster_page_vertices(description, payload, entry.vertex_stride);
        page_geometry geometry;
        if (words.empty() || vertices.empty() || !build_page_geometry(paging, entry.clusters, page, words, 0, geometry))
        {
            LOG_WRN("cluster streaming: page %u of a mesh does not hold its clusters' geometry", page);
            return std::nullopt;
        }
        const std::optional<cluster_page_placement> placed = entry.arena->reserve_cluster_page(
            entry.records.page, vertices.size(), entry.vertex_stride, geometry.indices.size(), words.size());
        if (!placed.has_value())
        {
            return std::nullopt;
        }
        geometry = {};
        const std::uint32_t first_vertex = mesh_arena::first_vertex_of(*placed, entry.vertex_stride);
        build_page_geometry(paging, entry.clusters, page, words, first_vertex, geometry);
        entry.arena->write_cluster_page(*placed, vertices.data(), geometry.indices, geometry.words);
        entry.placements[page] = *placed;

        // The page's clusters read as held, at their runs and geometry; the
        // clusters standing in for its groups give way to them.
        const auto first_index = static_cast<std::uint32_t>(placed->indices.offset / sizeof(std::uint32_t));
        std::uint32_t run = 0;
        mesh_arena& arena = *entry.arena;
        for (std::uint32_t g = description.first_group; g < description.first_group + description.group_count; ++g)
        {
            const assets::cluster_group& group = paging.groups[g];
            for (std::uint32_t m = group.first_member; m < group.first_member + group.member_count; ++m)
            {
                const std::uint32_t c = paging.members[m];
                // Relative to the mesh's first index, as the culling adds
                // them back, in unsigned arithmetic that wraps.
                arena.patch_cluster(entry.records,
                                    c,
                                    cluster_word::first_index,
                                    first_index + geometry.run_start[run++] - entry.first_index);
                arena.patch_cluster(entry.records,
                                    c,
                                    cluster_word::geometry,
                                    static_cast<std::uint32_t>(placed->geometry.offset) + paging.geometry[c]);
                const std::uint32_t flags = arena.cluster_word_of(entry.records, c, cluster_word::flags);
                arena.patch_cluster(entry.records, c, cluster_word::flags, flags & ~cluster_absent);
            }
            for (const std::uint32_t standing : entry.sourced_by[g])
            {
                const std::uint32_t flags = arena.cluster_word_of(entry.records, standing, cluster_word::flags);
                arena.patch_cluster(entry.records, standing, cluster_word::flags, flags & ~cluster_source_absent);
            }
        }
        return static_cast<std::uint32_t>(placed->geometry.offset);
    }

    void cluster_streaming::release(mesh_entry& entry, std::uint32_t page)
    {
        if (page >= entry.placements.size() || !entry.placements[page].has_value())
        {
            return;
        }
        if (!entry.expired && !entry.whole.has_value())
        {
            const assets::cluster_paging& paging = *entry.paging;
            const assets::cluster_page& description = paging.pages[page];
            mesh_arena& arena = *entry.arena;
            for (std::uint32_t g = description.first_group; g < description.first_group + description.group_count; ++g)
            {
                const assets::cluster_group& group = paging.groups[g];
                for (std::uint32_t m = group.first_member; m < group.first_member + group.member_count; ++m)
                {
                    const std::uint32_t c = paging.members[m];
                    const std::uint32_t flags = arena.cluster_word_of(entry.records, c, cluster_word::flags);
                    arena.patch_cluster(entry.records, c, cluster_word::flags, flags | cluster_absent);
                    arena.patch_cluster(entry.records, c, cluster_word::geometry, no_cluster_geometry);
                }
                for (const std::uint32_t standing : entry.sourced_by[g])
                {
                    const std::uint32_t flags = arena.cluster_word_of(entry.records, standing, cluster_word::flags);
                    arena.patch_cluster(entry.records, standing, cluster_word::flags, flags | cluster_source_absent);
                }
            }
        }
        entry.arena->free_cluster_page(*entry.placements[page]);
        entry.placements[page].reset();
    }

    cluster_streaming::mesh_entry* cluster_streaming::find(const mesh_asset& asset)
    {
        if (!asset.streamed)
        {
            return nullptr;
        }
        for (mesh_entry& entry : m_meshes)
        {
            if (entry.live && !entry.expired && entry.key == &asset)
            {
                return &entry;
            }
        }
        return nullptr;
    }

    const cluster_streaming::mesh_entry* cluster_streaming::find(const mesh_asset& asset) const
    {
        return const_cast<cluster_streaming*>(this)->find(asset);
    }

    void cluster_streaming::request(const mesh_asset& asset, std::uint32_t page, float priority)
    {
        const mesh_entry* entry = find(asset);
        if (entry != nullptr)
        {
            m_streamer.request(static_cast<cluster_mesh_id>(entry - m_meshes.data()), page, priority);
        }
    }

    std::uint32_t cluster_streaming::cluster_flags(const mesh_asset& asset, std::uint32_t cluster) const
    {
        const mesh_entry* entry = find(asset);
        return entry != nullptr ? entry->arena->cluster_word_of(entry->records, cluster, cluster_word::flags) : 0u;
    }

    const assets::cluster_paging* cluster_streaming::paging_of(const mesh_asset& asset) const
    {
        const mesh_entry* entry = find(asset);
        return entry != nullptr ? entry->paging.get() : nullptr;
    }

    bool cluster_streaming::held_whole(const mesh_asset& asset) const
    {
        const mesh_entry* entry = find(asset);
        return entry != nullptr && entry->whole.has_value();
    }

    bool cluster_streaming::hold_whole(const mesh_asset& asset)
    {
        mesh_entry* found = find(asset);
        if (found == nullptr)
        {
            return false;
        }
        if (found->whole.has_value())
        {
            return true;
        }
        mesh_entry& entry = *found;
        const std::shared_ptr<mesh_asset> owner = entry.asset.lock();
        if (owner == nullptr)
        {
            return false;
        }
        const assets::cluster_paging& paging = *entry.paging;
        // Every page's payload: in memory, or read from the cooked model.
        std::vector<std::vector<std::byte>> payloads(paging.pages.size());
        for (std::uint32_t page = 0; page < paging.pages.size(); ++page)
        {
            const assets::cluster_page& description = paging.pages[page];
            if (!description.bytes.empty())
            {
                payloads[page] = description.bytes;
                continue;
            }
            std::string error;
            if (paging.file.empty() ||
                !core::default_vfs().read_file_range(
                    paging.file, paging.section + description.offset, description.size, payloads[page], &error))
            {
                LOG_WRN("cluster streaming: a mesh drawn whole keeps streaming: page %u could not be read: %s",
                        page,
                        error.c_str());
                return false;
            }
        }

        // The pages' vertices back to back, each page's words moved to its
        // vertices' place, and the indices of the full level's clusters
        // first, so the whole-mesh range is the full level.
        const std::size_t full_level = owner->clusters.size();
        std::vector<std::byte> vertices;
        std::vector<std::uint32_t> words;
        std::vector<std::uint32_t> page_vertex(paging.pages.size());
        std::vector<std::uint32_t> page_word(paging.pages.size());
        std::uint32_t vertex_total = 0;
        for (std::uint32_t page = 0; page < paging.pages.size(); ++page)
        {
            const assets::cluster_page& description = paging.pages[page];
            const std::span<const std::uint32_t> page_words =
                assets::cluster_page_geometry(description, payloads[page]);
            const std::span<const std::byte> page_vertices =
                assets::cluster_page_vertices(description, payloads[page], entry.vertex_stride);
            if (page_words.empty() || page_vertices.empty())
            {
                LOG_WRN("cluster streaming: a mesh drawn whole keeps streaming: page %u is not whole", page);
                return false;
            }
            page_vertex[page] = vertex_total;
            page_word[page] = static_cast<std::uint32_t>(words.size());
            vertices.insert(vertices.end(), page_vertices.begin(), page_vertices.end());
            words.insert(words.end(), page_words.begin(), page_words.end());
            vertex_total += description.vertex_count;
        }
        std::uint64_t index_total = 0;
        for (const assets::mesh_cluster& cluster : entry.clusters)
        {
            index_total += cluster.index_count;
        }
        const std::optional<cluster_page_placement> placed = entry.arena->reserve_cluster_page(
            entry.records.page, vertices.size(), entry.vertex_stride, index_total, words.size());
        if (!placed.has_value())
        {
            LOG_WRN("cluster streaming: a mesh drawn whole keeps streaming: its arena page has no room for it");
            return false;
        }
        const std::uint32_t first_vertex = mesh_arena::first_vertex_of(*placed, entry.vertex_stride);

        // Each cluster's vertex list moved to the run, and its triangles as
        // indices, the full level's first.
        std::vector<std::uint32_t> runs(entry.clusters.size());
        std::vector<std::uint32_t> indices;
        indices.reserve(static_cast<std::size_t>(index_total));
        for (const bool full : {true, false})
        {
            for (std::uint32_t c = 0; c < entry.clusters.size(); ++c)
            {
                if ((c < full_level) != full)
                {
                    continue;
                }
                const std::uint32_t page = paging.groups[paging.group[c]].page;
                const std::uint32_t at = page_word[page] + paging.geometry[c];
                const std::uint32_t used = words[at];
                runs[c] = static_cast<std::uint32_t>(indices.size());
                for (std::uint32_t t = 0; t < entry.clusters[c].index_count / 3; ++t)
                {
                    const std::uint32_t packed = words[at + 1 + used + t];
                    for (std::uint32_t corner = 0; corner < 3; ++corner)
                    {
                        const std::uint32_t local = words[at + 1 + ((packed >> (corner * 8)) & 0xffu)];
                        indices.push_back(first_vertex + page_vertex[page] + local);
                    }
                }
            }
        }
        for (std::uint32_t page = 0; page < paging.pages.size(); ++page)
        {
            const std::uint32_t end =
                page + 1 < paging.pages.size() ? page_word[page + 1] : static_cast<std::uint32_t>(words.size());
            // Rewrite only the vertex lists, which each cluster's first word counts.
            const assets::cluster_page& description = paging.pages[page];
            for (std::uint32_t g = description.first_group; g < description.first_group + description.group_count; ++g)
            {
                const assets::cluster_group& group = paging.groups[g];
                for (std::uint32_t m = group.first_member; m < group.first_member + group.member_count; ++m)
                {
                    const std::uint32_t at = page_word[page] + paging.geometry[paging.members[m]];
                    const std::uint32_t used = words[at];
                    for (std::uint32_t v = 0; v < used && at + 1 + v < end; ++v)
                    {
                        words[at + 1 + v] += first_vertex + page_vertex[page];
                    }
                }
            }
        }

        // No more streaming: the pages' ranges go, the whole mesh is
        // written and every record names its place in it. The mesh stays
        // with the streamer, which no longer uploads or patches it, so its
        // id is not handed to another mesh while it lives.
        entry.whole = *placed;
        for (std::uint32_t page = 0; page < entry.placements.size(); ++page)
        {
            release(entry, page);
        }
        entry.arena->write_cluster_page(*placed, vertices.data(), indices, words);
        entry.first_index = static_cast<std::uint32_t>(placed->indices.offset / sizeof(std::uint32_t));
        mesh_arena& arena = *entry.arena;
        for (std::uint32_t c = 0; c < entry.clusters.size(); ++c)
        {
            const std::uint32_t page = paging.groups[paging.group[c]].page;
            arena.patch_cluster(entry.records, c, cluster_word::first_index, runs[c]);
            arena.patch_cluster(entry.records,
                                c,
                                cluster_word::geometry,
                                static_cast<std::uint32_t>(placed->geometry.offset) + page_word[page] +
                                    paging.geometry[c]);
            arena.patch_cluster(entry.records, c, cluster_word::flags, 0u);
        }
        arena.flush_cluster_patches();
        std::uint32_t full_indices = 0;
        for (std::size_t c = 0; c < full_level && c < entry.clusters.size(); ++c)
        {
            full_indices += entry.clusters[c].index_count;
        }
        owner->first_index = entry.first_index;
        owner->index_count = full_indices;
        owner->vertex_count = first_vertex + vertex_total;
        LOG_DBG("cluster streaming: a mesh drawn whole is held whole, %u vertices", vertex_total);
        return true;
    }

    std::size_t cluster_streaming::mesh_count() const noexcept
    {
        return static_cast<std::size_t>(
            std::count_if(m_meshes.begin(), m_meshes.end(), [](const mesh_entry& entry) { return entry.live; }));
    }

    void cluster_streaming::update()
    {
        if (!enabled())
        {
            return;
        }
        PROFILE_SCOPE("cluster streaming");
        // A mesh whose asset is gone: its records went with it, so its
        // pages only give their ranges back.
        for (cluster_mesh_id id = 0; id < m_meshes.size(); ++id)
        {
            mesh_entry& entry = m_meshes[id];
            if (entry.live && entry.asset.expired())
            {
                entry.expired = true;
                m_streamer.remove_mesh(id);
                for (std::uint32_t page = 0; page < entry.placements.size(); ++page)
                {
                    release(entry, page);
                }
                if (entry.whole.has_value())
                {
                    entry.arena->free_cluster_page(*entry.whole);
                }
                entry = mesh_entry{};
            }
        }
        // A mesh a whole-mesh path drew is held whole from now on.
        for (mesh_entry& entry : m_meshes)
        {
            if (!entry.live || entry.whole.has_value())
            {
                continue;
            }
            const std::shared_ptr<mesh_asset> asset = entry.asset.lock();
            if (asset != nullptr && asset->wants_whole.load(std::memory_order_relaxed))
            {
                hold_whole(*asset);
            }
        }
        m_streamer.update();
        for (mesh_entry& entry : m_meshes)
        {
            if (entry.live)
            {
                entry.arena->flush_cluster_patches();
            }
        }
    }

    void request_cluster_pages(cluster_streaming& streaming,
                               const mesh_asset& asset,
                               const cluster_lod_view& view,
                               const core::math::mat4& world_matrix,
                               float world_scale)
    {
        const assets::cluster_paging* paging = streaming.paging_of(asset);
        if (paging == nullptr)
        {
            return;
        }
        const std::vector<assets::mesh_cluster>& clusters = asset.cluster_hierarchy;
        for (std::uint32_t c = 0; c < clusters.size() && c < paging->group.size(); ++c)
        {
            const cluster_residency residency = cluster_residency_of_flags(streaming.cluster_flags(asset, c));
            if (!residency.present || !cluster_level_selected(view, world_matrix, world_scale, clusters[c], residency))
            {
                continue;
            }
            const assets::mesh_cluster& cluster = clusters[c];
            const float own = projected_cluster_error(
                view, world_matrix, world_scale, cluster.lod_center, cluster.lod_radius, cluster.lod_error);
            // The page drawn stays in use; the finer page it stands in for
            // is wanted by how far its error is over the threshold.
            streaming.request(asset, paging->groups[paging->group[c]].page, 0.0f);
            const std::uint32_t source = paging->source[c];
            if (residency.source_absent && source != assets::no_cluster_group && own > view.threshold)
            {
                streaming.request(asset, paging->groups[source].page, own);
            }
        }
    }

    void collect_cluster_page_demand(const render_world& world,
                                     float viewport_height,
                                     float threshold,
                                     cluster_streaming& streaming)
    {
        if (!streaming.enabled() || streaming.mesh_count() == 0)
        {
            return;
        }
        PROFILE_SCOPE("cluster page demand");
        const camera_proxy* camera = world.camera(world.active_camera());
        if (camera == nullptr)
        {
            return;
        }
        cluster_lod_view view;
        view.eye = core::math::vec3{camera->world.m[12], camera->world.m[13], camera->world.m[14]};
        const float scale = std::fabs(camera->projection.m[5]) * viewport_height * 0.5f;
        view.scale = camera->projection.m[11] != 0.0f ? scale : -scale;
        view.threshold = threshold;
        for (const mesh_proxy& proxy : world.meshes())
        {
            const mesh_description& source = proxy.source;
            if (!proxy.visible || source.overlay || source.mesh == nullptr || !source.mesh->streamed ||
                (source.layer_mask & camera->culling_mask) == 0u || !camera->frustum.intersects(proxy.world_bounds))
            {
                continue;
            }
            float world_scale = 0.0f;
            for (int axis = 0; axis < 3; ++axis)
            {
                const core::math::vec3 column{
                    proxy.world.m[axis * 4], proxy.world.m[axis * 4 + 1], proxy.world.m[axis * 4 + 2]};
                world_scale = std::max(world_scale, core::math::length(column));
            }
            request_cluster_pages(streaming, *source.mesh, view, proxy.world, world_scale);
        }
    }
} // namespace rendering_engine
