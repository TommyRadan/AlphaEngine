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
     *        over @ref content_mesh_loader), as the cook takes them.
     *
     * The world's objects scene must be of the split form. False, with
     * @p error set when it is not null, when the world or its objects cannot
     * be read, @ref partition_world fails, or a file cannot be written.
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
        /** @brief Each cell's objects, by object GUID, its parts' among them, by the cell's name. */
        std::map<std::string, std::set<core::guid>> cells;
        /** @brief The objects of the persistent level, those always loaded. */
        std::set<core::guid> persistent;
    };

    /**
     * @brief Which objects of the world @p world_path under @p content_root
     *        (as the content names it) each of its cells holds, as the world
     *        file and its cells' split scenes name them: an object file of a
     *        cell's scene, or of one of its parts' scenes, is a copy of the
     *        object's file, under the object's GUID. A cell whose scene is
     *        named by GUID, or is of the whole form, holds none here.
     *        @c std::nullopt, with @p error set when it is not null, when the
     *        world cannot be read.
     */
    ALPHA_API std::optional<world_object_cells> read_world_object_cells(const std::filesystem::path& content_root,
                                                                        std::string_view world_path,
                                                                        std::string* error = nullptr);
} // namespace assets
