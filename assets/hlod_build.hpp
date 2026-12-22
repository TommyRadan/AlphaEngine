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

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/hlod_inclusion.hpp>
#include <assets/image.hpp>
#include <assets/mesh_data.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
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
        /** @brief The quads along each side of the mesh a terrain is built into before simplification. */
        std::uint32_t terrain_quads{64};
        /** @brief The shortest foliage plant, in metres, that goes into the HLOD as cards: trees, not grass. */
        float min_foliage_height{2.0f};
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
        /**
         * @brief How many of the mesh's triangles, its first ones, are of a
         *        streamed terrain's tiles: those whose border
         *        @ref build_parent_hlod keeps where it is.
         */
        std::size_t tile_triangles{0};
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

    /** @brief A terrain a cell's HLOD takes: its node's @c "terrain" component and where the node places it. */
    struct hlod_terrain
    {
        /** @brief The node's world matrix; the terrain is centred on the node, its heights along its +Z. */
        core::math::mat4 world{};
        std::string heightmap; ///< by path
        std::string heightmap_guid;
        std::string splat_map; ///< by path; empty for a terrain of its first layer alone
        std::string splat_guid;
        float size{1024.0f};
        float height_scale{128.0f};
        /**
         * @brief A tile's (assets/terrain_tiles.hpp): whether its heightmap
         *        file carries the samples beyond its edges as a ring around
         *        it (@c "apron"), the edges it shares with another tile
         *        (@c "joined_edges"), and the whole terrain's size and where
         *        the tile lies in its texture space (@c "source_size",
         *        @c "source_offset"), so its layers repeat as across the whole
         *        terrain; a source size of 0 for a terrain of its own.
         */
        bool apron{false};
        /** @brief The edges it shares, whose vertices the HLOD's simplification keeps where they are. */
        std::uint8_t joined_edges{0};
        float source_size{0.0f};
        core::math::vec2 source_offset{};
        /** @brief Each layer's albedo map, by path; empty for none. */
        std::array<std::string, 4> layer_albedo;
        std::array<std::string, 4> layer_albedo_guid;
        /** @brief Each layer's linear tint. */
        std::array<core::math::vec4, 4> layer_color{core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f},
                                                    core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f},
                                                    core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f},
                                                    core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f}};
        /** @brief The metres each layer's albedo map spans before it repeats. */
        core::math::vec4 layer_scale{8.0f, 8.0f, 8.0f, 8.0f};
        core::math::vec4 layer_roughness{0.9f, 0.9f, 0.9f, 0.9f};
    };

    /** @brief A foliage layer a cell's HLOD takes: its node's @c "foliage" component and where the node places it. */
    struct hlod_foliage
    {
        /** @brief The node's world matrix; the plants are in the node's space. */
        core::math::mat4 world{};
        std::string layer; ///< the layer's description, by path
        std::string layer_guid;
        std::string instances; ///< its plants, by path
        std::string instances_guid;
    };

    /** @brief What a cell's HLOD is built from, in the scene file's node order. */
    struct hlod_inputs
    {
        std::vector<hlod_mesh> meshes;
        std::vector<hlod_terrain> terrains;
        std::vector<hlod_foliage> foliage;
    };

    /**
     * @brief The bytes of the file a scene file names, by path and GUID (a
     *        prefab, a heightmap, a foliage layer's description or plants),
     *        or null when it cannot be had. The bytes stay the loader's.
     */
    using hlod_file_loader =
        std::function<const std::vector<std::byte>*(const std::string& path, const std::string& guid)>;

    /**
     * @brief What a cell's HLOD takes from the cell whose scene file holds
     *        @p scene_text, in the file's node order, with the prefab
     *        instances' nodes, read through @p load_file, among them.
     *
     * Of every node that is active, as are its parents, and that holds
     * still (neither it nor a parent has a rigid body other than a static
     * one, a character controller, a navigation agent or an animator):
     * - its @c "mesh" component, unless its material is transparent; a mesh
     *   component naming no mesh is left out, and its @c hlod field
     *   (@ref hlod_inclusion) can take a mesh in whatever moves it or its
     *   material, or leave it out;
     * - its @c "terrain" component with a heightmap;
     * - its @c "foliage" component with plants stored in a file (the plants
     *   a layer's rules scatter as the game runs are left out).
     *
     * A prefab entry is read from the prefab file it names as the runtime
     * instantiates it (runtime/scene_serializer.hpp): its root and the root's
     * subtree, the entry's name, active flag and transform in place of the
     * root's, its overrides applied (a node's @c active, its transform's
     * parts and its components' fields, a mesh's material and @c hlod
     * among them); a prefab entry inside a prefab, which the runtime does
     * not instantiate, is left out, as is the entry of a prefab that
     * @p load_file cannot give or that is not a scene file. Without
     * @p load_file, prefab entries are left out.
     *
     * This reads the scene format the runtime writes without it, as the cook
     * links no runtime: versions 1 to 4. A unit test holds it to the nodes,
     * hierarchy and transforms @c runtime::save_scene writes.
     *
     * @return @c std::nullopt, with @p error set when it is not null, when
     *         @p scene_text is not a scene file of a version this reads.
     */
    ALPHA_API std::optional<hlod_inputs> collect_hlod_inputs(std::string_view scene_text,
                                                             const hlod_file_loader& load_file = {},
                                                             std::string* error = nullptr);

    /**
     * @brief The meshes @ref collect_hlod_inputs finds in the cell whose
     *        scene file holds @p scene_text, without its prefab instances'.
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

    /** @brief Where @ref build_textured_cell_hlod reads what a cell's scene file names. */
    struct hlod_loaders
    {
        hlod_mesh_loader mesh;
        hlod_texture_loader texture;
        /** @brief Prefabs, heightmaps and foliage files; none leaves prefab instances, terrain and foliage out. */
        hlod_file_loader file;
    };

    /**
     * @brief Builds the HLOD of the cell whose scene file holds @p scene_text
     *        as @ref build_cell_hlod does, from what @ref collect_hlod_inputs
     *        finds in it, then bakes its materials into textures
     *        (@ref hlod_textures).
     *
     * A terrain goes in as its heightfield built into a grid of
     * @c terrain_quads quads a side (assets/terrain.hpp), placed by its
     * node, its surface baked as its splat map blends its layers: each
     * layer's albedo map, repeating every @c layer_scale metres, times its
     * tint, and its roughness. A tile of a terrain cut into tiles
     * (assets/terrain_tiles.hpp) is simplified apart from the rest of the
     * cell, towards its share of the target, keeping the vertices along the
     * edges it shares where they are, so neighbouring tiles' HLODs meet,
     * while the rest keeps the sloppy pass where the regular one stalls. A
     * foliage layer's plants of a type at least
     * @c min_foliage_height tall (its first level's mesh's height times the
     * plant's scale, or the type's @c height without a mesh) go in as two
     * crossed upright cards each, as wide as the mesh, facing both ways, in
     * the type's colour times its albedo map's mean over its opaque texels.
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
                                                                const hlod_loaders& loaders,
                                                                const hlod_options& options = {},
                                                                const hlod_bake_options& bake = {},
                                                                std::string* error = nullptr);

    /**
     * @brief Builds an HLOD a level up from @p children, the HLODs of the
     *        level below it covers (cells' own, or a level's): their meshes
     *        merged, simplified as @p options ask and baked as
     *        @ref build_textured_cell_hlod bakes, each texel taking the
     *        nearest child's surface through its baked textures (a child
     *        without them, its colour).
     *
     * The children's triangles of a streamed terrain's tiles
     * (@ref cell_hlod::tile_triangles) are joined where two children meet
     * and simplified apart from the rest, towards their share of the target,
     * keeping the vertices along the border of the ground they cover
     * together where they are. A cell's HLOD keeps those along each edge a
     * tile shares, so HLODs of any two levels side by side meet along the
     * edge between them.
     *
     * @return @c std::nullopt when the children have nothing to merge.
     */
    ALPHA_API std::optional<cell_hlod> build_parent_hlod(const std::vector<const cell_hlod*>& children,
                                                         const hlod_options& options = {},
                                                         const hlod_bake_options& bake = {});
} // namespace assets
