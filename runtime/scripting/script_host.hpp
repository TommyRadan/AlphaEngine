// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file script_host.hpp
 * @brief The scripting subsystem: the Lua state every scripted behaviour
 *        runs in.
 *
 * The host is the engine side of @ref runtime::lua_behavior. It owns one Lua
 * state with a small, safe library (base, string, table, math, utf8 and
 * coroutine; no io, os, package or debug, no way to load a file or bytecode
 * from a script, and a @c collectgarbage that can collect, step and count
 * but not stop or retune the collector) plus the engine API (listed in
 * runtime/scripting/lua_behavior.hpp), loads each script once, shares it
 * between the behaviours that run it, and in tools builds reloads a script
 * whose file changes on disk.
 *
 * Owned by @ref runtime::engine as @c engine::scripts, with the usual
 * @ref init / @ref quit shape. It is brought up before the scenes, so a
 * game module or a scene file can attach scripted behaviours, and taken
 * down after them, once every behaviour is gone. Neither Lua nor sol2
 * appears in this header: only the scripting implementation units compile
 * them. Main-thread-only.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include <core/export.hpp>
#include <runtime/scheduler.hpp>

namespace runtime
{
    struct engine_services;

    /**
     * @brief Owns the Lua state and the loaded scripts; see the file notes.
     *
     * **Hot reload.** In tools builds the host watches the directory of every
     * script it has loaded from a real file (through
     * @c core::os::directory_watcher, polled twice a second of real time by
     * a system of the scheduler's @c update stage, which keeps running while
     * the game is paused). When a script's file changes it is loaded
     * again and every behaviour running it is re-bound to the new code: the
     * @c self state is kept, a property still declared keeps its value, a
     * new one starts at its default and one no longer declared is cleared.
     * A behaviour an error had stopped runs again. A script that fails to
     * load leaves the previous version running. Each reload is logged.
     */
    struct ALPHA_API script_host
    {
        /** @brief The Lua side, defined by the scripting implementation (runtime/scripting/lua_state.hpp). */
        struct state;

        script_host();
        ~script_host();

        script_host(const script_host&) = delete;
        script_host& operator=(const script_host&) = delete;
        script_host(script_host&&) = delete;
        script_host& operator=(script_host&&) = delete;

        /**
         * @brief Creates the Lua state, opens its libraries, binds the engine
         *        API over the subsystems of @p services and, in tools builds,
         *        adds the system that polls for script changes to its
         *        scheduler.
         *
         * @p services must name the scheduler, the input and the clock; the
         * settings, when named, give the scripts' budgets
         * (@c engine_settings::scripting), and are the defaults otherwise.
         * The scene manager, the asset cache, the asset database and the
         * audio mixer, when named, back the @c scenes, @c prefab and
         * @c assets tables; @p services itself is kept and read on every
         * use, so it must outlive @ref quit, as must every subsystem named.
         *
         * **Scene loads.** A scene load a script asks for (@c scenes.load)
         * waits for a system of the scheduler's @c update stage that runs
         * after the deferred commands (@c engine_order::script_scene_loads),
         * also while the game is paused, since a load replaces scenes that
         * may be in the middle of a walk when it is asked for.
         *
         * **The debugger.** In tools builds, with
         * @c scripting_settings::debugger_port set, the host listens on that
         * port of the loopback interface for an editor speaking the Debug
         * Adapter Protocol (runtime/scripting/script_debugger.hpp): it can
         * set breakpoints, stop on script errors, step, and inspect and
         * evaluate in the frames of a stop. The client is served once a frame
         * by a system of the @c update stage (also while paused), and from
         * inside a stop until it resumes, which holds the whole engine. With
         * @c scripting_settings::debugger_wait, @ref init waits for an editor
         * to attach before it returns. An editor connects to
         * @c 127.0.0.1:<port> as a DAP server: VS Code through a launch
         * configuration's @c debugServer property (with a Lua debug type
         * installed, so it skips that type's own adapter), Neovim through
         * nvim-dap's @c server adapter.
         *
         * **Budgets.** One call into a script — a hook, or a script's
         * top-level code as it loads — may run at most
         * @c scripting_settings::instruction_budget Lua instructions, counted
         * by an instruction-count hook every thousand, and the Lua state may
         * hold at most @c scripting_settings::memory_limit_mb MiB, enforced by
         * its allocator. Either limit raises an error in the script, which
         * stops the behaviour whose call it was, as any other error does. The
         * memory limit refuses only allocations made while a script runs; the
         * engine's own work on the state outside a call always gets its
         * memory, and counts towards the limit the next call sees.
         *
         * **The collector.** A system of the @c update stage, after the
         * frame's scripts (@c engine_order::script_garbage, also while
         * paused), takes a step of the collector each frame
         * (@ref garbage_step_kib); on the first frame of a running game
         * after a scene load (@c scene_manager::load_count), whose update has
         * run the loaded scripts' @c on_start hooks, it collects the state in
         * full instead (@ref k_collections_after_load), with
         * @c scripting_settings::collect_after_load on.
         */
        void init(const engine_services& services);

        /**
         * @brief Detaches every scripted behaviour, and everything else
         *        running a script (a behaviour tree's Lua leaves), still alive
         *        from its script, then closes the Lua state. What outlives the
         *        host does nothing from then on.
         */
        void quit();

        /**
         * @brief Loads the script at @p path again and re-binds what runs it,
         *        as hot reload does when its file changes (a tool's reload,
         *        say); false when no script of that path is loaded, or it does
         *        not load (logged; the version loaded keeps running).
         */
        bool reload(std::string_view path);

        /** @brief The Lua side, or @c nullptr outside @ref init / @ref quit. */
        state* get_state() noexcept;

        /** @brief What the Lua state holds and has allocated (@ref memory). */
        struct memory_stats
        {
            /** @brief Bytes the state holds now, garbage not yet collected included. */
            std::size_t bytes{0};
            /** @brief Blocks the state has allocated since @ref init; a block resized in place is not counted. */
            std::uint64_t allocations{0};
        };

        /** @brief The Lua state's memory; zero outside @ref init / @ref quit. */
        memory_stats memory() const noexcept;

        /** @brief Runs a full garbage collection of the Lua state; nothing outside @ref init / @ref quit. */
        void collect_garbage();

        /**
         * @brief The work the collector does each frame, on top of what the Lua state's allocations pay for: a
         *        step worth the state's size divided by @ref k_garbage_step_divisor in KiB of allocation, at least
         *        @ref k_garbage_step_min_kib, run once a frame after the frame's scripts (@ref garbage_step_kib).
         *
         * Lua's incremental collector paces itself by what the scripts allocate: it waits for the state to
         * double after a cycle, then works through the state in proportion to new allocations. A state of
         * several MiB, live or left by a burst a cycle has yet to reach (the stress demo builds its field in
         * @c on_start), that gains a few hundred bytes a frame (a fly camera's vectors) therefore climbs for
         * minutes before a cycle finishes: a state holding 24 MiB went from 43 to 60 MiB over 40,000 frames.
         * The step finishes a cycle every couple of thousand frames whatever the scripts allocate, holding that
         * state within about 6% of what it holds (25 to 26 MiB), and a small one within a few hundred KiB. It
         * costs about 0.01 ms a frame on a 24 MiB state in a Debug build, and less on a smaller one.
         */
        static constexpr int k_garbage_step_divisor = 2048;

        /** @brief The smallest step of the collector each frame, in KiB (@ref k_garbage_step_divisor). */
        static constexpr int k_garbage_step_min_kib = 2;

        /** @brief The step, in KiB, the collector takes each frame for a state of @p state_kib KiB. */
        static constexpr int garbage_step_kib(int state_kib) noexcept
        {
            return state_kib / k_garbage_step_divisor > k_garbage_step_min_kib ? state_kib / k_garbage_step_divisor
                                                                               : k_garbage_step_min_kib;
        }

        /**
         * @brief The full collections the host runs on the first frame after a scene load
         *        (@c scripting_settings::collect_after_load).
         *
         * A scene load, and the @c on_start hooks of the scripts it brings, is where a game makes most of its
         * one-off garbage: the stress demo's field leaves the state at 34 MiB, of which 1.1 MiB stays live. Left
         * to the per-frame step, that garbage lingers for thousands of frames, since a cycle that ran during the
         * hooks found much of it still alive and Lua waits for the state to double before the next. Two
         * collections, since the engine's values (@c vec3, @c mat4, ...) are userdata with a finalizer, which a
         * collection only runs: their memory goes in the collection after it. The second one ends with the state
         * at what it holds live, which the next cycle's pause is measured from; a third would free only a few
         * dozen KiB of bookkeeping (Lua halves its string table at most once a collection), not worth a pass over
         * a large state.
         */
        static constexpr int k_collections_after_load = 2;

        /** @brief The port the script debugger listens on; 0 when there is none. */
        std::uint16_t debugger_port() const noexcept;

        /** @brief Whether an editor is attached to the script debugger (connected, and done configuring it). */
        bool debugger_attached() const noexcept;

    private:
        /** @brief The collector's work for one frame: a step, or the collections after a load. */
        void collect_frame(const frame_time& frame);

        std::unique_ptr<state> m_state;
        bool m_collect_after_load{true};
        /** @brief The scene manager's load count at the end of the previous frame. */
        std::uint64_t m_loads_seen{0};
        /** @brief The load count the state was last collected after. */
        std::uint64_t m_loads_collected{0};
        system_registration m_reload_poll;
        system_registration m_scene_loads;
        system_registration m_debugger_poll;
        system_registration m_garbage_step;
    };

    namespace scripting
    {
        /**
         * @brief The keys of the settings Lua's @c settings table keeps from scripts in the sections it reaches:
         *        the developer's switches an options screen does not offer.
         */
        ALPHA_API std::span<const std::string_view> script_hidden_settings();
    } // namespace scripting
} // namespace runtime
