// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hlod_build.hpp
 * @brief A streamed world cell's HLOD: the static meshes of its scene file
 *        merged in world space into one mesh and simplified, with one
 *        colour that stands in for their materials.
 *
 * The cook builds one per cell of a world (assets/cook.hpp).
 */

#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/mesh_data.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>

namespace assets
{
    /** @brief How far an HLOD is simplified. */
    struct hlod_options
    {
        /** @brief The share of the merged triangles the HLOD aims for, clamped to (0, 1]. */
        float reduction{0.25f};
        /** @brief The largest error the simplification may make, relative to the merged mesh's extent. */
        float max_error{0.05f};
        /** @brief The most triangles the HLOD aims for, whatever @ref reduction allows. */
        std::size_t max_triangles{65536};
    };

    /** @brief A cell's HLOD: one mesh in world space, its colour and how many triangles it stands in for. */
    struct cell_hlod
    {
        /** @brief @ref vertex_position_uv_normal_tangent records in world space, with their bounds. */
        mesh_data mesh;
        /** @brief Linear RGBA: the source materials' base colours, each times its albedo map's mean, by triangles. */
        core::math::vec4 base_color{1.0f, 1.0f, 1.0f, 1.0f};
        /** @brief The triangles of the meshes merged, before simplification. */
        std::size_t source_triangles{0};
    };

    /** @brief One mesh a cell's HLOD takes: its reference, where the node draws it and its material's colour. */
    struct hlod_mesh
    {
        /** @brief The mesh component's reference: a procedural shape's key or @c "gltf:<file>#mesh<i>/prim<j>". */
        std::string reference;
        /** @brief The GUID the reference names its file by, when the scene file gives one; empty otherwise. */
        std::string guid;
        /** @brief The node's world matrix: its transform composed with its parents'. */
        core::math::mat4 world{};
        /** @brief The material's linear @c base_color; white when it names none. */
        core::math::vec4 base_color{1.0f, 1.0f, 1.0f, 1.0f};
        /** @brief The material's @c albedo_map by path; empty for none. */
        std::string albedo_map;
        /** @brief The GUID the albedo map is named by, when the scene file gives one; empty otherwise. */
        std::string albedo_guid;
    };

    /**
     * @brief The meshes of the cell whose scene file holds @p scene_text that
     *        its HLOD takes, in the file's node order.
     *
     * The @c "mesh" component of every node that is active, as are its
     * parents, and that holds still: neither it nor a parent has a rigid
     * body other than a static one, a character controller, a navigation
     * agent or an animator. A prefab entry, a mesh component naming no mesh
     * and one whose material is transparent are left out (an HLOD is drawn
     * opaque and single-sided).
     *
     * This reads the scene format the runtime writes
     * (runtime/scene_serializer.hpp) without it, as the cook links no
     * runtime: versions 1 to 3, which differ only in what this reader
     * accepts either way (a reference as a path or as a @c {guid, path}
     * object, and prefab entries). A unit test holds it to the nodes,
     * hierarchy and transforms @c runtime::save_scene writes.
     *
     * @return @c std::nullopt, with @p error set when it is not null, when
     *         @p scene_text is not a scene file of a version this reads.
     */
    ALPHA_API std::optional<std::vector<hlod_mesh>> collect_hlod_meshes(std::string_view scene_text,
                                                                        std::string* error = nullptr);

    /**
     * @brief The geometry a scene file's mesh reference names, given with
     *        the GUID it names its file by (empty when it gives none), or
     *        null when it cannot be had. The geometry stays the loader's.
     */
    using hlod_mesh_loader = std::function<const mesh_data*(const std::string& reference, const std::string& guid)>;

    /** @brief The mean linear colour of the texture file a material names, by path and GUID, or @c std::nullopt. */
    using hlod_color_loader =
        std::function<std::optional<core::math::vec4>(const std::string& path, const std::string& guid)>;

    /**
     * @brief Builds the HLOD of the cell whose scene file holds @p scene_text.
     *
     * Takes the meshes @ref collect_hlod_meshes finds, each from
     * @p load_mesh and placed by its node's world matrix, with its winding
     * turned for a mirroring matrix so the HLOD, drawn unmirrored, faces
     * the same way; a mesh that cannot be loaded and one without positions
     * are left out. A material's @c base_color, times the mean
     * @p load_color gives its @c albedo_map, weighted by the mesh's
     * triangles, makes the HLOD's one colour.
     *
     * @return @c std::nullopt when nothing is left to merge (no error) or
     *         when @p scene_text is not a scene file (with @p error set when
     *         it is not null).
     */
    ALPHA_API std::optional<cell_hlod> build_cell_hlod(std::string_view scene_text,
                                                       const hlod_mesh_loader& load_mesh,
                                                       const hlod_color_loader& load_color,
                                                       const hlod_options& options = {},
                                                       std::string* error = nullptr);
} // namespace assets
