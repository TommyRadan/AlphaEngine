// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene_manager.hpp
 * @brief Loads, unloads, enables and updates the engine's scenes.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/string_id.hpp>

namespace rendering_engine
{
    struct render_world;
}

namespace runtime
{
    struct engine_services;
    struct scene;

    /** @brief How @ref scene_manager::load treats the scenes already loaded. */
    enum class load_mode
    {
        /** Unload every other loaded scene (not the persistent one, nor a tool scene); make the loaded one active. */
        single,
        /** Keep every loaded scene; the active scene does not change. */
        additive,
    };

    namespace detail
    {
        struct scene_load_state;
    } // namespace detail

    /**
     * @brief An asynchronous scene load (@ref scene_manager::load_async):
     *        how far it has read while it reads, then the scene it loaded or
     *        why it failed. Copies share one load; an empty handle is no
     *        load. Main-thread-only, as the manager is.
     */
    class ALPHA_API scene_load
    {
    public:
        scene_load() = default;

        /** @brief Whether this is a load (not an empty handle). */
        bool valid() const noexcept
        {
            return m_state != nullptr;
        }

        /** @brief Whether the load has ended, with the scene loaded or failed. */
        bool done() const noexcept;

        /** @brief Whether the load ended without a scene; @ref error says why. */
        bool failed() const noexcept;

        /** @brief Why the load failed, naming the file at fault; empty while it has not. */
        const std::string& error() const noexcept;

        /** @brief The files read so far: the scene file, then the files it references. */
        std::size_t files_read() const noexcept;

        /**
         * @brief The files the load reads: 1 until the scene file is parsed,
         *        then that and every file it references.
         */
        std::size_t files_total() const noexcept;

        /** @brief @ref files_read of @ref files_total, from 0 to 1; 1 once loaded. */
        float progress() const noexcept;

        /** @brief The scene file, as the VFS names it, once resolved; empty for a reference that names none. */
        const std::filesystem::path& path() const noexcept;

        /** @brief The name the scene loads under (@c runtime::scene_name_of_file), which @c scene_manager::find finds
         * once it is loaded. */
        core::string_id scene_name() const noexcept;

    private:
        friend struct scene_manager;
        explicit scene_load(std::shared_ptr<detail::scene_load_state> state) : m_state{std::move(state)} {}

        std::shared_ptr<detail::scene_load_state> m_state;
    };

    /**
     * @brief Owner of every scene: one persistent scene plus the scenes
     *        loaded on top of it.
     *
     * Owned by @ref runtime::engine as @c engine::scenes, with the usual
     * @ref init / @ref quit shape; the engine's scheduler runs
     * @ref fixed_update, @ref update, @ref apply_deferred and
     * @ref propagate_transforms from its stages (runtime/scheduler.hpp).
     *
     * - The **persistent scene** exists from construction to destruction and
     *   is never unloaded, so a @ref load_mode::single load leaves it alone:
     *   it is the place for what lives across levels.
     * - @ref load makes a named scene. A freshly loaded scene is empty and the
     *   caller populates it (through @c scene::create_node, or from a scene
     *   file with @c runtime::load_scene, runtime/scene_serializer.hpp);
     *   loading a name that is already loaded returns that scene.
     * - @ref unload quits and destroys a scene: its nodes are freed and their
     *   components unwind their renderer, light and camera registrations.
     *   Requested while a scene is updating (from a component hook, say), the
     *   unload waits for the next @ref apply_deferred.
     * - @ref active_scene is where new content goes by default: the scene the
     *   last single load made, the one @ref set_active_scene named, or the
     *   persistent scene when nothing else is loaded.
     * - A **tool scene** (@ref set_tool_scene) is a tool's, not the game's:
     *   the editor's own scene, say, or a scene it edits while a copy of it
     *   plays (runtime/tool.hpp). It updates and renders as any other scene,
     *   but what the game does to its scenes passes it by: a single load
     *   leaves it loaded, @ref find does not return it, so a load or an
     *   unload by name never reaches it (a load makes a scene of the game
     *   beside it), the active role does not pass to it when the active
     *   scene unloads, and save games neither capture it nor load into it
     *   (runtime/save_game.hpp).
     *
     * **The renderer's registries follow the active set** — the loaded scenes
     * that are enabled. A scene's components register as they attach;
     * @ref set_enabled(scene, false) disables its root, so through
     * @c on_active_changed every mesh leaves the scene renderer, every light
     * leaves the light registry and every camera drops out of the arbitration,
     * and enabling it brings them back. A disabled scene still runs its update
     * (to apply queued commands) but updates no component. Unloading removes
     * its components for good.
     *
     * The scenes update in load order, the persistent scene first: every
     * walk (@ref fixed_update, @ref update, @ref propagate_transforms) and
     * every drain (@ref apply_deferred) goes through them in that order, so
     * the order hooks run in across scenes is fixed too. A node belongs to
     * the scene it is linked into (moving it into another scene moves its
     * ownership, see @c runtime::scene), and a node destroyed in one scene is
     * freed only once every scene has drained.
     *
     * Main-thread-only.
     */
    struct ALPHA_API scene_manager
    {
        /**
         * @brief Constructs the persistent scene, wired to feed @p world.
         *
         * @p world is handed to every scene this manager creates (here and
         * in @ref load), so their components' @c on_attach can reach it
         * through @c scene::world(). Today there is one @ref renderer, so
         * every scene feeds the same world; a future editor preview or
         * render-to-texture scene would construct its own render_world and
         * scene_manager pair instead.
         *
         * @p services, when given, is handed to every scene this manager
         * creates the same way (@c scene::services()), so the behaviours on
         * their nodes reach their engine; it must outlive the manager. The
         * engine passes its own; a manager without one (a unit test's) makes
         * scenes without services.
         */
        explicit scene_manager(rendering_engine::render_world& world, const engine_services* services = nullptr);
        ~scene_manager();

        scene_manager(const scene_manager&) = delete;
        scene_manager& operator=(const scene_manager&) = delete;
        scene_manager(scene_manager&&) = delete;
        scene_manager& operator=(scene_manager&&) = delete;

        /** @brief Brings the persistent scene up. */
        void init();

        /**
         * @brief Unloads every loaded scene, newest first, then empties the
         *        persistent scene.
         *
         * Runs before the engine takes the renderer and asset cache down, so
         * every component still unwinds against live subsystems.
         */
        void quit();

        /** @brief Runs every loaded scene's fixed step (@c scene::fixed_update); what they queue waits. */
        void fixed_update();

        /** @brief Runs every loaded scene's frame update (@c scene::update); what they queue waits. */
        void update();

        /** @brief Settles every loaded scene's world matrices (@c scene::propagate_transforms). */
        void propagate_transforms();

        /**
         * @brief Applies every loaded scene's deferred commands, then frees
         *        the nodes they retired, then the unloads requested
         *        meanwhile.
         *
         * Every scene drains (a scene with an unload pending included),
         * round after round while a command queues on a scene that has
         * already drained, before any scene frees a node its destroy
         * commands retired: a command one scene holds may name a node that
         * another scene destroyed earlier in the drain, and it finds the
         * node detached but alive.
         */
        void apply_deferred();

        /**
         * @brief Loads (creates) the scene named @p name and returns it.
         *
         * With @ref load_mode::single every other scene except the persistent
         * one and the tool scenes is unloaded and the loaded scene becomes the
         * active scene; with @ref load_mode::additive nothing else changes. A
         * name that is already loaded returns that scene (cancelling an unload
         * still pending for it), unless only a tool scene has it, and @p name
         * matching the persistent scene's name returns the persistent scene.
         */
        scene& load(core::string_id name, load_mode mode = load_mode::single);

        /**
         * @brief How many times @ref load has been called, a name already loaded included: a stamp that moves
         *        with every scene load, which the script host collects its state after
         *        (@c scripting_settings::collect_after_load).
         */
        std::uint64_t load_count() const noexcept
        {
            return m_load_count;
        }

        /**
         * @brief Unloads the scene named @p name (@ref find). Returns false
         *        (with a warning) when no such scene is loaded or it is the
         *        persistent scene.
         */
        bool unload(core::string_id name);

        /** @brief Unloads @p scene; see @ref unload(core::string_id). */
        bool unload(scene& scene);

        /** @brief The services every scene this manager creates is handed, or @c nullptr. */
        const engine_services* services() const noexcept
        {
            return m_services;
        }

        /** @brief The loaded scene named @p name, or @c nullptr; never a tool scene (@ref set_tool_scene). */
        scene* find(core::string_id name) noexcept;

        /** @brief The name @p scene was loaded under, or the empty id if it is not loaded here. */
        core::string_id name_of(const scene& scene) const noexcept;

        /** @brief The scene that is never unloaded. */
        scene& persistent_scene() noexcept;

        /** @brief The scene new content goes to by default. Never null. */
        scene& active_scene() noexcept;

        /** @brief Makes @p scene, which must be loaded here, the active scene. */
        void set_active_scene(scene& scene);

        /**
         * @brief Adds @p scene to, or takes it out of, the active set by
         *        enabling or disabling its root (see the class notes).
         *
         * Applied at the scene's next @c scene::apply_deferred when it is
         * mid-traversal.
         */
        void set_enabled(scene& scene, bool enabled);

        /** @brief True while @p scene is in the active set (its root is enabled). */
        bool is_enabled(const scene& scene) const noexcept;

        /**
         * @brief Makes @p scene, which must be loaded here, a tool scene, or
         *        a scene of the game again (see the class notes).
         *
         * Made one, a scene stays the active scene if it is, until a tool
         * names another (@ref set_active_scene). The persistent scene is
         * always the game's: making it a tool scene is refused with a
         * warning.
         */
        void set_tool_scene(scene& scene, bool tool);

        /** @brief True while @p scene is a tool scene (@ref set_tool_scene). */
        bool is_tool_scene(const scene& scene) const noexcept;

        /** @brief Number of loaded scenes, the persistent one included. */
        std::size_t scene_count() const noexcept;

        /**
         * @brief The loaded scene at @p index (0 is the persistent scene,
         *        the rest in load order, tool scenes among them).
         *
         * For enumerating every loaded scene, e.g. the debug overlay's
         * hierarchy panel; @p index must be less than @ref scene_count.
         */
        scene& scene_at(std::size_t index) noexcept;

        /** @brief The name the scene at @p index was loaded under ("persistent" for index 0). */
        core::string_id name_at(std::size_t index) const noexcept;

        /**
         * @brief Loads the scene file @p reference names (a path, or a GUID
         *        the asset database of this manager's services knows)
         *        without blocking a frame, as @c runtime::load_scene does at
         *        once: the file is read on the I/O thread
         *        (@c engine_services::io), parsed on the job pool, then every
         *        asset file its text names (the asset database's paths and
         *        GUIDs, read as the cooked file that stands in for each) is
         *        read on the I/O thread, so the instantiation finds them
         *        fetched (the web build) or warm, and the scene is
         *        instantiated on the main thread by @ref pump_loads.
         *
         * Without an I/O thread or a job pool (a manager without services)
         * the next @ref pump_loads reads and parses on the main thread.
         * A file that cannot be read or parsed fails the load, naming it;
         * the scenes already loaded are left as they were.
         */
        scene_load load_async(std::string_view reference, load_mode mode = load_mode::single);

        /**
         * @brief Moves every load of @ref load_async along: starts the
         *        reads and parses that are due, and instantiates each load
         *        whose files are all read. The engine runs it once a frame
         *        (its @c scene_loads system, also while paused); not callable
         *        while the scenes are updating.
         */
        void pump_loads();

        /** @brief How many loads of @ref load_async have not ended. */
        std::size_t loads_pending() const noexcept
        {
            return m_loads.size();
        }

    private:
        struct entry
        {
            core::string_id name;
            std::unique_ptr<runtime::scene> scene;
            bool unload_pending{false};
            // A tool's scene, which the game's loads, lookups and saves pass by.
            bool tool{false};
        };

        entry* find_entry(const scene& scene) noexcept;
        const entry* find_entry(const scene& scene) const noexcept;

        // True while an unload now would pull a scene out from under a walk.
        bool busy() const noexcept;

        // Runs @p walk on every loaded scene not on its way out, in order,
        // holding back unloads until it returns.
        void walk_scenes(void (*walk)(runtime::scene&));

        // Unloads every entry marked unload_pending, newest first.
        void apply_pending_unloads();

        // Quits and destroys the entry at @p index (never 0, the persistent scene).
        void destroy(std::size_t index);

        // [0] is the persistent scene; the rest in load order.
        std::vector<entry> m_scenes;
        // The loads of load_async that have not ended, in the order they were asked for.
        std::vector<std::shared_ptr<detail::scene_load_state>> m_loads;
        scene* m_active{nullptr};
        bool m_updating{false};
        std::uint64_t m_load_count{0};

        // The render_world every scene this manager creates is wired to feed.
        rendering_engine::render_world* m_world;
        // The services every scene this manager creates is handed, or null.
        const engine_services* m_services;
    };
} // namespace runtime
