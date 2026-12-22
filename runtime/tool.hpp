// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file tool.hpp
 * @brief The engine's extension points for tools: @ref runtime::tool, a
 *        layer an executable installs on the engine (an editor such as
 *        AlphaEditor, github.com/TommyRadan/AlphaEditor, or any other
 *        tool), and @ref runtime::tool_context, what the engine offers it.
 *        A tool builds against the engine's tools contract
 *        (@c AlphaEngine::tools, cmake/AlphaEngineGame.cmake).
 *
 * The engine knows no tool. An executable creates its tools and hands them
 * to the engine before @ref engine::init (@ref engine::add_tool; the
 * application does this for the tools registered with it,
 * @c app::application::add_tool); the engine then drives each one through
 * this interface:
 *
 * - **Lifetime.** @ref tool::init once the window, the GPU device and the
 *   renderer are up, in the order the tools were added; @ref tool::shutdown
 *   while they are still up, in the reverse order.
 * - **Input capture.** Every OS event reaches the tools, in order, through
 *   @ref tool::handle_event before the engine translates it; an input class
 *   any tool is capturing is withheld from the game for that event.
 * - **Per-frame hooks.** @ref tool::begin_frame before the render
 *   extraction (after the frame's schedule has updated the scenes), so what
 *   a tool changes reaches this frame; @ref tool::end_frame right after it,
 *   once the render proxies are written, before the renderer records. A
 *   tool that needs to run elsewhere in the frame adds a system of its own
 *   to any stage of the schedule (@c engine::systems, runtime/scheduler.hpp).
 * - **Overlay.** A tool draws over the frame through the GPU device's
 *   @c gpu::overlay_renderer, which @ref tool_context::create_overlay_renderer
 *   makes and @ref tool_context::attach_overlay hands to the renderer's debug
 *   pass to record.
 * - **Play, pause and edit mode.** @ref tool_context::set_play_mode. A
 *   tool that plays copies of the scenes it edits makes the edited scenes,
 *   and scenes of its own, tool scenes (@c scene_manager::set_tool_scene),
 *   so the game's scene loads, lookups and save games pass them by and
 *   reach the copies (runtime/save_game.hpp).
 * - **The project.** @ref tool_context::project, the project the
 *   application runs, as it resolved it (see @ref project_info), set before
 *   @ref tool::init.
 * - **The settings' sources.** @ref tool_context::settings_sources, which
 *   layer gave each registered setting its value (the compiled default, the
 *   graphics backend's preset, the project, the user's settings file, the
 *   environment or the command line), as @c core::load_settings resolved
 *   them, set before @ref tool::init.
 * - **The engine.** @ref tool_context::scenes, @ref tool_context::asset_database
 *   and @ref tool_context::renderer (whose world holds the views and their
 *   proxies), and @ref tool_context::engine for every other subsystem.
 *
 * Every call is on the main thread.
 */

#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <core/settings_sources.hpp>
#include <platform/window.hpp>
#include <rendering_engine/gpu/overlay_renderer.hpp>

namespace core
{
    struct time;
}
namespace assets
{
    struct asset_database;
}
namespace rendering_engine
{
    struct renderer;
}

namespace runtime
{
    struct engine;
    struct scene_manager;
    class tool_context;

    /**
     * @brief Whether the game runs: playing, paused, or held for editing.
     *
     * The game's clock (@c engine::time) is what the mode drives: it runs
     * while playing and stands still while paused or editing, and while it
     * stands still the fixed steps, the scenes' updates and the animation do
     * not run (see @c engine::tick). Paused and edit differ in what they
     * mean to a tool: a paused game is one that plays, stopped for a moment
     * (a tool may step it, @c core::time::step), and a game in edit mode is
     * not playing at all, its scenes being authored.
     */
    enum class play_mode
    {
        play,  ///< The game runs.
        pause, ///< The game is playing but stands still.
        edit,  ///< The game is not playing: its scenes are being edited.
    };

    /** @brief @p mode's name: "play", "pause" or "edit". */
    ALPHA_API const char* play_mode_name(play_mode mode) noexcept;

    /**
     * @brief The event a tool emits on the engine's bus (@c engine::events)
     *        to have the application reload every game module library at the
     *        next frame boundary, as the reload key does, and load the
     *        libraries the project names that were skipped and exist now
     *        (app/module_libraries.hpp; tools builds, whether or not
     *        @c modules.hot_reload watches the files).
     */
    struct reload_module_libraries
    {
    };

    /**
     * @brief The event the application emits on the engine's bus once a
     *        reload request (@ref reload_module_libraries) loaded a game
     *        module library the project names that was skipped at start-up,
     *        not built yet say, and installed the project's game modules it
     *        brought into the persistent scene. The tools' project
     *        (@ref tool_context::project) holds the modules and libraries
     *        still skipped by then.
     */
    struct game_modules_installed
    {
        /** @brief The module libraries loaded, by the names the project gives them, in order. */
        std::vector<std::string> module_libraries;

        /** @brief The game modules installed, in the project's order. */
        std::vector<std::string> modules;
    };

    /**
     * @brief The play mode of a game's clock (see @ref play_mode).
     *
     * The clock itself keeps whether it is paused, which the game or a tool
     * may also change through it; @ref mode reads edit while edit mode is
     * set, and otherwise play or pause by the clock.
     */
    class ALPHA_API play_state
    {
    public:
        /** @brief Drives @p clock, which must outlive this object; starts as the clock stands. */
        explicit play_state(core::time& clock) noexcept;

        /** @brief The current mode. */
        play_mode mode() const noexcept;

        /** @brief Runs (@c play) or stops (@c pause, @c edit) the clock and remembers edit mode. */
        void set_mode(play_mode mode);

    private:
        core::time* m_clock;
        bool m_editing{false};
    };

    /**
     * @brief What named the project an application runs, in the order it
     *        looks (see @c app::application).
     */
    enum class project_source
    {
        none,               ///< No project was handed to the engine (an engine run without an application).
        command_line,       ///< The @c --project command-line option.
        environment,        ///< The @c ALPHAENGINE_PROJECT environment variable.
        beside_executable,  ///< The @c project.json beside the executable.
        executable_default, ///< The project the executable set (@c app::application::set_default_project).
    };

    /** @brief @p source's name: "none", "command line", "environment", "beside the executable" or "executable default".
     */
    ALPHA_API const char* project_source_name(project_source source) noexcept;

    /**
     * @brief The project an application runs, as a tool sees it: what the
     *        application resolved before the engine came up, so a tool
     *        reads it without parsing the command line or the environment
     *        itself (see @ref tool_context::project).
     *
     * The engine's own view of the application's @c app::project (the
     * runtime does not depend on the application layer): the application
     * fills it with @c app::make_project_info and hands it over with
     * @c engine::set_project. Its paths are as the application resolved
     * them, absolute for a project read from a file.
     */
    struct project_info
    {
        /** @brief What named the project; @ref project_source::none when the engine was handed none. */
        project_source source{project_source::none};

        /** @brief The game's name; empty when the engine was handed no project. */
        std::string name;

        /** @brief The project file; empty for a project the executable built in code. */
        std::filesystem::path file;

        /** @brief The directory the project file is in, the root of the project's own paths; empty without a file. */
        std::filesystem::path root;

        /** @brief The content root the project names (the engine mounts @c content.root, which settings may override).
         */
        std::filesystem::path content_root;

        /** @brief The scene file loaded at start-up, a GUID or a path under the content root; empty for none. */
        std::string startup_scene;

        /** @brief The game modules the project installs, by name, in order. */
        std::vector<std::string> modules;

        /** @brief The game module libraries the project loads, as its file names them, in order. */
        std::vector<std::string> module_libraries;

        /**
         * @brief The project's content chunks besides the base one, as the
         *        JSON of its @c chunks (assets/content_chunks.hpp), which the
         *        engine mounts as they are installed; empty for none.
         */
        std::string chunks;

        /**
         * @brief The project's @c content_version (assets/release_manifest.hpp),
         *        the version of content whose manifest names none; empty for
         *        none.
         */
        std::string content_version;

        /**
         * @brief The project's game modules the executable lacks, which the
         *        application skipped, in the project's order; empty unless
         *        the executable allowed it (@c app::application::allow_missing_modules).
         */
        std::vector<std::string> skipped_modules;

        /**
         * @brief The game module libraries the project names that the
         *        application skipped, neither linked into the executable nor
         *        found (not built yet, say), in the project's order; empty
         *        unless the executable allowed missing modules. A reload
         *        request loads the ones that exist by then
         *        (@ref game_modules_installed).
         */
        std::vector<std::string> skipped_module_libraries;
    };

    /**
     * @brief A layer of tooling the engine drives: an editor such as
     *        AlphaEditor, or any other tool (see the file notes).
     *
     * Only @ref init and @ref shutdown must be written; every other hook
     * does nothing by default.
     */
    struct tool
    {
        virtual ~tool() = default;

        /**
         * @brief Brings the tool up against @p context, whose window, GPU
         *        device and renderer are live; @p context outlives the tool's
         *        @ref shutdown. A failure is logged and leaves the tool inert;
         *        it does not stop the engine.
         */
        virtual void init(tool_context& context) = 0;

        /**
         * @brief Sees one OS event before the engine translates it, and
         *        returns the input classes the tool is capturing: those the
         *        game does not see for this event.
         *
         * @p native_event points at the platform's own event record (an
         * @c SDL_Event), valid for the call only. Every tool sees every
         * event, whatever the tools before it capture. Window, gamepad and
         * quit events always reach the game (see @c platform::event_filter).
         */
        virtual platform::input_capture handle_event(const void* native_event)
        {
            static_cast<void>(native_event);
            return {};
        }

        /**
         * @brief Starts this frame's work, before the render extraction, so
         *        what the tool changes in the scenes reaches this frame.
         */
        virtual void begin_frame() {}

        /**
         * @brief Finishes this frame's work once the render extraction has
         *        written this frame's proxies, which the tool may read (to
         *        draw gizmos through the debug-draw functions, say); the
         *        renderer records the result with the frame.
         */
        virtual void end_frame() {}

        /**
         * @brief Takes the tool down while the window, the GPU device and
         *        the renderer are still up. Safe to call when @ref init never
         *        ran or failed.
         */
        virtual void shutdown() = 0;
    };

    /**
     * @brief The tools an engine drives, in the order they were added (see
     *        the file notes).
     *
     * Device-free: it holds the tools and dispatches to them, and the
     * engine wires it to the window, the schedule and its own lifetime.
     */
    class tool_host
    {
    public:
        tool_host() = default;
        tool_host(const tool_host&) = delete;
        tool_host& operator=(const tool_host&) = delete;
        tool_host(tool_host&&) = delete;
        tool_host& operator=(tool_host&&) = delete;

        /** @brief Destroys every tool, the last added first (see @ref clear). */
        ~tool_host()
        {
            clear();
        }

        /** @brief Appends @p value to the tools; null adds none. */
        void add(std::unique_ptr<tool> value);

        /** @brief True when no tool was added. */
        bool empty() const noexcept
        {
            return m_tools.empty();
        }

        /** @brief Brings every tool up against @p context, in order. */
        void init(tool_context& context);

        /**
         * @brief Hands @p native_event to every tool, in order, and returns
         *        the input classes any of them is capturing.
         */
        platform::input_capture handle_event(const void* native_event);

        /** @brief Every tool's @ref tool::begin_frame, in order. */
        void begin_frame();

        /** @brief Every tool's @ref tool::end_frame, in order. */
        void end_frame();

        /** @brief Every tool's @ref tool::shutdown, in reverse order. */
        void shutdown();

        /** @brief Destroys every tool, the last added first. */
        void clear() noexcept;

        /** @brief Sets the project the tools see (see @ref tool_context::project). */
        void set_project(project_info value)
        {
            m_project = std::move(value);
        }

        /** @brief The project the tools see; a default @ref project_info until one is set. */
        const project_info& project() const noexcept
        {
            return m_project;
        }

        /** @brief Sets the settings' sources the tools see (see @ref tool_context::settings_sources). */
        void set_settings_sources(core::settings_sources value)
        {
            m_settings_sources = std::move(value);
        }

        /** @brief The settings' sources the tools see; empty until set. */
        const core::settings_sources& settings_sources() const noexcept
        {
            return m_settings_sources;
        }

    private:
        std::vector<std::unique_ptr<tool>> m_tools;
        project_info m_project;
        core::settings_sources m_settings_sources;
    };

    /**
     * @brief What the engine offers a tool: its subsystems, the overlay the
     *        renderer records, the play mode and the quit guard.
     *
     * Made by the engine, which it outlives no longer than the tools it
     * drives; handed to every @ref tool::init.
     */
    class ALPHA_API tool_context
    {
    public:
        /** @brief The context of @p owner, whose clock @ref set_play_mode drives. */
        explicit tool_context(runtime::engine& owner);

        tool_context(const tool_context&) = delete;
        tool_context& operator=(const tool_context&) = delete;
        tool_context(tool_context&&) = delete;
        tool_context& operator=(tool_context&&) = delete;
        ~tool_context() = default;

        /** @brief The engine, for every subsystem the accessors below do not name. */
        runtime::engine& engine() const noexcept
        {
            return *m_engine;
        }

        /**
         * @brief The project the application runs, as it resolved it before
         *        the engine came up (@c engine::set_project): whichever of
         *        its sources named it, and the paths it resolved. A default
         *        @ref project_info, its source @ref project_source::none,
         *        for an engine handed no project.
         */
        const project_info& project() const noexcept;

        /**
         * @brief Which layer gave each setting its value, as
         *        @c core::load_settings resolved them before the engine came
         *        up (@c engine::set_settings_sources): every field of the
         *        engine's sections and of a game's or a plugin's, with its
         *        effective value, the layer it came from and what each layer
         *        that named it gave it. Read-only; empty for an engine handed
         *        no record.
         * @code
         * if (const core::settings_value_source* width = context.settings_sources().find("window", "width"))
         * {
         *     LOG_INF("window.width = %s from the %s",
         *             width->value.dump().c_str(), core::settings_layer_name(width->layer));
         * }
         * @endcode
         */
        const core::settings_sources& settings_sources() const noexcept;

        /** @brief Every loaded scene, the persistent one among them. */
        scene_manager& scenes() const noexcept;

        /** @brief The GUID and import settings of every asset under the content root. */
        assets::asset_database& asset_database() const noexcept;

        /** @brief The renderer, whose world holds the views and every proxy the extraction wrote. */
        rendering_engine::renderer& renderer() const noexcept;

        /**
         * @brief A new overlay renderer for the Dear ImGui context
         *        @p context names, made by the GPU device and not yet
         *        brought up; null when the device's backend has none (or in
         *        a build without the tools).
         *
         * A tool hands it its own context and allocator, as the ImGui it
         * links (@c AlphaEngine::imgui) reports them:
         * @code
         * rendering_engine::gpu::overlay_context imgui{};
         * imgui.imgui_context = ImGui::GetCurrentContext();
         * ImGui::GetAllocatorFunctions(&imgui.alloc_func, &imgui.free_func, &imgui.allocator_user_data);
         * auto overlay = context.create_overlay_renderer(imgui);
         * @endcode
         * With the shared engine the engine's library holds a copy of
         * ImGui of its own, and the renderer makes that context current in
         * it for each of its calls (see @c gpu::overlay_context). Without
         * a context the renderer draws whatever context the engine's
         * ImGui has current, which is the tool's only with the static
         * engine.
         */
        std::unique_ptr<rendering_engine::gpu::overlay_renderer>
        create_overlay_renderer(const rendering_engine::gpu::overlay_context& context = {}) const;

        /**
         * @brief Has the renderer's debug pass record @p overlay over every
         *        frame from now on, in place of any other; null records
         *        none. The renderer holds no ownership: the tool detaches
         *        its overlay before shutting it down.
         */
        void attach_overlay(rendering_engine::gpu::overlay_renderer* overlay) const;

        /** @brief Whether the game plays, is paused or is held for editing. */
        play_mode get_play_mode() const noexcept
        {
            return m_play.mode();
        }

        /** @brief Plays, pauses or holds the game for editing (see @ref play_mode). */
        void set_play_mode(play_mode mode)
        {
            m_play.set_mode(mode);
        }

        /**
         * @brief Lets @p guard hold a quit request (see
         *        @c engine::set_quit_guard); an empty guard lets every
         *        request through.
         */
        void set_quit_guard(std::function<bool()> guard) const;

    private:
        runtime::engine* m_engine;
        play_state m_play;
    };
} // namespace runtime
