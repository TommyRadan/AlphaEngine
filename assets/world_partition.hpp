// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file world_partition.hpp
 * @brief One world to edit: the objects of a world's scene sorted into the
 *        cells of their grids and its persistent level.
 *
 * A world that names its objects' scene (@c world_layout::objects, a scene
 * file of the split form, assets/scene_objects.hpp) is edited as one scene:
 * each object, a top-level node with its subtree in a file of its own,
 * streams on the grid its root's @c "world_object" component names (the
 * world's first grid when it has none), or is always loaded when the
 * component says so:
 * @code{.json}
 * { "type": "world_object", "fields": { "grid": "props", "always_loaded": false } }
 * @endcode
 * @ref partition_world puts each object in the cell of its grid that holds
 * its bounds' centre, the grid cut into squares of its @c cell_size from the
 * origin, a cell named @c "<grid>_<x>_<y>" by its square's place. A cell's
 * box is its square, as tall as it is wide from its first object's lowest
 * point up, widened to hold every object in it, so a cell is in reach
 * whenever any of its objects is, and so is the ground above it.
 *
 * A streamed terrain (an object whose root has a @c "terrain" component and
 * is not always loaded) is cut first into a tile per cell of its grid
 * (@ref cut_streamed_objects, assets/terrain_tiles.hpp), each an object of its
 * own at its cell's centre, so each tile streams with its cell, with its own
 * heightfield collider where the terrain has one and its box its square and
 * the heights it spans; a streamed foliage layer's plants are split among
 * the cells the same way, each cell's in a @c .foliage file of its own; the
 * rest of such an object stays one object, unsplit.
 * Each tile's collider is a body of its own, and the physics engine smooths
 * contacts over the inner edges of one body alone, so a rolling body or a
 * character crossing a seam between tiles may feel it as a small bump.
 *
 * @ref partition_world_file writes what an editor saves: each cell a split
 * scene of copies of its objects' files, and the always-loaded objects the
 * persistent level, all in the world's cells directory
 * (@ref world_cells_directory, the partition's own: what it did not write
 * goes, but for the meta file beside a scene it wrote, so a scene keeps its
 * GUID across partitions), and the world file with its @c cells and @c persistent_level
 * naming them, so a tools build streams the world from loose content. The
 * cook partitions the world again as it cooks it (assets/cook.hpp).
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <assets/hlod_build.hpp>
#include <assets/scene_objects.hpp>
#include <assets/world_layout.hpp>
#include <core/export.hpp>
#include <core/guid.hpp>
#include <core/math/dvec3.hpp>

namespace assets
{
    /** @brief The component type an object's root names its grid, or that it is always loaded, with. */
    inline constexpr std::string_view k_world_object_component = "world_object";

    /** @brief An object's box in world space. */
    struct world_object_bounds
    {
        core::math::dvec3 min{};
        core::math::dvec3 max{};
    };

    /**
     * @brief The box of the object whose file holds @p object_text, or
     *        @c std::nullopt for the position of its root alone.
     */
    using world_object_bounds_fn = std::function<std::optional<world_object_bounds>(std::string_view object_text)>;

    /**
     * @brief Bounds from what an object draws: the box of the meshes
     *        @ref collect_hlod_meshes finds in it, each loaded through
     *        @p load_mesh and placed by its node's world matrix;
     *        @c std::nullopt for an object that draws none.
     */
    ALPHA_API world_object_bounds_fn mesh_object_bounds(hlod_mesh_loader load_mesh);

    /**
     * @brief A mesh loader over the loose content at @p content_root: a
     *        procedural shape's key generated, a glTF primitive's
     *        @c "gltf:<path>#mesh<i>/prim<j>" imported from the file at its
     *        path under the root, each model imported once and kept while
     *        the loader is.
     */
    ALPHA_API hlod_mesh_loader content_mesh_loader(std::filesystem::path content_root);

    /** @brief The objects of one set of data layers in a cell @ref partition_world made. */
    struct partitioned_part
    {
        /** @brief The set's layers, joined by '+' in their order in the world. */
        std::string layers;
        /** @brief Indices into the objects partitioned, in their order. */
        std::vector<std::size_t> objects;
    };

    /** @brief One cell @ref partition_world made: the cell, with no scene yet, and its objects. */
    struct partitioned_cell
    {
        world_cell cell;
        /** @brief Indices into the objects partitioned that belong to no data layer, in their order; may be empty. */
        std::vector<std::size_t> objects;
        /** @brief Its objects of data layers, a part per set of layers, by the set's name. */
        std::vector<partitioned_part> parts;
    };

    /** @brief What @ref partition_world made of a world's objects. */
    struct world_partition
    {
        /** @brief The always-loaded objects, indices into the objects partitioned. */
        std::vector<std::size_t> persistent;
        /** @brief The cells holding objects, by grid in the world's order, then by row and column. */
        std::vector<partitioned_cell> cells;
    };

    /**
     * @brief Sorts @p objects, the object files of @p layout's objects
     *        scene, into the cells of their grids and the persistent level.
     *
     * An object's bounds are what @p bounds gives (without it, or when it
     * gives none, its root's position); an object whose file names no
     * grid streams on the first. An object whose @c world_object names
     * @c data_layers (comma-separated) goes to its cell's part of that set
     * of layers.
     *
     * @return @c std::nullopt, with @p error set when it is not null, for an
     *         object file that is not one, a grid an object names that the
     *         world has not, a grid with no @c cell_size or whose name could
     *         not name a scene file (a @c '.', @c '/', @c '\\' or @c ':'), a
     *         data layer an object names that the world has not, or an
     *         always-loaded object of a data layer.
     */
    ALPHA_API std::optional<world_partition> partition_world(const world_layout& layout,
                                                             const std::vector<scene_object_source>& objects,
                                                             const world_object_bounds_fn& bounds = {},
                                                             std::string* error = nullptr);

    /**
     * @brief A file a partition makes beside the scenes it writes: its path,
     *        as the content names it, and its bytes.
     */
    struct world_partition_file
    {
        std::string path;
        std::vector<std::byte> bytes;
    };

    /** @brief What @ref cut_streamed_objects gives. */
    struct streamed_objects
    {
        /** @brief The objects, each streamed terrain's tiles and foliage layer's cells in its place. */
        std::vector<scene_object_source> objects;
        /** @brief The files the cut made: the tiles' maps and the cells' plants. */
        std::vector<world_partition_file> files;
        /** @brief Each tile's box, by its object's GUID: its square, from its lowest sample to its highest. */
        std::map<std::string, world_object_bounds> bounds;
    };

    /**
     * @brief @p objects with each streamed terrain and foliage layer cut into
     *        one object per cell of its grid, for @ref partition_world to sort
     *        into those cells.
     *
     * A streamed object is one whose root has a @c "world_object" that is not
     * always loaded. Each object it is cut into holds its root alone, with
     * only what the cut takes and its @c "world_object", named by a GUID made
     * from the object's and its cell's and moved to the centre of its cell:
     *
     * - A terrain (a @c "terrain" component with a heightmap) is cut into its
     *   tiles (assets/terrain_tiles.hpp), each with the terrain, its
     *   @c "heightfield" collider, a foliage layer on its node and the
     *   @c "scatter" components over it, on its root or each on a node of
     *   its own directly under it holding nothing else, which each tile
     *   carries: each scatter is evaluated here over the whole terrain, as
     *   an editor shows it, and each tile given the copies standing on it as
     *   baked placements (@c "<guid>.<n>.scatter"), so the tiles draw the
     *   whole terrain's copies, each once, no more than the scatter's
     *   @c "max_instances" in all, as the component draws; a scatter under a
     *   node of the object with a terrain of its own scatters over that one
     *   and stays with the rest of the object. A scatter with baked
     *   placements or a mask, which belong to the whole terrain, or whose
     *   fields are not an object, and one on another node under the terrain
     *   are refused. A tile's terrain is a cell's side
     *   across, with its own heightmap (with the samples beyond its edges,
     *   @c "apron") and splat map, the edges it shares with another tile
     *   (@c "joined_edges") and where it lies in the whole terrain's texture
     *   space (@c "source_size", @c "source_offset"), and its box is its
     *   square and the heights it spans.
     * - A foliage layer (a @c "foliage" component) has its plants, its
     *   @c "instances" file's or else its description's rules scattered as
     *   the component scatters them (over the terrain on its node, the whole
     *   terrain, or over the description's area on level ground), split
     *   among the cells: each copy's @c "instances" names a file of the
     *   plants standing in its cell, moved into its space, so every plant is
     *   in one cell's file once, and a layer scattered by its rules goes into
     *   its cells' HLODs as its plants file's would (assets/hlod_build.hpp:
     *   its trees as crossed cards). A layer on a terrain's node goes with the
     *   terrain's tiles; one on its own is copied into each cell where a
     *   plant stands. A layer of its own that is turned or scaled, or has no
     *   plants, and a layer whose description or plants cannot be read
     *   (warned of), stream whole.
     *
     * Whatever else a cut object holds, its root's other components and the
     * nodes under it, stays in it, unsplit, under its own GUID, without what
     * its copies took, and is partitioned as any object; an object of nothing
     * else is left out. The files are named by the copy's GUID under
     * @p directory (@c "<guid>.heightmap.r16", @c "<guid>.splatmap.png",
     * @c "<guid>.foliage"), and the tiles' boxes are for
     * @ref streamed_object_bounds. @p load_file reads the files the
     * components name by path and GUID. Every other object is kept as it is,
     * in its place.
     *
     * @return @c std::nullopt, with @p error set when it is not null, for a
     *         streamed terrain whose maps cannot be read, whose root is
     *         turned or scaled, with a scatter that cannot be cut or carried, or that
     *         does not lie on its grid (assets/terrain_tiles.hpp says how),
     *         and for a streamed object whose position is not three numbers
     *         or whose GUID is not a string.
     */
    ALPHA_API std::optional<streamed_objects> cut_streamed_objects(const world_layout& layout,
                                                                   const std::vector<scene_object_source>& objects,
                                                                   const hlod_file_loader& load_file,
                                                                   std::string_view directory,
                                                                   std::string* error = nullptr);

    /**
     * @brief The box of an object from @p bounds, by the GUID its text names
     *        (@ref streamed_objects::bounds), else from @p fallback.
     */
    ALPHA_API world_object_bounds_fn streamed_object_bounds(std::map<std::string, world_object_bounds> bounds,
                                                            world_object_bounds_fn fallback);

    /** @brief The file name of a cell's part of the data layers @p layers: @c "<cell>__<layers>.scene.json". */
    ALPHA_API std::string world_cell_part_scene_name(std::string_view cell, std::string_view layers);

    /**
     * @brief The directory, beside the world file @p world_path, a
     *        partition writes the world's cells and persistent level in:
     *        its name up to its first dot, with @c ".cells".
     */
    ALPHA_API std::string world_cells_directory(std::string_view world_path);

    /**
     * @brief The name of the persistent level's scene file in
     *        @ref world_cells_directory, which names its scene
     *        (@c "persistent_level") apart from the scene manager's own.
     */
    inline constexpr std::string_view k_partition_persistent_scene = "persistent_level.scene.json";

    /**
     * @brief Partitions the world file @p world_path under @p content_root
     *        (both as the content names them, @p world_path relative to it)
     *        and writes the result: the cells and the persistent level as
     *        split scenes in @ref world_cells_directory, rid of every other
     *        file but the meta files beside the scenes written, and
     *        the world file with its @c cells and @c persistent_level naming
     *        them (no persistent level when no object is always loaded).
     *        Without @p bounds, an object's bounds are those of what it
     *        draws, its meshes loaded from the content (@ref mesh_object_bounds
     *        over @ref content_mesh_loader), as the cook takes them. Its
     *        streamed terrains and foliage layers are cut into cells first
     *        (@ref cut_streamed_objects), their files read by path (or by GUID through the meta files) from the
     *        content and the cells' written under the cells directory's
     *        @c streamed/.
     *
     * The world's objects scene must be of the split form. False, with
     * @p error set when it is not null, when the world or its objects cannot
     * be read, @ref partition_world fails, or a file cannot be written. The
     * world file is replaced in one step, and only then are the files it no
     * longer names removed, so after a failure it is as it was and every
     * scene it names is there, though some may hold their new objects already.
     */
    ALPHA_API bool partition_world_file(const std::filesystem::path& content_root,
                                        std::string_view world_path,
                                        const world_object_bounds_fn& bounds = {},
                                        std::string* error = nullptr);

    /**
     * @brief The object files of the split scene @p scene: every file in
     *        its objects directory ending in @c ".object.json", by name;
     *        empty when it has none.
     */
    ALPHA_API std::vector<scene_object_source> read_scene_object_files(const std::filesystem::path& scene);

    /** @brief The objects a partitioned world's cells hold (@ref read_world_object_cells). */
    struct world_object_cells
    {
        /**
         * @brief Each cell's objects, by object GUID, its parts' among them,
         *        by the cell's name. An object cut into tiles is in every
         *        cell that holds one of them.
         */
        std::map<std::string, std::set<core::guid>> cells;
        /** @brief The objects of the persistent level, those always loaded. */
        std::set<core::guid> persistent;
    };

    /**
     * @brief Which objects of its objects scene each cell of the world
     *        @p world_path under @p content_root (as the content names it)
     *        holds, as its last partition wrote the cells' split scenes: an
     *        object file of a cell's scene, or of one of its parts' scenes, is
     *        a copy of the object's file, or a tile cut from a streamed
     *        terrain or foliage layer, which counts as the object it was cut
     *        from.
     *
     * An object the world's objects scene gained since that partition is in
     * no cell. A cell whose scene is named by GUID, or is of the whole form,
     * holds none here.
     * @return @c std::nullopt, with @p error set when it is not null, when
     *         the world cannot be read.
     */
    ALPHA_API std::optional<world_object_cells> read_world_object_cells(const std::filesystem::path& content_root,
                                                                        std::string_view world_path,
                                                                        std::string* error = nullptr);
} // namespace assets
