// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file save_game.hpp
 * @brief Save games: the state of the loaded levels as a difference
 *        against the level files, with custom data from C++ and Lua, in
 *        slots in the user's preference directory.
 *
 * **What a save holds.** A save names the level file of every loaded scene
 * the engine loaded from one (@c scene::source_path; the persistent scene,
 * the tool scenes and the scenes built in code are not saved) and, for
 * each, what differs from the level on the nodes a @c save_component marks
 * (runtime/components/save_component.hpp):
 * - a node the level gave: its local pose and its own active flag (as its
 *   @c save_component chooses), and its **objects** — each component of a
 *   type that opts in (@c type_builder::saved) and each behaviour — each
 *   with the fields of a saved type that differ from the level as it was
 *   loaded, the objects added since written whole, and the objects gone
 *   since named, so a load adds and removes them again. A level node marked
 *   only at run time has no baseline: all of it is written, and a load
 *   marks it again;
 * - a node the level gave and marked that is gone: its save key, so a load
 *   destroys it again;
 * - a node the level did not give (spawned at run time, a clone or a
 *   prefab instance): written whole, with everything below it, as a scene
 *   document (runtime/scene_serializer.hpp) under its parent's save key,
 *   and built again on load;
 * - what each script of a marked node hands over from its @c on_save hook
 *   (runtime/scripting/lua_behavior.hpp), given back to its @c on_load.
 *
 * An object is named by its type's registered name, a script by
 * @c "lua_behavior:<script path>", and the n-th (from 1) after the first of
 * one name on a node by @c "<name>#<n>", so adding or removing one script
 * does not rename another.
 *
 * Beside the levels it holds the custom data the game's C++ adds as named
 * sections (@ref save_games::set_section), and the game's own data version
 * (@ref save_games::set_game_version), which every section's and script's
 * load is handed so the game migrates what it wrote in an older version.
 *
 * **Format.** A save is one JSON object:
 * @code
 * {
 *     "format": "alphaengine.save",
 *     "version": 2,
 *     "game_version": 2,
 *     "scenes": [
 *         {
 *             "level": {"path": "scenes/forest.scene.json", "guid": "3f2b..."},
 *             "active": true,
 *             "nodes": [
 *                 {"key": "crate", "position": [1, 0, 3], "rotation": [1, 0, 0, 0],
 *                  "objects": [{"name": "rigidbody", "type": "rigidbody",
 *                               "fields": {"linear_velocity": [0, 0, -1]}},
 *                              {"name": "lua_behavior:scripts/crate.lua", "type": "lua_behavior",
 *                               "state": {"opened": true}}],
 *                  "removed_objects": ["lua_behavior:scripts/glow.lua"]},
 *                 {"key": "door", "active": false, "marker": {"id": "", "transform": true, "active": true}}
 *             ],
 *             "removed": ["coins/coin#3"],
 *             "spawned": [{"parent": "crates", "document": {"format": "alphaengine.scene", ...},
 *                          "states": [{"node": 0, "objects": [{"name": "lua_behavior:scripts/barrel.lua",
 *                                                              "state": {...}}]}]}]
 *         }
 *     ],
 *     "world": {
 *         "reference": "worlds/main.world.json",
 *         "active": true,
 *         "persistent": {"nodes": [...], "removed": [...], "spawned": [...]},
 *         "cells": {"3_4": {"nodes": [], "removed": ["crate"], "spawned": []},
 *                   "5_1": {"nodes": [...], "removed": [], "spawned": [], "game_version": 1}}
 *     },
 *     "data": {"inventory": "sword,shield"}
 * }
 * @endcode
 * The optional @c "world" is the streamed world loaded when the save was
 * taken (runtime/world_streaming.hpp): its world file by @c "reference" (a
 * path or GUID; a world loaded from a layout in memory is written whole as
 * @c "layout" instead), whether its persistent level was the active scene
 * (@c "active"), the difference its persistent level holds, and the
 * difference of every cell that has one, loaded or not, each in the form a
 * level's entry holds without its @c level and @c active, with the game
 * data version it was written in as @c "game_version" when that is not
 * the save's (a cell's difference kept since an older save was restored,
 * the cell not visited since). The world's persistent level and cells are
 * not saved as levels.
 *
 * An object entry with @c "added" was not on the node in the level; a node
 * entry with @c "marker" is a level node marked at run time. A script's
 * @c "state" written in another game data version than the scene's
 * carries it as the entry's @c "game_version": a state a load restored
 * that its script has not started to take, which a save taken meanwhile
 * holds as it was handed over. A spawned subtree's script states name
 * their node by its place in the subtree, depth first from 0. @c version
 * is the format's, which this build writes as 2 and reads up to 2 (1 has
 * no @c "world"): an older save is migrated as it is parsed, a newer one
 * refused, and so is one whose values are not of the types the format
 * gives them, before anything is loaded.
 *
 * **Loading** reads the saved world's file, if any, then loads the levels
 * again — the first as a single load, which unloads every scene but the
 * persistent one and the tool scenes, the rest additively, each as a scene
 * of the game beside any tool scene of its name — then destroys the removed
 * nodes, applies the differences, builds the spawned subtrees, makes the
 * saved active scene the active one, loads the saved world again with the
 * differences of its persistent level and cells (applied as each loads;
 * with no level saved, the world's load stands in for the single load), or
 * unloads the loaded world when the save holds none, and hands each section
 * its data. A script's restored properties and its @c on_load run right
 * after its @c on_start, on the update after the load, so its start does
 * not reset them. A node the save names that the level no longer has, and a
 * field the type no longer has, are skipped with a warning.
 *
 * **A tool's play mode.** A tool that plays copies of the scenes it edits
 * (an editor) makes the edited scenes and its own scenes tool scenes
 * (@c scene_manager::set_tool_scene) and records each copy's baseline
 * (@ref mark_save_baseline) once the copy is built, giving it the edited
 * scene's @c source_path: a save then holds the copies, and a load
 * replaces them as it replaces a game's levels, the edited scenes staying
 * as they were.
 *
 * **Slots** are files, @c "<slot>.save.json", in a directory of their own
 * (@ref save_games::directory): the engine's, @c saves/<project name>
 * under the user's preference directory. A save is written to a temporary
 * file beside the slot, named for this process and request, on the
 * engine's I/O thread (@c core::async_io::write) and renamed over the slot
 * once written, so a crash mid-write leaves the slot as it was. A slot is
 * read on the I/O thread too and applied once read, between frames. Every
 * finished save and load emits @ref save_finished on the event bus (Lua:
 * the @c "save_written" and @c "save_loaded" events). A save whose capture
 * fails (a script's @c on_save fails, or returns what has no data form)
 * writes nothing and reports the reason.
 *
 * Main-thread-only, except that the I/O happens on the I/O thread.
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/vfs/async_io.hpp>
#include <runtime/scheduler.hpp>

namespace runtime
{
    struct engine_services;
    struct node;
    struct scene;
    struct scene_manager;

    /** @brief What a finished @ref save_finished reports on. */
    enum class save_operation : std::uint8_t
    {
        /** @brief A slot was written (@ref save_games::save). */
        save,
        /** @brief A slot was read and applied (@ref save_games::load). */
        load,
    };

    /** @brief Emitted on the event bus when a save or a load of a slot has finished. */
    struct save_finished
    {
        /** @brief The slot. */
        std::string slot;
        save_operation operation{save_operation::save};
        /** @brief Whether it succeeded. */
        bool ok{false};
        /** @brief Why it failed; empty when it succeeded. */
        std::string error;
    };

    /**
     * @brief The save key of @p target: its @c save_component's @c id when it
     *        has one that is set, otherwise its path of names from its
     *        scene's root (see runtime/components/save_component.hpp).
     */
    ALPHA_API std::string save_key_of(const node& target);

    /**
     * @brief Records what the level gave @p target, which a save is a
     *        difference against: every node with its save key
     *        (@c scene::level_nodes; a key two nodes would share is told
     *        apart, with a warning) and the baseline of every node a
     *        @c save_component marks.
     *
     * @c runtime::load_scene calls it once the level's nodes are built; a
     * game that builds a level in code may call it when the level is built.
     */
    ALPHA_API void mark_save_baseline(scene& target);

    /**
     * @brief A save game in memory: parsed (and migrated) once, then applied.
     *
     * Cheap to copy (the parsed document is shared and immutable).
     */
    struct ALPHA_API save_document
    {
        /** @brief The save format version this build writes. */
        static constexpr std::int64_t k_version = 2;

        /**
         * @brief Parses @p text; @c std::nullopt (with @p error set when
         *        non-null) when it is not JSON, not a save, or of a newer
         *        format version than this build reads.
         */
        static std::optional<save_document> parse(std::string_view text, std::string* error = nullptr);

        /** @brief The save as indented JSON text, ending in a newline. */
        std::string to_string() const;

        /** @brief The format version the text was written in, before any migration. */
        std::int64_t source_version() const noexcept;

        /** @brief The game's data version the save was written with (@ref save_games::set_game_version). */
        std::int64_t game_version() const noexcept;

        /** @brief The level file of each scene the save holds, in load order. */
        std::vector<std::string> levels() const;

        /** @brief The streamed world the save holds, as its @c "world" object's JSON text; nullopt for none. */
        std::optional<std::string> world() const;

        /** @brief The data of the custom section @p name, or @c std::nullopt when the save has none. */
        std::optional<std::string> section(std::string_view name) const;

        struct contents;

    private:
        friend struct save_io;
        explicit save_document(std::shared_ptr<const contents> data);

        std::shared_ptr<const contents> m_data;
    };

    /**
     * @brief The save games of one engine (@c engine::saves,
     *        @c engine_services::saves): capture and restore, slots, and the
     *        custom sections; see the file notes.
     */
    struct ALPHA_API save_games
    {
        /** @brief Writes a section's data: any text, JSON of the game's own say. */
        using section_writer = std::function<std::string()>;
        /** @brief Reads a section's data back, with the game version the save was written with. */
        using section_reader = std::function<void(std::string_view data, std::int64_t game_version)>;
        /** @brief Called once a request of @ref save or @ref load has finished. */
        using completion = std::function<void(const save_finished& result)>;

        save_games();
        ~save_games();

        save_games(const save_games&) = delete;
        save_games& operator=(const save_games&) = delete;
        save_games(save_games&&) = delete;
        save_games& operator=(save_games&&) = delete;

        /**
         * @brief Brings the saves up over @p services: the scene manager
         *        they capture and restore (required), the I/O thread slots
         *        are written and read on (without one, synchronously), the
         *        event bus @ref save_finished goes to and the scheduler the
         *        system that finishes requests is added to (an @c update
         *        system after the scripts' scene loads, which runs while
         *        paused too; without a scheduler, @ref poll finishes them).
         *        Slots go in @p directory.
         */
        void init(const engine_services& services, std::filesystem::path directory);

        /** @brief Finishes every request in flight (@ref flush), then stops. */
        void quit();

        /** @brief The directory the slots are in. */
        const std::filesystem::path& directory() const noexcept;

        /** @brief Puts the slots in @p directory (made absolute against the working directory) from now on. */
        void set_directory(std::filesystem::path directory);

        /** @brief The game's data version, written into every save; 1 until set. */
        std::int64_t game_version() const noexcept;

        /** @brief Sets the game's data version (see the file notes). */
        void set_game_version(std::int64_t version) noexcept;

        /**
         * @brief Adds the custom section @p name, or replaces the one of that
         *        name: @p write gives its data as a save is made, and @p read
         *        is handed the data a loaded save holds for it (not called
         *        for a save without the section).
         */
        void set_section(std::string name, section_writer write, section_reader read);

        /** @brief Removes the section @p name; false when there is none. */
        bool remove_section(std::string_view name);

        /**
         * @brief The state of the loaded levels and the sections now, as a
         *        save (see the file notes). Synchronous; nothing is written.
         *        @c std::nullopt, with @p error set when non-null, when a
         *        script's @c on_save fails or returns what has no data form.
         */
        std::optional<save_document> capture(std::string* error = nullptr) const;

        /**
         * @brief Loads @p save's levels and applies it (see the file notes);
         *        false, with @p error set when non-null, when no level
         *        loaded, or when the save holds a streamed world and the
         *        engine has no world streamer or the world's file cannot be
         *        read or parsed; those fail before anything is loaded or
         *        unloaded. Not callable while the scenes are updating: a load
         *        replaces them.
         */
        bool restore(const save_document& save, std::string* error = nullptr);

        /**
         * @brief Whether @p slot is a valid slot name: 1 to 64 ASCII letters,
         *        digits, @c '_' or @c '-', and none of the names Windows
         *        reserves for a device (@c con, @c nul, @c com1, ...).
         */
        static bool valid_slot(std::string_view slot) noexcept;

        /** @brief The file of @p slot. */
        std::filesystem::path slot_path(std::string_view slot) const;

        /** @brief Whether @p slot has a save. */
        bool exists(std::string_view slot) const;

        /** @brief The slots that have a save, by name. */
        std::vector<std::string> slots() const;

        /** @brief Deletes the save in @p slot; false when there was none or it could not be deleted. */
        bool remove(std::string_view slot);

        /**
         * @brief Captures a save now and writes it to @p slot on the I/O
         *        thread; @p done, when set, is called (on the main thread)
         *        once it is written or has failed, as @ref save_finished is
         *        emitted. False, with nothing written, for an invalid slot.
         */
        bool save(std::string_view slot, completion done = {});

        /**
         * @brief Reads @p slot on the I/O thread and, once read, restores it
         *        between frames (@ref restore); @p done as for @ref save.
         *        False for an invalid slot. A missing or corrupt slot fails
         *        the request and leaves the scenes as they are.
         */
        bool load(std::string_view slot, completion done = {});

        /** @brief Whether a save or load is in flight. */
        bool busy() const noexcept;

        /**
         * @brief Finishes the requests whose I/O is done: renames a written
         *        save over its slot, restores a read one. Run once a frame by
         *        the system @ref init adds; not callable while the scenes are
         *        updating.
         */
        void poll();

        /** @brief Waits for the I/O of every request in flight and finishes them all (@ref poll). */
        void flush();

    private:
        struct request
        {
            save_operation operation{save_operation::save};
            std::string slot;
            completion done;
            // Whether its I/O has been started (one request at a time).
            bool started{false};
            // The I/O on the I/O thread; invalid when there is none and the
            // I/O ran synchronously, with its outcome in ok and error.
            core::io_ticket ticket;
            bool ok{false};
            std::string error;
            // A save's text until it is handed to the I/O; a load's once read.
            std::string text;
            // The file a save is written to before it replaces the slot.
            std::filesystem::path temporary;
        };

        void start(request& pending);
        void finish(request& pending);
        void report(const save_finished& result, const completion& done);

        struct section
        {
            section_writer write;
            section_reader read;
        };

        const engine_services* m_services{nullptr};
        std::filesystem::path m_directory;
        std::int64_t m_game_version{1};
        std::map<std::string, section, std::less<>> m_sections;
        // Names this process's temporary files, apart from another's.
        std::string m_temporary_tag;
        std::uint64_t m_temporary_count{0};
        std::vector<request> m_requests;
        system_registration m_system;
    };
} // namespace runtime
