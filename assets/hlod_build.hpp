// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hlod_build.hpp
 * @brief A streamed world cell's HLOD: the static meshes of its scene file
 *        merged in world space into one mesh and simplified, with one
 *        colour that stands in for their materials, or with textures baked
 *        from them.
 *
 * The cook builds one per cell of a world, textured (assets/cook.hpp).
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/image.hpp>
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

    /** @brief How @ref build_textured_cell_hlod lays out and bakes an HLOD's textures. */
    struct hlod_bake_options
    {
        /** @brief The side of each square texture, in texels. */
        std::uint32_t size{256};
        /** @brief The empty texels kept around each chart of the HLOD's UVs, filled from its edge after the bake. */
        std::uint32_t padding{4};
    };

    /**
     * @brief An HLOD's baked textures, all @ref hlod_bake_options::size
     *        square, laid out by the HLOD mesh's texture coordinates, which
     *        the standard material samples.
     */
    struct hlod_textures
    {
        /** @brief sRGB: the source surface's base colour, its material's factor times its albedo map; alpha 255. */
        image base_color;
        /** @brief Linear: the source surface's normal in the HLOD's tangent space, encoded as @c n * 0.5 + 0.5. */
        image normal;
        /** @brief Linear, as the standard material's ORM map: occlusion (255), roughness and metalness. */
        image orm;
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
        /**
         * @brief The textures @ref build_textured_cell_hlod baked; none from
         *        @ref build_cell_hlod, or when the HLOD could not be
         *        unwrapped. With them the mesh's UVs lay the textures out
         *        and its tangents follow them.
         */
        std::optional<hlod_textures> textures;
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
        /** @brief The material's @c roughness, 1 when it names none. */
        float roughness{1.0f};
        /** @brief The material's @c metalness, 0 when it names none. */
        float metalness{0.0f};
        /** @brief The material's @c orm_map by path (roughness in green, metalness in blue); empty for none. */
        std::string orm_map;
        /** @brief The GUID the ORM map is named by, when the scene file gives one; empty otherwise. */
        std::string orm_guid;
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

    /**
     * @brief The decoded image of the texture file a material names, by
     *        path and GUID (an sRGB albedo map's texels as stored), or null
     *        when it cannot be had. The image stays the loader's.
     */
    using hlod_texture_loader = std::function<const image*(const std::string& path, const std::string& guid)>;

    /**
     * @brief Builds the HLOD of the cell whose scene file holds @p scene_text
     *        as @ref build_cell_hlod does, then bakes its materials into
     *        textures (@ref hlod_textures).
     *
     * The simplified mesh is cut into charts and packed into the unit square
     * (assets/lightmap_uv.hpp, at @p bake's size and padding), which become
     * its texture coordinates, and its tangents are derived from them. Each
     * texel a triangle covers takes the surface of the merged source meshes
     * nearest its point: that triangle's material's base colour times its
     * albedo map (from @p load_texture, sampled bilinearly, wrapping, at
     * the source's own texture coordinates), its normal turned into the
     * HLOD's tangent frame, and its roughness and metalness times its ORM
     * map. Texels no triangle covers take the colour of the nearest covered
     * one within the padding, so filtering never reaches an unbaked texel,
     * and the HLOD's mean colour beyond it. The same inputs always bake the
     * same texels. A mesh that cannot be unwrapped keeps its HLOD without
     * textures. Its @c base_color is the mean colour, as @ref build_cell_hlod
     * gives it.
     */
    ALPHA_API std::optional<cell_hlod> build_textured_cell_hlod(std::string_view scene_text,
                                                                const hlod_mesh_loader& load_mesh,
                                                                const hlod_texture_loader& load_texture,
                                                                const hlod_options& options = {},
                                                                const hlod_bake_options& bake = {},
                                                                std::string* error = nullptr);
} // namespace assets
