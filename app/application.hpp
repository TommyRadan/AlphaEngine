// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file application.hpp
 * @brief The engine as a process: the project it runs, the engine that runs
 *        it, the frame loop, and the start-up and shutdown around them.
 *
 * An executable's @c main is an application that the game's modules are
 * registered with:
 * @code
 * int main(int argc, char* argv[])
 * {
 *     app::application application{argc, argv};
 *     app::register_modules(application);
 *     return application.run();
 * }
 * @endcode
 * A game that wants an executable of its own writes the same few lines,
 * defines @ref app::register_modules and links the engine libraries and its
 * game modules. An executable that also runs tools — an editor such as
 * AlphaEditor (github.com/TommyRadan/AlphaEditor), built on the engine's
 * tools contract (cmake/AlphaEngineGame.cmake) — registers each with
 * @ref application::add_tool before @ref application::run; a game's own
 * executable registers none.
 */

#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <alpha/config.hpp>

#include <app/game_settings.hpp>
#include <app/project.hpp>
#include <core/export.hpp>
#include <runtime/game_module.hpp>
#if ALPHA_WITH_AUDIO
#include <runtime/audio_middleware.hpp>
#endif

namespace runtime
{
    struct tool;
}

namespace app
{
    /**
     * @brief Makes a tool for the engine an application runs (see
     *        runtime/tool.hpp). Null makes none; a factory that cannot make
     *        its tool in this build throws, with the reason, and the
     *        application does not start.
     */
    using tool_factory = std::function<std::unique_ptr<runtime::tool>()>;

    /**
     * @brief Runs a project from start-up to shutdown.
     *
     * @ref run picks the project, the first of:
     * 1. the @c --project command-line option — a project file, or a
     *    directory holding @c project.json;
     * 2. the @c ALPHAENGINE_PROJECT environment variable, read the same way;
     * 3. @c <executable name>.project.json beside the executable (the
     *    executable's own, as a dedicated server's is), then
     *    @c project.json there;
     * 4. the project the executable set with @ref set_default_project.
     *
     * (@c app::select_project, app/project_selection.hpp.) The tools see
     * the project it picked, and what named it, from their @c tool::init on
     * (@c runtime::tool_context::project).
     *
     * It then resolves the settings — the compiled defaults, what the
     * graphics backend starts with (rendering_engine/graphics_preset.hpp),
     * the project's content root and default settings, the user's
     * @c settings.json, the environment and the command line, each
     * overriding the one before (see @c core::load_settings), the game's own
     * sections (@ref add_settings) with the engine's — and answers
     * @c --help. It loads the project's game module libraries, whose modules
     * join the ones the executable offers (app/module_libraries.hpp), and
     * unloads them once the engine is gone. It refuses a project that names
     * a game module the executable does not offer, unless the executable
     * allowed it
     * (@ref allow_missing_modules), which skips the module with a warning
     * (app/project_modules.hpp). It makes the tools
     * registered with @ref add_tool, constructs the engine with them in that
     * order, brings it up, loads the project's startup scene and installs its
     * game modules in the project's order into the persistent scene, then
     * runs the frame loop until a quit is requested and takes everything
     * down again: @ref start, @ref frame until it returns false, then
     * @ref stop, which a host that owns the frame loop calls itself. A
     * failure at any point is logged, shown in a message box once the
     * window exists if the run is attended
     * (app/message_box.hpp: not with @c --frames, @c --fail-on-error or
     * @c --unattended), and turned into a failing exit code after an
     * orderly shutdown.
     *
     * One application runs at a time, on the main thread.
     */
    class ALPHA_API application
    {
    public:
        /**
         * @brief Keeps @p argc / @p argv for @ref run and prepares the process
         *        for logging: the platform's log sinks (the @c engine.log
         *        mirror in the per-user preference directory and SDL's own
         *        diagnostics), the log itself and the crash hook.
         */
        application(int argc, char* argv[]);

        application(const application&) = delete;
        application& operator=(const application&) = delete;
        application(application&&) = delete;
        application& operator=(application&&) = delete;
        ~application();

        /**
         * @brief Has @ref run make a tool with @p factory and add it to the
         *        engine, after the tools registered before it.
         */
        void add_tool(tool_factory factory);

        /**
         * @brief A settings section of the game's own, named @p section,
         *        which @ref run resolves with the engine's settings and
         *        shows in @c --help (see app/game_settings.hpp). Add it
         *        before @ref run, from @ref app::register_modules or a
         *        plugin's registration function; a name the engine's
         *        sections or an added one have is refused, and @ref run
         *        then logs why and does not start.
         * @throws std::logic_error once @ref run has resolved the settings.
         */
        settings_section& add_settings(std::string section);

        /**
         * @brief With @p allow, @ref run skips a game module the project
         *        names that this executable lacks, with a warning naming it
         *        and the modules the executable has, and starts the project
         *        with its other modules; the tools see what it skipped
         *        (@c runtime::project_info::skipped_modules). It skips a game
         *        module library the project names that is neither linked into
         *        the executable nor found the same way (app/module_libraries.hpp).
         *        Without it, the default, @ref run refuses such a project.
         *
         * For an executable that registers tools: an editor opens a game's
         * project to edit its scenes, content and settings whether or not it
         * holds the game's code. A game's own executable leaves it off, so a
         * missing module stays a broken build.
         */
        void allow_missing_modules(bool allow = true) noexcept;

        /**
         * @brief Has @ref run start the engine headless, as a dedicated
         *        server: on the null graphics backend whatever the settings
         *        name, so with no window, GPU or audio device
         *        (@c runtime::engine::is_headless).
         *
         * A server executable, which @c alpha_add_game(... SERVER) defines,
         * calls it from its @c app::register_plugins, so the same project
         * and settings a client runs with start a server, and a settings
         * file the client wrote, which may name a backend, does not give
         * the server a window. The other settings apply as they would.
         */
        void run_as_server(bool server = true) noexcept;

        /**
         * @brief Has @ref run mount the content directory @p root of the
         *        plugin @p name under the VFS prefix of its name, whichever
         *        project it runs, when the directory exists (see
         *        @c app::plugin_content_to_mount, app/project_selection.hpp).
         *        The game's @c app::register_plugins, which alpha_add_game()
         *        writes, calls it for each plugin with content the game
         *        names; call it before @ref run.
         */
        void add_plugin_content(std::string name, std::filesystem::path root);

#if ALPHA_WITH_AUDIO
        /**
         * @brief Offers the audio middleware @p name (@c "fmod", @c "wwise"),
         *        made by @p factory, to play in place of the engine's mixer
         *        (runtime/audio_middleware.hpp). @ref run makes the one the
         *        settings name (`audio_middleware.name`, @c --audio-middleware)
         *        and hands it to the engine before it starts; a name no
         *        middleware is offered under, or a factory that throws, plays
         *        through the mixer with a warning. Called from a plugin's
         *        registration function (or @ref app::register_modules) before
         *        @ref run; a name offered already keeps its first factory, with
         *        a warning.
         */
        void add_audio_middleware(std::string name, runtime::audio_middleware_factory factory);
#endif

        /** @brief The project @ref run falls back to when nothing names one (see the class notes). */
        void set_default_project(project value);

        /**
         * @brief The game modules this executable offers; @ref run installs
         *        the ones the project names. Filled before @ref run, by
         *        @ref app::register_modules.
         */
        runtime::game_module_registry& modules() noexcept
        {
            return m_modules;
        }

        /** @copydoc modules() */
        const runtime::game_module_registry& modules() const noexcept
        {
            return m_modules;
        }

        /**
         * @brief Runs the project from start-up to shutdown (see the class
         *        notes).
         * @return The process's exit code: success after a clean run or
         *         @c --help, failure when the project cannot be read, start-up
         *         or the loop fails, or a fatal message — or, with
         *         @c --fail-on-error, any error message — was logged.
         */
        int run();

        /**
         * @brief The first part of @ref run: everything before the frame
         *        loop, from picking the project to installing its game
         *        modules (see the class notes).
         *
         * A host that drives the frames itself — a browser, whose page calls
         * back once per frame and never lets a loop block — calls
         * @ref start once, then @ref frame from each callback until it
         * returns false, then @ref stop; @ref run is the same three on a
         * loop of its own.
         * @return The process's exit code when the run ended here (after
         *         @c --help, a failure to start or @c --bake-lighting), with
         *         nothing for @ref frame or @ref stop to do; empty when the
         *         engine runs and @ref frame is next.
         */
        std::optional<int> start();

        /**
         * @brief Runs one frame of a run @ref start began, and between two
         *        frames, in a tools build, reloads the module libraries that
         *        asked for it.
         * @return False once a quit was requested or the frame failed: the
         *         run is over and @ref stop is next. False as well when no
         *         run is under way.
         */
        bool frame();

        /**
         * @brief The last part of @ref run: tells the game the engine stops
         *        and takes everything down, the module libraries last.
         * @return The process's exit code (see @ref run); success when no
         *         run is under way.
         */
        int stop();

    private:
        struct running;

        // Logs a failure of the running engine, shows it when the run is
        // attended and takes the engine down.
        static void fail_running(running& state, const char* what);
        int m_argc;
        char** m_argv;
        std::vector<tool_factory> m_tools;
        std::optional<project> m_default_project;
        std::unique_ptr<game_settings> m_settings;
        bool m_allow_missing_modules{false};
        bool m_server{false};
        std::vector<plugin_content_root> m_plugin_content;
#if ALPHA_WITH_AUDIO
        std::vector<std::pair<std::string, runtime::audio_middleware_factory>> m_audio_middleware;
#endif
        runtime::game_module_registry m_modules;
        // The state of a run between start() and stop(); null outside one.
        std::unique_ptr<running> m_running;
    };

    /**
     * @brief The game's entry point: offers the game's modules to
     *        @p application (@c application.modules().add(...), which
     *        @c GAME_MODULE(name)'s registration function does for one
     *        module).
     *
     * Declared by the engine, defined by the game (alpha_add_game() writes an
     * empty one for a game with no native code). An executable's @c main
     * calls it before @ref application::run. A game built as a module library
     * exports an entry point of its own instead, @c ALPHA_GAME_MODULE_LIBRARY
     * (alpha/module.hpp), which the application calls once it has loaded the
     * library a project names.
     */
    void register_modules(application& application);

    /**
     * @brief The plugins' entry point: calls the registration function of
     *        every plugin the game names, in order, each offering its game
     *        modules and settings sections to @p application.
     *
     * Declared by the engine, defined for each game by alpha_add_game()
     * from its @c PLUGINS (cmake/plugins.cmake; one that does nothing for a
     * game with none). An executable's @c main calls it right after
     * @ref register_modules, before @ref application::run.
     */
    void register_plugins(application& application);
} // namespace app
