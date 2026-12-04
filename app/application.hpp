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

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <app/project.hpp>
#include <core/export.hpp>
#include <runtime/game_module.hpp>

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
     * 3. @c project.json beside the executable;
     * 4. the project the executable set with @ref set_default_project.
     *
     * (@c app::select_project, app/project_selection.hpp.) The tools see
     * the project it picked, and what named it, from their @c tool::init on
     * (@c runtime::tool_context::project).
     *
     * It then resolves the settings — the compiled defaults, the project's
     * content root and default settings, the user's @c settings.json, the
     * environment and the command line, each overriding the one before (see
     * @c core::load_settings) — and answers @c --help. It loads the project's
     * game module libraries, whose modules join the ones the executable
     * offers (app/module_libraries.hpp), and unloads them once the engine is
     * gone. It refuses a project that names a game module the executable
     * does not offer, unless the executable allowed it
     * (@ref allow_missing_modules), which skips the module with a warning
     * (app/project_modules.hpp). It makes the tools
     * registered with @ref add_tool, constructs the engine with them in that
     * order, brings it up, loads the project's startup scene and installs its
     * game modules in the project's order into the persistent scene, then
     * runs the frame loop until a quit is requested and takes everything
     * down again. A failure at any point is logged, shown in a message box
     * once the window exists, and turned into a failing exit code after an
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
        ~application() = default;

        /**
         * @brief Has @ref run make a tool with @p factory and add it to the
         *        engine, after the tools registered before it.
         */
        void add_tool(tool_factory factory);

        /**
         * @brief With @p allow, @ref run skips a game module the project
         *        names that this executable lacks, with a warning naming it
         *        and the modules the executable has, and starts the project
         *        with its other modules; the tools see what it skipped
         *        (@c runtime::project_info::skipped_modules). Without it, the
         *        default, @ref run refuses such a project.
         *
         * For an executable that registers tools: an editor opens a game's
         * project to edit its scenes, content and settings whether or not it
         * holds the game's code. A game's own executable leaves it off, so a
         * missing module stays a broken build.
         */
        void allow_missing_modules(bool allow = true) noexcept;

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

    private:
        int m_argc;
        char** m_argv;
        std::vector<tool_factory> m_tools;
        std::optional<project> m_default_project;
        bool m_allow_missing_modules{false};
        runtime::game_module_registry m_modules;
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
} // namespace app
