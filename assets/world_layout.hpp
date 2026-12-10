// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file world_layout.hpp
 * @brief A streamed world: its persistent level, its grids and the cells of
 *        each, a scene file with its bounds, that stream in and out around
 *        the streaming sources (a @c .world.json asset).
 *
 * The file, version 2:
 * @code{.json}
 * {
 *     "format": "alphaengine.world",
 *     "version": 2,
 *     "persistent_level": "scenes/world.scene.json",
 *     "streaming": { "unload_margin": 8.0, "max_loaded_cells": 32, "budget_ms": 2.0,
 *                    "hlod_distance": 512.0, "max_loaded_hlods": 64,
 *                    "camera_radius": 128.0, "camera_activation_radius": 64.0, "camera_priority": 0 },
 *     "grids": [
 *         { "name": "buildings", "cell_size": 128.0, "loading_range": 384.0, "max_loaded_cells": 16, "budget_ms": 1.0
 * }, { "name": "props", "cell_size": 32.0, "loading_range": 64.0 }
 *     ],
 *     "cells": [
 *         { "name": "b_0_0", "grid": "buildings", "scene": "4f0c...",
 *           "bounds": { "min": [0, 0, 0], "max": [128, 128, 32] }, "hlod": "worlds/main.hlod/b_0_0.scene.json" }
 *     ]
 * }
 * @endcode
 * A scene is named by GUID (32 hex digits) or by path, as a project's
 * startup scene is; @c persistent_level and @c streaming are optional.
 * Each grid streams its cells on its own: within its @c loading_range of a
 * source (or, for a grid without one, within the source's own radius), no
 * more than its @c max_loaded_cells at once, within its @c budget_ms of
 * main-thread time an update; a grid that gives no limit or budget takes the
 * world's @c streaming ones. Within its @c activation_range of a source
 * (or the source's own activation radius) a loaded cell is activated: it
 * runs and draws; beyond it, it waits disabled. A cell names its grid, the first grid when it
 * names none. A cell's @c hlod, the scene that draws its simplified stand-in
 * (assets/hlod_build.hpp), is what the cook writes into the world it cooks;
 * a source world names none.
 *
 * Coarser levels of HLOD: a world whose @c streaming gives
 * @c "hlod_levels": [ 1024, 4096 ] (the far distance of each level, level
 * 1 first, each beyond the one before and level 1 beyond @c hlod_distance)
 * is cooked with @c "hlod_nodes", each a square of 2^level x 2^level cells
 * of one grid built from the level below:
 * @code{.json}
 * "hlod_nodes": [ { "level": 1, "grid": "buildings", "min": [0, 0, 0], "max": [256, 256, 32],
 *                   "hlod": "worlds/main.hlod/7a1c....scene.json", "cells": [ "b_0_0", "b_1_0", "b_0_1", "b_1_1" ] } ]
 * @endcode
 *
 * A world to edit as one names its objects' scene file, @c "objects": a
 * scene, split one file per object, whose objects @c assets::partition_world
 * (assets/world_partition.hpp) sorts into the cells of their grids and the
 * persistent level, writing the cells and the @c cells list; the cook does so
 * again as it cooks the world. A world without @c objects is written cell by
 * cell.
 *
 * A world of version 2 may hold **data layers**, named sets of objects
 * across its cells that a game switches at run time, each with its initial
 * state (@c "unloaded", @c "loaded": in but disabled, or @c "activated")
 * and whether it is for editing alone:
 * @code{.json}
 * "data_layers": [ { "name": "night", "initial_state": "unloaded" },
 *                  { "name": "blockout", "initial_state": "activated", "editor_only": true } ]
 * @endcode
 * A cell's objects of a set of layers are a part of the cell, a scene file
 * of their own that streams with it while every layer of the set is loaded
 * or activated: @c "parts": [ { "layers": "night", "scene": "..." } ]. A
 * cell of parts alone names no @c scene.
 *
 * Version 1 has no @c grids: its cells stream on one grid, named @c main,
 * with the world's @c cell_size, @c max_loaded_cells and @c budget_ms and
 * the sources' radii as its range, which is how it reads.
 * @ref to_json writes version 2.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>

namespace assets
{
    /** @brief Where a data layer's objects stand: out, in but disabled, or in and running. */
    enum class data_layer_state : std::uint8_t
    {
        unloaded,  ///< its objects are not loaded
        loaded,    ///< its objects are loaded in the cells in reach, disabled: they neither update nor draw
        activated, ///< its objects are loaded and run, as its cell does
    };

    /** @brief The name of @p state as a world file and a script write it ("unloaded", ...). */
    ALPHA_API std::string_view to_string(data_layer_state state) noexcept;

    /** @brief The state named @p name; @c std::nullopt for none. */
    ALPHA_API std::optional<data_layer_state> parse_data_layer_state(std::string_view name) noexcept;

    /**
     * @brief A data layer: a named set of a world's objects, across its
     *        cells, that a game switches at run time (a night's lamps, a
     *        quest's broken bridge, an event's decorations).
     */
    struct world_data_layer
    {
        std::string name; ///< unique within the world; no path separator, '.', ':', '+' or ','
        /** @brief Its state as the world loads, until a game sets another. */
        data_layer_state initial_state{data_layer_state::activated};
        /** @brief Whether it is for editing alone (a blockout, notes): the cook leaves its objects out. */
        bool editor_only{false};
    };

    /** @brief The objects of one cell that belong to one set of data layers: a scene file of their own. */
    struct world_cell_part
    {
        /** @brief The data layers, by name, joined by '+' in their order in the world (@ref layer_set_names). */
        std::string layers;
        std::string scene; ///< the part's scene file, by GUID or path
    };

    /** @brief The names of the data layers in @p set, a part's @c layers. */
    ALPHA_API std::vector<std::string> layer_set_names(std::string_view set);

    /** @brief One cell of a world: a scene file, the grid it streams on and the box it covers. */
    struct world_cell
    {
        std::string name;  ///< unique within the world; no path separator or ':' (it names a scene)
        std::string scene; ///< the cell's scene file, by GUID or path; empty for a cell of layered parts alone
        std::string grid;  ///< the grid it streams on, by name; empty for the world's first
        /** @brief The box it covers, in world space; doubles, so a cell far from the origin keeps its box. */
        core::math::dvec3 min{};
        core::math::dvec3 max{};
        std::string hlod; ///< the scene drawing the cell's HLOD, by path; empty for none (an uncooked world)
        /** @brief Its objects that belong to data layers, a part per set of layers, each streaming with the cell. */
        std::vector<world_cell_part> parts;
    };

    /** @brief How a world streams its cells. */
    struct world_streaming_settings
    {
        /** @brief How far past a source's radius a loaded cell stays loaded, in metres, so it does not flicker. */
        float unload_margin{8.0f};
        /** @brief The most cells of a grid loaded or loading at once, for a grid that gives none; the nearest win. */
        std::uint32_t max_loaded_cells{32};
        /**
         * @brief The main-thread milliseconds an update spends unloading and
         *        instantiating a grid's cells, after the first of each, for
         *        a grid that gives none.
         */
        float budget_ms{2.0f};
        /** @brief How far from a source a cell out of reach draws its HLOD, in metres; 0 for none. */
        float hlod_distance{0.0f};
        /**
         * @brief The most HLODs drawn or loading at once, the cells' and the
         *        coarser levels' nodes together; the nearest win.
         */
        std::uint32_t max_loaded_hlods{64};
        /**
         * @brief The coarser levels of HLOD, level 1 first: how far from a
         *        source each is drawn, in metres. Level @c k covers 2 x 2 of
         *        level @c k-1 (level 0 being the cells' own HLODs) and is
         *        drawn beyond level @c k-1's distance (@ref hlod_distance for
         *        level 1) out to its own; each farther than the one before.
         *        Empty for the cells' HLODs alone.
         */
        std::vector<float> hlod_levels;
        /**
         * @brief How far around the active camera cells load, in metres,
         *        the camera standing as a source beside the nodes; 0 for no
         *        such source.
         */
        float camera_radius{0.0f};
        /** @brief How far around the active camera loaded cells are activated; negative for all it loads. */
        float camera_activation_radius{-1.0f};
        /** @brief The camera source's priority (see @c runtime::world_streamer). */
        std::int32_t camera_priority{0};
    };

    /**
     * @brief An HLOD of a level above the cells' own: one simplified stand-in
     *        for a square of 2^level x 2^level cells of one grid, which the
     *        cook builds from the level below.
     */
    struct world_hlod_node
    {
        /** @brief Its level, 1 or more (@ref world_streaming_settings::hlod_levels). */
        std::uint32_t level{1};
        /** @brief The grid whose cells it covers; empty for the world's first. */
        std::string grid;
        core::math::dvec3 min{};
        core::math::dvec3 max{};
        /** @brief The scene drawing it, by path. */
        std::string hlod;
        /** @brief The cells it covers, by name, each of its grid. */
        std::vector<std::string> cells;
    };

    /** @brief One grid of a world: the cells on it stream by its range, limit and budget. */
    struct world_grid
    {
        std::string name; ///< unique within the world
        /** @brief The size of the square cells it was cut into, for tools; 0 when its cells follow none. */
        float cell_size{0.0f};
        /** @brief How far from a source its cells load, in metres; 0 for each source's own radius. */
        float loading_range{0.0f};
        /**
         * @brief How far from a source its loaded cells are activated, in
         *        metres, at most @ref loading_range where that is set; 0 for
         *        each source's own activation radius.
         */
        float activation_range{0.0f};
        /** @brief The most of its cells loaded or loading at once; 0 for the world's @c max_loaded_cells. */
        std::uint32_t max_loaded_cells{0};
        /** @brief Its main-thread budget an update, in milliseconds; negative for the world's @c budget_ms. */
        float budget_ms{-1.0f};
    };

    /** @brief The name of the one grid a world of version 1, or a layout made without grids, streams on. */
    inline constexpr std::string_view k_main_grid = "main";

    /** @brief A world: its persistent level, how it streams, its grids and its cells. */
    struct world_layout
    {
        std::string persistent_level; ///< a scene file by GUID or path; empty for none
        /**
         * @brief The scene file, by path, holding the world's objects as one
         *        world to edit, which @c assets::partition_world sorts into
         *        the cells and the persistent level (assets/world_partition.hpp);
         *        empty for a world written cell by cell.
         */
        std::string objects;
        /** @brief The size of the first grid's cells, as version 1 gives it; @ref grids holds each grid's own. */
        float cell_size{0.0f};
        world_streaming_settings streaming{};
        /** @brief The grids, in order; empty for one grid, @ref k_main_grid, of the world's settings. */
        std::vector<world_grid> grids;
        /** @brief The data layers, in order. */
        std::vector<world_data_layer> data_layers;
        std::vector<world_cell> cells;
        /** @brief The HLODs above the cells' own, which a cook with @c hlod_levels makes. */
        std::vector<world_hlod_node> hlod_nodes;
    };

    /**
     * @brief @p layout's grids with every default filled in: its own, each
     *        with the world's limit and budget where it gives none, or, when
     *        it has none, one grid, @ref k_main_grid, of the world's
     *        @c cell_size, limit and budget.
     */
    ALPHA_API std::vector<world_grid> resolved_grids(const world_layout& layout);

    /**
     * @brief The index, in @ref resolved_grids, of the grid @p cell streams
     *        on: the one it names, the first when it names none;
     *        @c std::nullopt for a name no grid has.
     */
    ALPHA_API std::optional<std::size_t> grid_index(const std::vector<world_grid>& grids, const world_cell& cell);

    /** @brief The extension a world file carries. */
    inline constexpr std::string_view k_world_extension = ".world.json";

    /**
     * @brief Parses a world file's text; @c std::nullopt, with @p error set
     *        when it is not null, for text that is not a world of a version
     *        this build reads (1 or 2), a cell with no name or scene, a cell
     *        or grid name used twice, a cell naming a grid there is not,
     *        a range, limit or budget out of range, or bounds whose minimum
     *        exceeds their maximum.
     */
    ALPHA_API std::optional<world_layout> parse_world_layout(std::string_view text, std::string* error = nullptr);

    /** @brief @p layout as a world file's text of version 2, indented and ending in a newline. */
    ALPHA_API std::string to_json(const world_layout& layout);

    /**
     * @brief Drops @p layout's editor-only data layers, every cell part of
     *        a set holding one, and the cells left with neither a scene nor
     *        a part: the world as a shipped build streams it.
     */
    ALPHA_API void strip_editor_only_layers(world_layout& layout);
} // namespace assets
