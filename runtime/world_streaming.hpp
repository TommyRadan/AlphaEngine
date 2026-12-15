// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file world_streaming.hpp
 * @brief Streams a world's cells in and out as additive scenes around the
 *        streaming sources: read on the I/O thread, parsed on the job pool,
 *        instantiated on the main thread within a per-frame budget.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/world_layout.hpp>
#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/string_id.hpp>

namespace assets
{
    struct asset_database;
} // namespace assets

namespace core
{
    class async_io;
    struct job_pool;
} // namespace core

namespace runtime
{
    struct scene;
    struct scene_manager;

    /** @brief Where one cell of a streamed world stands. */
    enum class cell_state : std::uint8_t
    {
        unloaded,  ///< not in memory
        reading,   ///< its scene file is being read on the I/O thread
        parsing,   ///< its scene file is being parsed on the job pool
        ready,     ///< parsed, waiting for the main thread to instantiate it
        loaded,    ///< an additive scene of the scene manager, disabled: it neither updates nor draws
        failed,    ///< its scene file could not be read or parsed (logged); not tried again until the world reloads
        activated, ///< an additive scene of the scene manager, enabled: it runs and draws
    };

    /** @brief The name of @p state as a tool or a script reads it ("unloaded", ...). */
    ALPHA_API std::string_view to_string(cell_state state) noexcept;

    /**
     * @brief One cell's state, its HLOD's, its grid and how far it lies
     *        outside the nearest source's reach on its grid and outside
     *        its activation reach (0 or less: within it).
     */
    struct cell_status
    {
        cell_state state{cell_state::unloaded};
        float gap{0.0f};
        float activation_gap{0.0f};
        /** @brief The highest priority among the sources it lies within reach of; 0 when none reaches it. */
        std::int32_t priority{0};
        /** @brief Its HLOD scene's state; @c unloaded for a cell of a world that names none (an uncooked one). */
        cell_state hlod{cell_state::unloaded};
        /** @brief The index of its grid in the world's grids (@c assets::resolved_grids). */
        std::uint32_t grid{0};
    };

    /** @brief A streaming source with no node (@ref world_streamer::add_source). */
    struct streaming_source_settings
    {
        /** @brief How far around it cells load, in metres, on a grid without a loading range. */
        float radius{64.0f};
        /** @brief How far around it loaded cells are activated, at most @ref radius; negative for all it loads. */
        float activation_radius{-1.0f};
        /** @brief Its cells' rank at a grid's cell limit (see @ref world_streamer). */
        std::int32_t priority{0};
    };

    /** @brief Names a node-less source of a @ref world_streamer; 0 names none. */
    using streaming_source_id = std::uint32_t;

    /** @brief What the streamer did on one grid. */
    struct grid_streaming_stats
    {
        std::string name;
        /** @brief The main-thread milliseconds the grid's work took in the last update. */
        double last_ms{0.0};
        /** @brief The most the grid's work took in any update since the world loaded. */
        double peak_ms{0.0};
        std::uint32_t loaded{0};    ///< its cells loaded or activated now
        std::uint32_t activated{0}; ///< its cells activated now
        std::uint32_t pending{0};   ///< its cells reading, parsing or ready now
        std::uint32_t peak_loaded{0};
    };

    /** @brief What the streamer did, for the statistics and the sample's checks. */
    struct world_streaming_stats
    {
        /** @brief The main-thread milliseconds the last @ref world_streamer::update took (its profiler zone). */
        double last_ms{0.0};
        /** @brief The most any update took since the world loaded. */
        double peak_ms{0.0};
        std::uint32_t loaded{0};     ///< cells loaded or activated now
        std::uint32_t activated{0};  ///< cells activated now
        std::uint32_t pending{0};    ///< cells and coarser levels' HLOD nodes reading, parsing or ready now
        std::uint32_t hlods{0};      ///< cells' HLODs drawn now
        std::uint32_t hlod_nodes{0}; ///< HLODs of the coarser levels drawn now
        std::uint32_t peak_loaded{0};
        std::uint32_t peak_hlods{0};     ///< the most HLODs drawn at once since the world loaded
        std::uint64_t cells_loaded{0};   ///< cells instantiated since the world loaded
        std::uint64_t cells_unloaded{0}; ///< cells unloaded since the world loaded
        /** @brief The sources the last update streamed around: the nodes', the node-less ones and the camera. */
        std::uint32_t sources{0};
        std::uint32_t parts{0};           ///< cells' parts of data layers loaded or activated now
        std::uint32_t parts_activated{0}; ///< cells' parts of data layers activated now
        /** @brief Each grid's part, in the world's order of grids. */
        std::vector<grid_streaming_stats> grids;
    };

    /**
     * @brief A streamed world a save game holds, read and checked by
     *        @ref world_streamer::prepare_restore and handed to
     *        @ref world_streamer::restore to stream. Move-only.
     */
    class ALPHA_API saved_world
    {
    public:
        /** @brief What it holds: the world's layout and the differences it restores. */
        struct request;

        /** @brief Holds @p held; the streamer makes one in @ref world_streamer::prepare_restore. */
        explicit saved_world(std::unique_ptr<request> held) noexcept;
        saved_world(saved_world&& other) noexcept;
        saved_world& operator=(saved_world&& other) noexcept;
        saved_world(const saved_world&) = delete;
        saved_world& operator=(const saved_world&) = delete;
        ~saved_world();

    private:
        friend class world_streamer;
        std::unique_ptr<request> m_request;
    };

    /**
     * @brief Emitted on the event bus once a data layer set to another state
     *        has settled (Lua's @c "data_layer_streamed"): every part of it
     *        in the cells loaded or on their way in then is in, enabled or
     *        out as the state asks (a part that fails counts as settled).
     */
    struct data_layer_streamed
    {
        /** @brief The layer's name. */
        std::string name;
        /** @brief The state it settled in. */
        assets::data_layer_state state{assets::data_layer_state::activated};
    };

    /**
     * @brief Streams a world (@c assets::world_layout) around its sources,
     *        each of its grids on its own: the @c streaming_source_component
     *        nodes of every loaded scene, the node-less sources game code
     *        adds (@ref add_source) and, where the world asks for it
     *        (@c camera_radius), the active camera.
     *
     * Owned by @ref runtime::engine as @c engine::world, run once a frame in
     * the update stage (@ref update). @ref load_world reads a world file,
     * loads its persistent level as an additive scene beside what is
     * loaded, and from then on each update:
     *
     * - unloads a cell that lost its scene to a single-mode load elsewhere
     *   (a script's, a save game's), so it streams in again while in range;
     *   when that load took the persistent level, the world ends there, as
     *   though @ref unload_world had been called;
     * - starts reading, on the I/O thread, the scene file of each unloaded
     *   cell whose box comes within a source's reach, nearest first, while
     *   fewer than its grid's @c max_loaded_cells are loaded or pending;
     *   at that limit it makes room by evicting the grid's cell kept
     *   farthest outside every reach by the margin alone, never one within
     *   reach. A source's reach on a grid is the grid's @c loading_range,
     *   or the source's radius on a grid without one;
     * - hands each read file to the job pool to parse;
     * - unloads each loaded cell every source is now more than its reach
     *   and the world's @c unload_margin away from, the farthest first, and
     *   drops a pending one (its read cancelled, its parse discarded);
     * - instantiates parsed cells, nearest first, each as an additive scene
     *   named @c "world:<cell>": activated (enabled) when a source is within
     *   its activation reach, else loaded and disabled
     *   (@c scene_manager::set_enabled), so it neither updates nor draws;
     * - enables a loaded cell once a source comes within its activation
     *   reach, and disables an activated one once every source is past that
     *   reach and the margin. A source's activation reach on a grid is the
     *   grid's @c activation_range, else the source's
     *   @c activation_radius, else its loading reach; a cell whose grid and
     *   sources give none is activated whenever it is loaded. A cell
     *   disabled draws its HLOD, swapped in as it is disabled as it is when
     *   a cell unloads;
     * - for a world the cook gave HLODs (a cell's @c hlod and the world's
     *   @c hlod_distance, assets/hlod_build.hpp), loads a cell's HLOD scene
     *   the same way, as @c "world:hlod:<cell>", while the cell is not
     *   loaded and a source is within the HLOD distance of its box, and
     *   unloads it once every source is past that distance and the margin.
     *   A cell loaded but disabled draws its HLOD whatever its distance, so
     *   a loading reach past the HLOD distance leaves no hole. While a cell
     *   is loaded but beyond every radius, or activated but beyond every
     *   activation reach, its HLOD is read and parsed ahead and left ready;
     *   the update that unloads or disables the cell instantiates it (a cell
     *   whose HLOD is still on its way waits, and one whose HLOD is not yet
     *   read waits an update for the read to start, but one evicted for
     *   another cell, or whose read has not started by then, unloads
     *   without it), and the update a cell is
     *   activated unloads its HLOD, so the distance never shows a hole and
     *   the two never draw together past that update. HLODs count toward
     *   their own limit, the world's @c max_loaded_hlods, rather than the
     *   cells': those a cell or a region needs first, then the nearest, with
     *   the one kept farthest by the margin alone evicted at it. An HLOD
     *   scene remembers no file, so a save game leaves it out; an uncooked
     *   world names none and draws none.
     *
     * **Coarser levels.** A world the cook gave @c hlod_levels and
     * @c hlod_nodes (assets/world_layout.hpp) draws each node, the HLOD of
     * 2^level x 2^level cells of a grid, as @c "world:hlod<level>:<index>",
     * instantiated disabled. Every update plans, from the coarsest nodes
     * within their level's distance and the margin down, what stands for
     * each region: a node stands for its own while the nearest source is
     * beyond the level below's distance from its box (by the margin less
     * once drawn or on its way in) and no cell under it is activated or
     * within a source's activation reach and the margin, so the level below
     * is read before the cell runs, and otherwise opens into the level
     * below, as a node that failed to load does (it is not read again until
     * the world loads again); under a level 1 node that opened, every cell
     * needs its own HLOD, read whatever its distance (an activated one once
     * it leaves its activation reach). A node
     * that stands for its region is read, then an opened one whose region
     * what lies under it cannot yet stand for (a stand-in until it can),
     * the nearest first, counted against @c max_loaded_hlods with the
     * cells' HLODs and evicting those the margin alone keeps, and what lies
     * under it stays until it is loaded; one that opened stays, drawn,
     * until what lies under it can stand for its region. A root is read
     * within its level's distance and the margin, and drawn within the
     * distance (and the margin once drawn). A node never draws over a cell
     * activated under it: should a cell activate before its node has opened
     * (a teleport, an activation reach past the level's distance), the node
     * gives way in that update and the cell's siblings draw what of theirs
     * is loaded, a sibling with nothing loaded left undrawn until its HLOD
     * is in. So, once loaded, every region within the coarsest level's
     * distance is drawn by exactly one thing (a cell, its HLOD or a node),
     * and nothing is ever drawn twice: a drawn node disables the HLODs
     * under it, so no two HLODs and no cell and an HLOD over it draw over
     * the same place.
     *
     * **Priorities.** Each cell takes the highest priority among the
     * sources within reach of it. At a grid's cell limit, the wanted cells
     * start in order of that priority, then nearest first; a wanted cell
     * takes the place of the grid's cell kept by the margin alone, the
     * farthest first, and then of a cell only sources of lower priority
     * reach, the lowest priority and then the farthest first; never of a
     * cell a source of its own priority or higher reaches. The budgeted
     * instantiations go in the same order.
     *
     * **Sources without nodes.** @ref add_source makes a source at a world
     * position, moved with @ref move_source and taken away with
     * @ref remove_source; they belong to the streamer, outlive the world
     * they streamed and are not saved. The camera source, read from the
     * render world's active camera as the last frame drew it, exists only
     * on a frame with a camera (never on a headless engine).
     *
     * Both unloads and instantiations are budgeted grid by grid: the first
     * of each runs every update, and more only while the grid's work this
     * update has taken less than its @c budget_ms (the HLODs instantiate
     * after the cells, within the first grid's budget, and unload at once,
     * being a node each); a cell waiting to unload counts toward its grid's
     * limit until it goes. While no streaming source exists at
     * all (a player destroyed and respawned, say), the cells and their HLODs
     * stay as they are rather than all unloading.
     *
     * **What a cell holds persists.** A cell unloads keeping what its nodes
     * that a @c save_component marks differ from its file, as a save game
     * writes a level's difference (runtime/scene_state.hpp:
     * @c capture_scene_state), and loads again with it applied
     * (@c apply_scene_state), so a crate destroyed or a door opened stays
     * so when the walker comes back. Loading another world, or a layout in
     * memory, forgets it; loading the same world file again (the same file
     * however its reference is spelled, by GUID or by path) keeps it: the
     * loaded world starts again with what it and its persistent level hold,
     * whatever else was asked for since, and a world asked for and not
     * loaded yet (a restore's) keeps what it was asked with, so a level
     * whose @c on_start loads the world it belongs to does not undo a
     * restore. A world that has ended, its persistent level taken by a
     * single-mode load, starts afresh. A save game holds the loaded
     * world in place of its persistent level and cells as levels: its world
     * file (or its layout, for one loaded from a layout in memory), the
     * difference its persistent level holds, whether that level is the
     * active scene, and the difference of every cell that has one, loaded
     * or not (@ref capture_state); a restore reads that world first
     * (@ref prepare_restore), so a save whose world cannot be read fails
     * before anything is unloaded, then loads it again (@ref restore),
     * applying the persistent level's difference as it loads and each
     * cell's as the cell loads around the restored sources. A kept
     * difference of a cell the world does not have is dropped, logged, as
     * the world starts. A cell a single-mode load elsewhere took loses what
     * it held.
     *
     * **Data layers.** A world's data layers (@c assets::world_data_layer)
     * each have a state, their initial one as the world starts, which
     * @ref set_layer_state changes. A cell's part of a set of layers streams
     * with the cell, as an additive scene named @c "world:<cell>:<layers>":
     * read, parsed and instantiated once the cell is loaded or activated and
     * every layer of the set is loaded or activated, within the cell's
     * grid's budget after the first; enabled while the cell is activated and
     * every layer of the set is activated, else disabled; unloaded with the
     * cell or once a layer of the set is unloaded, keeping what it holds as
     * a cell does (by @c "<cell>:<layers>"). A cell of parts alone loads an
     * empty scene of its own, so it streams as any cell. Once every part of
     * a layer set to another state has settled, @ref data_layer_streamed is
     * emitted, for a layer set while its world was asked for and not yet
     * started as well, once the world has started and the layer settled. A
     * save game holds every layer's state, and a restore and the same world
     * loaded again (before or after it started) keep it.
     *
     * That main-thread work runs in the @c "world_streaming" profiler zone,
     * and @ref stats reports its time. A cell scene's assets resolve through
     * the asset database by GUID or by path, from loose content or a cooked
     * archive alike.
     */
    class ALPHA_API world_streamer
    {
    public:
        world_streamer(scene_manager& scenes, core::async_io& io, core::job_pool& jobs);
        ~world_streamer();
        world_streamer(const world_streamer&) = delete;
        world_streamer& operator=(const world_streamer&) = delete;

        /** @brief The database GUID references resolve through; null for paths only. */
        void set_asset_database(const assets::asset_database* database) noexcept;

        /**
         * @brief Loads the world file @p reference names (a GUID or a VFS
         *        path), in place of any world loaded, at the next
         *        @ref update; false, with an error logged, when it cannot be
         *        read or parsed. The same world file as the one loaded, or
         *        asked for, keeps the differences it holds (see the class
         *        notes).
         */
        bool load_world(std::string_view reference);

        /** @brief @ref load_world of a layout in memory, its references resolved as a file's are. */
        void load_world(assets::world_layout layout);

        /** @brief Unloads the world's cells and persistent level at the next @ref update. */
        void unload_world();

        /** @brief Whether a world is loaded (or asked for). */
        bool has_world() const noexcept;

        /** @brief The loaded world's layout, or null. */
        const assets::world_layout* layout() const noexcept;

        /** @brief Each cell's state, in the layout's order; empty without a world. */
        std::span<const cell_status> cells() const noexcept;

        /** @brief The name of the scene @p cell loads as. */
        static core::string_id scene_name(const assets::world_cell& cell);

        /** @brief The name of the scene @p cell's HLOD loads as: @c "world:hlod:<cell>". */
        static core::string_id hlod_scene_name(const assets::world_cell& cell);

        /** @brief The scene name of cell @p cell's part of the data layers @p layers: @c "world:<cell>:<layers>". */
        static core::string_id part_scene_name(const assets::world_cell& cell, std::string_view layers);

        /**
         * @brief Sets the data layer @p name of the world loaded, or asked
         *        for, to @p state: its parts stream in, enable, disable or
         *        unload from the next update on, and @ref data_layer_streamed
         *        is emitted once they have settled. False, changing nothing,
         *        without a world or for a layer it has not.
         */
        bool set_layer_state(std::string_view name, assets::data_layer_state state);

        /** @brief The state of the data layer @p name of the world loaded, or asked for; none for a layer it has not.
         */
        std::optional<assets::data_layer_state> layer_state(std::string_view name) const;

        /** @brief Whether @p target is the loaded world's persistent level, a cell's scene, a part's or an HLOD's. */
        bool owns(const scene& target) const;

        /**
         * @brief The world loaded (or asked for) as a save game holds it
         *        (runtime/save_game.hpp): its world file by reference, or its
         *        layout when it was loaded from one in memory, the difference
         *        its persistent level holds, the difference of every cell
         *        and cell part that has one, loaded or not, and the state of
         *        every data layer, as compact JSON text;
         *        @c std::nullopt without a world, or, logged, when a script's
         *        @c on_save fails.
         */
        std::optional<std::string> capture_state();

        /**
         * @brief Reads the world @p saved, from @ref capture_state, of a
         *        save written in the game data version @p game_version, for
         *        @ref restore; nothing changes. @c std::nullopt, logged, when
         *        @p saved names no world file that can be read and parsed,
         *        or holds no layout that parses.
         */
        std::optional<saved_world> prepare_restore(std::string_view saved, std::int64_t game_version) const;

        /**
         * @brief Loads @p world, from @ref prepare_restore, in place of any
         *        world, at the next update, with the differences it holds:
         *        its persistent level's applied as it loads (and the level
         *        made the active scene when it was), each cell's as the cell
         *        loads, the scripts' states handed the game data version each
         *        was written in.
         */
        void restore(saved_world world);

        /** @brief Adds a source with no node at the world position @p position; returns its id. */
        streaming_source_id add_source(const core::math::dvec3& position,
                                       const streaming_source_settings& settings = {});

        /** @brief Moves the source @p id to @p position; false for an id that names none. */
        bool move_source(streaming_source_id id, const core::math::dvec3& position);

        /** @brief Gives the source @p id new settings; false for an id that names none. */
        bool set_source_settings(streaming_source_id id, const streaming_source_settings& settings);

        /** @brief Takes the source @p id away at the next update; false for an id that names none. */
        bool remove_source(streaming_source_id id);

        /** @brief Runs a frame of streaming (see the class notes). Not from inside a scene walk. */
        void update();

        const world_streaming_stats& stats() const noexcept;

    private:
        struct state;
        std::unique_ptr<state> m_state;
    };
} // namespace runtime
