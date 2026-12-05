// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/mesh_optimize.hpp>

#include <cstddef>
#include <vector>

#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>

#include <meshoptimizer.h>

namespace assets
{
    namespace
    {
        // Whether @p mesh is indexed triangle geometry meshoptimizer can read
        // the positions of.
        bool optimizable(const mesh_data& mesh)
        {
            return mesh.vertex_stride >= sizeof(float) * 3 && !mesh.vertex_bytes.empty() && !mesh.indices.empty() &&
                   mesh.indices.size() % 3 == 0 && mesh.vertex_bytes.size() % mesh.vertex_stride == 0;
        }

        std::size_t vertex_count_of(const mesh_data& mesh)
        {
            return mesh.vertex_bytes.size() / mesh.vertex_stride;
        }

        const float* positions_of(const mesh_data& mesh)
        {
            return reinterpret_cast<const float*>(mesh.vertex_bytes.data());
        }

        // Moves a per-vertex channel (a morph target's offsets, the lightmap
        // UVs) to where @p remap moved its vertices, dropping those of
        // vertices no triangle uses, as the vertex records were; an empty
        // channel stays empty.
        template<typename Value>
        void remap_channel(std::vector<Value>& channel, const std::vector<uint32_t>& remap, std::size_t used)
        {
            if (channel.empty())
            {
                return;
            }
            std::vector<Value> reordered(used);
            meshopt_remapVertexBuffer(reordered.data(), channel.data(), channel.size(), sizeof(Value), remap.data());
            channel = std::move(reordered);
        }
    } // namespace

    bool optimize_mesh(mesh_data& mesh)
    {
        if (!optimizable(mesh) || !mesh.lods.empty())
        {
            return false;
        }
        const std::size_t vertex_count = vertex_count_of(mesh);
        std::vector<uint32_t>& indices = mesh.indices;
        meshopt_optimizeVertexCache(indices.data(), indices.data(), indices.size(), vertex_count);
        // A threshold of 1.05 lets the overdraw pass cost up to 5% of the
        // vertex cache efficiency it just gained.
        meshopt_optimizeOverdraw(indices.data(),
                                 indices.data(),
                                 indices.size(),
                                 positions_of(mesh),
                                 vertex_count,
                                 mesh.vertex_stride,
                                 1.05f);

        std::vector<uint32_t> remap(vertex_count);
        const std::size_t used =
            meshopt_optimizeVertexFetchRemap(remap.data(), indices.data(), indices.size(), vertex_count);
        std::vector<std::byte> reordered(used * mesh.vertex_stride);
        meshopt_remapVertexBuffer(
            reordered.data(), mesh.vertex_bytes.data(), vertex_count, mesh.vertex_stride, remap.data());
        meshopt_remapIndexBuffer(indices.data(), indices.data(), indices.size(), remap.data());
        mesh.vertex_bytes = std::move(reordered);
        // The morph targets offset the vertices by index, so they move with
        // them.
        for (morph_target& target : mesh.morph_targets)
        {
            remap_channel(target.positions, remap, used);
            remap_channel(target.normals, remap, used);
            remap_channel(target.tangents, remap, used);
        }
        remap_channel(mesh.lightmap_uvs, remap, used);
        return true;
    }

    uint32_t generate_lods(mesh_data& mesh, const lod_options& options)
    {
        // Simplification collapses vertices by their rest positions alone, so
        // a coarser level could not follow a morph target that moves the
        // vertices it merged; geometry with targets keeps its one level.
        if (!optimizable(mesh) || !mesh.lods.empty() || options.max_levels < 2 || !mesh.morph_targets.empty())
        {
            return mesh.lods.empty() ? 1u : static_cast<uint32_t>(mesh.lods.size());
        }
        const std::size_t vertex_count = vertex_count_of(mesh);
        const float* positions = positions_of(mesh);
        // meshoptimizer reports a relative error; this scale turns it into
        // object-space units.
        const float scale = meshopt_simplifyScale(positions, vertex_count, mesh.vertex_stride);

        std::vector<mesh_lod> lods{mesh_lod{0, static_cast<uint32_t>(mesh.indices.size()), 0.0f}};
        std::vector<uint32_t> previous = mesh.indices;
        std::vector<uint32_t> appended;
        while (lods.size() < options.max_levels)
        {
            const auto target =
                static_cast<std::size_t>(static_cast<float>(previous.size()) * options.reduction) / 3 * 3;
            if (target < 3)
            {
                break;
            }
            std::vector<uint32_t> level(previous.size());
            float relative_error = 0.0f;
            // Each level simplifies the one before, which keeps the chain
            // nested and cheap; the error meshoptimizer reports is then
            // relative to that level, so it is added to the error so far.
            const std::size_t count = meshopt_simplify(level.data(),
                                                       previous.data(),
                                                       previous.size(),
                                                       positions,
                                                       vertex_count,
                                                       mesh.vertex_stride,
                                                       target,
                                                       options.max_error,
                                                       0,
                                                       &relative_error);
            if (count == 0 || static_cast<float>(count) > static_cast<float>(previous.size()) * options.min_progress)
            {
                break;
            }
            const float error = lods.back().error + relative_error * scale;
            if (error > options.max_error * scale)
            {
                break;
            }
            level.resize(count);
            meshopt_optimizeVertexCache(level.data(), level.data(), level.size(), vertex_count);
            lods.push_back(mesh_lod{
                static_cast<uint32_t>(mesh.indices.size() + appended.size()), static_cast<uint32_t>(count), error});
            appended.insert(appended.end(), level.begin(), level.end());
            previous = std::move(level);
        }
        if (lods.size() < 2)
        {
            return 1;
        }
        mesh.indices.insert(mesh.indices.end(), appended.begin(), appended.end());
        mesh.lods = std::move(lods);
        return static_cast<uint32_t>(mesh.lods.size());
    }
} // namespace assets
