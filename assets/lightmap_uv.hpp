// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file lightmap_uv.hpp
 * @brief Lightmap UV generation: a second set of UVs that gives every
 *        surface of a mesh its own place in a lightmap, through xatlas.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include <assets/gltf_importer.hpp>
#include <assets/mesh_data.hpp>

namespace assets
{
    /** @brief How @ref generate_lightmap_uvs lays a mesh's charts out. */
    struct lightmap_uv_options
    {
        /**
         * @brief The side, in texels, of the square the charts are packed
         *        into; @ref padding is measured against it. A mesh is placed
         *        in a lightmap at about this size, so a mesh baked at a very
         *        different size bleeds across its charts' edges (larger) or
         *        wastes texels (smaller).
         */
        uint32_t resolution{64};
        /** @brief The empty texels kept around every chart, so one chart's light never filters into another's. */
        uint32_t padding{2};
    };

    /**
     * @brief Cuts @p mesh into charts, flattens and packs them into the unit
     *        square, and stores the result in @ref mesh_data::lightmap_uvs:
     *        one UV per vertex, no two triangles of different charts
     *        overlapping.
     *
     * A vertex on a seam between charts takes a place in each, so the mesh
     * gains vertices: its records, its indices and its morph targets'
     * offsets are rewritten, each new vertex a copy of the one it was split
     * from, and what the mesh draws is unchanged. The same mesh and
     * @p options always give the same result. The unwrap runs on the
     * calling thread alone: xatlas starts no thread of its own.
     *
     * Indexed triangle geometry whose records lead with a @c vec3 position
     * (every named @ref vertex_format), with no levels of detail yet, only:
     * levels are built after the UVs, which every level shares. Anything
     * else is left as it is. Returns whether the mesh has lightmap UVs
     * afterwards.
     */
    bool generate_lightmap_uvs(mesh_data& mesh, const lightmap_uv_options& options = {});

    /** @brief What a model's meta asks of its lightmap UVs. */
    struct model_lightmap_settings
    {
        /** @brief Whether the model's meshes get lightmap UVs (the meta's @c lightmap). */
        bool enabled{false};
        /** @brief How generated ones are laid out (the meta's @c lightmap_resolution, 64 by default). */
        lightmap_uv_options unwrap{};
    };

    /**
     * @brief The lightmap settings of a model's import @p settings (its
     *        meta's @c settings object), or @c std::nullopt with the reason
     *        in @p error when @c lightmap is not a boolean or
     *        @c lightmap_resolution not a whole number from 1 to 16384.
     */
    std::optional<model_lightmap_settings> read_model_lightmap_settings(const nlohmann::json& settings,
                                                                        std::string& error);

    /**
     * @brief Gives every primitive of @p primitives that has no lightmap UVs
     *        generated ones (@ref generate_lightmap_uvs), as the cook and a
     *        tools build's loose import of a model whose meta asks for them
     *        both do, before anything reorders the vertices. Returns how many
     *        it generated, or @c std::nullopt with the primitive named in
     *        @p error when one cannot be unwrapped, the primitives before it
     *        then holding UVs: the cook refuses the whole model and a loose
     *        import drops every primitive's, so a model has lightmap UVs on
     *        all its primitives or none.
     */
    std::optional<std::size_t> complete_lightmap_uvs(std::vector<gltf_primitive>& primitives,
                                                     const lightmap_uv_options& options,
                                                     std::string& error);
} // namespace assets
