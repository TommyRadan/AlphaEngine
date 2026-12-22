// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <app/application.hpp>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <app/message_box.hpp>
#include <app/module_libraries.hpp>
#include <app/project_modules.hpp>
#include <app/project_selection.hpp>
#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/input.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/settings.hpp>
#include <core/settings_registry.hpp>
#include <core/subscription.hpp>
#include <core/version.hpp>
#include <platform/crash_handler.hpp>
#include <platform/platform.hpp>
#include <platform/window.hpp>
#include <rendering_engine/graphics_preset.hpp>
#include <runtime/content_chunks.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/game_module.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/tool.hpp>

namespace app
{
    namespace
    {
        // The executable's file name without its extension, from the first
        // argument, which names the project file of its own beside it
        // (select_project); empty without one.
        std::string executable_name(int argc, char** argv)
        {
            if (argc < 1 || argv == nullptr || argv[0] == nullptr)
            {
                return {};
            }
            return core::os::path_to_utf8(core::os::utf8_path(argv[0]).stem());
        }

        constexpr const char k_project_help[] =
            "  --project <path>         project to run: a project file, or a directory holding project.json\n";

        // Puts the project into the engine, which is up: its startup scene,
        // then the bootstraps of @p installed, its game modules the
        // executable offers, in the project's order, into the persistent
        // scene, which outlives any scene loaded later. Returns the startup
        // scene, or null for a project without one.
        runtime::scene* install_project(runtime::engine& engine,
                                        const project& value,
                                        const std::vector<std::string>& installed,
                                        const runtime::game_module_registry& modules)
        {
            runtime::scene* startup = nullptr;
            if (!value.startup_scene.empty())
            {
                startup = runtime::load_scene_reference(*engine.scenes, value.startup_scene);
                if (startup == nullptr)
                {
                    throw std::runtime_error{"the startup scene " + value.startup_scene + " could not be loaded"};
                }
            }
            runtime::scene& persistent = engine.scenes->persistent_scene();
            for (const std::string& name : installed)
            {
                modules.install(name, persistent, engine.services());
            }
            return startup;
        }

#if defined(ALPHAENGINE_TOOLS)
        // Installs the game modules the libraries a reload request loaded
        // late (module_libraries::take_loaded_late) brought, which the
        // project named and start-up skipped, into the persistent scene in
        // the project's order; tells the tools the new set through their
        // project and runtime::game_modules_installed.
        void install_late_modules(runtime::engine& engine,
                                  module_libraries& libraries,
                                  const runtime::game_module_registry& modules)
        {
            std::vector<std::string> loaded = libraries.take_loaded_late();
            if (loaded.empty())
            {
                return;
            }
            runtime::project_info project = engine.project();
            const project_modules offered = split_skipped_modules(project.skipped_modules, modules);
            runtime::scene& persistent = engine.scenes->persistent_scene();
            for (const std::string& name : offered.installed)
            {
                modules.install(name, persistent, engine.services());
            }
            project.skipped_modules = offered.skipped;
            project.skipped_module_libraries = libraries.skipped();
            engine.set_project(std::move(project));
            LOG_INF("Module libraries loaded on request: %zu library(ies), %zu game module(s) installed",
                    loaded.size(),
                    offered.installed.size());
            engine.events->emit<runtime::game_modules_installed>(
                runtime::game_modules_installed{std::move(loaded), offered.installed});
        }
#endif

        // Tears the engine down after a failure. The game lives in the scenes —
        // the game modules' nodes, components and behaviours — so quit() unwinds
        // it while the renderer is still alive: it brings the subsystems down in
        // order, the scenes first, freeing every node. The engine_stop broadcast
        // goes out before that for any listener that holds engine objects of its
        // own. Every subsystem's quit() tolerates an init() that never ran or ran
        // only partway. Errors raised here are logged and swallowed so they
        // cannot mask the failure that brought us here.
        void shut_down_after_failure(runtime::engine& engine, bool started)
        {
            if (started)
            {
                try
                {
                    engine.broadcast_engine_stop();
                }
                catch (const std::exception& e)
                {
                    LOG_ERR("engine_stop listener failed during error shutdown: %s", e.what());
                }
                catch (...)
                {
                    LOG_ERR("engine_stop listener failed during error shutdown");
                }
            }

            try
            {
                engine.quit();
            }
            catch (const std::exception& e)
            {
                LOG_ERR("Subsystem teardown failed during error shutdown: %s", e.what());
            }
            catch (...)
            {
                LOG_ERR("Subsystem teardown failed during error shutdown");
            }
        }

        // What a crash report says about the run: the engine's version, how it
        // was started, and every setting as resolved.
        std::string crash_report_details(int argc, char* argv[], const core::settings_registry& registry)
        {
            std::string details = "AlphaEngine " + core::version::get_version() + " (built " +
                                  core::version::get_build_date() + ")\ncommand line:";
            for (int i = 0; i < argc; ++i)
            {
                details += ' ';
                details += argv[i];
            }
            details += "\nsettings: ";
            details += registry.resolved_json().dump(2);
            return details;
        }

#if ALPHA_WITH_AUDIO
        // The middleware @p name names among @p offered, made; null for none,
        // or (warned) one not offered or whose factory fails.
        std::unique_ptr<runtime::audio_middleware>
        make_audio_middleware(const std::string& name,
                              const std::vector<std::pair<std::string, runtime::audio_middleware_factory>>& offered)
        {
            if (name.empty())
            {
                return nullptr;
            }
            std::string names;
            for (const auto& [candidate, factory] : offered)
            {
                if (candidate != name)
                {
                    names += names.empty() ? candidate : ", " + candidate;
                    continue;
                }
                try
                {
                    std::unique_ptr<runtime::audio_middleware> middleware = factory ? factory() : nullptr;
                    if (middleware == nullptr)
                    {
                        LOG_WRN("Audio middleware '%s' made nothing; playing through the engine's mixer", name.c_str());
                    }
                    return middleware;
                }
                catch (const std::exception& e)
                {
                    LOG_WRN("Audio middleware '%s' cannot be made (%s); playing through the engine's mixer",
                            name.c_str(),
                            e.what());
                    return nullptr;
                }
            }
            LOG_WRN("Audio middleware '%s' is not offered by this executable (it offers %s); playing through the "
                    "engine's mixer",
                    name.c_str(),
                    names.empty() ? "none" : names.c_str());
            return nullptr;
        }
#endif
    } // namespace

    application::application(int argc, char* argv[]) : m_argc{argc}, m_argv{argv}
    {
        // The engine's settings sections, whose names the game's may not take.
        {
            runtime::engine_settings engine_settings;
            core::settings_registry registry;
            runtime::register_engine_settings(registry, engine_settings);
            std::vector<std::string> names;
            for (const auto& section : registry.sections())
            {
                names.push_back(section->name);
            }
            m_settings = std::make_unique<game_settings>(std::move(names));
        }
        // The engine.log mirror, in the per-user preference directory, and
        // SDL's own diagnostics join the log before its first line. The web
        // build has the page's console, and keeps its preferences, which
        // persist in IndexedDB, small.
#if defined(__EMSCRIPTEN__)
        platform::install_log_sinks({});
#else
        platform::install_log_sinks(platform::pref_path("AlphaEngine", "AlphaEngine"));
#endif
        LOG_INIT(argc, argv);
        // From here on a crash leaves a report in the preference directory.
        platform::install_crash_handler(
            platform::crash_report_options{platform::pref_path("AlphaEngine", "AlphaEngine") / "crashes"});
    }

    void application::add_tool(tool_factory factory)
    {
        m_tools.push_back(std::move(factory));
    }

    settings_section& application::add_settings(std::string section)
    {
        return m_settings->add(std::move(section));
    }

    void application::allow_missing_modules(bool allow) noexcept
    {
        m_allow_missing_modules = allow;
    }

    void application::run_as_server(bool server) noexcept
    {
        m_server = server;
    }

    void application::add_plugin_content(std::string name, std::filesystem::path root)
    {
        m_plugin_content.push_back(plugin_content_root{std::move(name), std::move(root)});
    }

#if ALPHA_WITH_AUDIO
    void application::add_audio_middleware(std::string name, runtime::audio_middleware_factory factory)
    {
        for (const auto& [offered, unused] : m_audio_middleware)
        {
            if (offered == name)
            {
                LOG_WRN("Audio middleware '%s' is offered twice; the first one stays", name.c_str());
                return;
            }
        }
        m_audio_middleware.emplace_back(std::move(name), std::move(factory));
    }
#endif

    void application::set_default_project(project value)
    {
        m_default_project = std::move(value);
    }

    struct application::running
    {
        explicit running(runtime::game_module_registry& modules) : libraries{modules} {}

        // Unloaded after the engine below goes, whose scenes hold what their
        // modules made.
        module_libraries libraries;
        std::unique_ptr<runtime::engine> engine;
        // Decided once, before the engine comes up: a run nobody watches
        // reports a failure through the log and its exit code alone, since a
        // modal message box would block it until someone dismissed it.
        bool show_message_box{false};
        // Set when the frame loop failed and the engine was taken down.
        bool failed{false};
#if defined(ALPHAENGINE_TOOLS)
        runtime::module_settings module_options;
        std::vector<core::subscription> reload_triggers;
#endif
    };

    application::~application() = default;

    int application::run()
    {
        if (const std::optional<int> ended = start())
        {
            return *ended;
        }
        while (frame())
        {
        }
        return stop();
    }

    std::optional<int> application::start()
    {
        m_running.reset();
        const project_command_line options = split_project_option(m_argc, m_argv);
        std::string project_error;
        const std::optional<selected_project> chosen = select_project(
            options.project, m_default_project, platform::base_path(), project_error, executable_name(m_argc, m_argv));
        const project* selected = chosen.has_value() ? &chosen->value : nullptr;
        if (selected != nullptr)
        {
            LOG_INF("Project: '%s' from %s (%s)",
                    selected->name.c_str(),
                    selected->file.empty() ? "the executable" : core::os::path_to_utf8(selected->file).c_str(),
                    runtime::project_source_name(chosen->source));
        }

        // Every module declares its own settings section against one shared registry (a fixed order that
        // decides --help's layout and the log lines below; see runtime::register_engine_settings), then
        // core::load_settings resolves it: compiled defaults, the running backend's preset, the project's, the
        // settings file, the environment, then the command line. --help is answered here, before the engine and its
        // window are ever constructed.
        runtime::engine_settings engine_settings;
        core::settings_registry registry;
        runtime::register_engine_settings(registry, engine_settings);
        // The game's own sections after the engine's; none is added from
        // here on.
        m_settings->seal();
        const bool game_settings_registered = m_settings->register_with(registry);

        const std::vector<std::string> project_layers =
            selected != nullptr ? project_settings_layers(*selected) : std::vector<std::string>{};
        const core::settings_load_result startup = core::load_settings(
            registry,
            static_cast<int>(options.arguments.size()),
            options.arguments.data(),
            [] { return platform::pref_path("AlphaEngine", "AlphaEngine"); },
            project_layers,
            [&engine_settings]
            {
                return rendering_engine::graphics_preset(
                    rendering_engine::running_graphics_backend(engine_settings.graphics.backend));
            });
        if (startup.help_requested)
        {
            const std::string leading_options = std::string{k_project_help} + m_settings->help_lines();
            std::fputs(runtime::settings_help_text(registry, leading_options).c_str(), stdout);
            return EXIT_SUCCESS;
        }
        if (m_server)
        {
            if (engine_settings.graphics.backend != rendering_engine::graphics_backend::null)
            {
                LOG_INF("Server: running headless in place of the '%s' graphics backend the settings name",
                        rendering_engine::graphics_backend_name(engine_settings.graphics.backend));
            }
            engine_settings.graphics.backend = rendering_engine::graphics_backend::null;
        }
        platform::set_crash_report_details(crash_report_details(m_argc, m_argv, registry));

        if (!game_settings_registered)
        {
            for (const std::string& error : m_settings->errors())
            {
                LOG_ERR("Cannot start: %s", error.c_str());
            }
            return EXIT_FAILURE;
        }
        if (selected == nullptr)
        {
            LOG_ERR("Cannot start: %s", project_error.c_str());
            return EXIT_FAILURE;
        }
        // The project's module libraries offer their modules beside the
        // executable's own. They are unloaded when this object goes, after
        // the engine below, whose scenes hold what their modules made. In a
        // tools build they reload when rebuilt (modules.hot_reload).
        auto state = std::make_unique<running>(m_modules);
        module_libraries& libraries = state->libraries;
#if defined(ALPHAENGINE_TOOLS)
        // A tools build loads a project's libraries from copies, so a tool's
        // reload request (runtime::reload_module_libraries) reloads them, and
        // loads the ones skipped here once they exist; modules.hot_reload
        // adds reloading a library whose file was rebuilt.
        engine_settings.settings_file = startup.settings_file;
        state->module_options = engine_settings.modules;
        const runtime::module_settings& module_options = state->module_options;
        if (!selected->module_libraries.empty())
        {
            std::error_code ignored;
            libraries.enable_hot_reload(std::filesystem::temp_directory_path(ignored) / "AlphaEngine" /
                                            "module_libraries",
                                        module_options.hot_reload);
        }
#endif
        if (std::string library_error;
            !libraries.load_project(*selected, platform::base_path(), library_error, m_allow_missing_modules))
        {
            LOG_ERR("Cannot start: %s", library_error.c_str());
            return EXIT_FAILURE;
        }
        const std::optional<project_modules> resolved =
            resolve_project_modules(*selected, m_modules, m_allow_missing_modules);
        if (!resolved.has_value())
        {
            return EXIT_FAILURE;
        }
        // The tools are made before the engine, so one this build cannot
        // make stops the start-up before any window opens.
        std::vector<std::unique_ptr<runtime::tool>> tools;
        try
        {
            for (const tool_factory& factory : m_tools)
            {
                tools.push_back(factory ? factory() : nullptr);
            }
        }
        catch (const std::exception& e)
        {
            LOG_ERR("Cannot start: %s", e.what());
            return EXIT_FAILURE;
        }

        LOG_INF("Engine starting: initializing subsystems");

        // The engine lives until stop(); the game reaches it only through the
        // services it is handed (install_project).
        state->engine = std::make_unique<runtime::engine>(std::move(engine_settings));
        runtime::engine& engine = *state->engine;
        const bool show_message_box = may_show_message_box(engine.settings->diagnostics);
        state->show_message_box = show_message_box;
        // The tools see the project picked above, from their init on.
        runtime::project_info project_info = make_project_info(*chosen);
        project_info.skipped_modules = resolved->skipped;
        project_info.skipped_module_libraries = libraries.skipped();
        engine.set_project(std::move(project_info));
        // And which settings layer gave each value, as resolved above.
        engine.set_settings_sources(startup.sources);
        for (const plugin_content_root& plugin : plugin_content_to_mount(*selected, m_plugin_content))
        {
            engine.add_plugin_content(plugin.name, plugin.root);
        }
        for (std::unique_ptr<runtime::tool>& tool : tools)
        {
            engine.add_tool(std::move(tool));
        }
#if ALPHA_WITH_AUDIO
        if (std::unique_ptr<runtime::audio_middleware> middleware =
                make_audio_middleware(engine.settings->audio_middleware.name, m_audio_middleware))
        {
            engine.set_audio_middleware(std::move(middleware));
        }
#endif

        runtime::scene* startup_scene = nullptr;
        try
        {
            engine.init();
            // The crash report names the content the game runs, which the engine knows once it has mounted it.
            if (const std::string version = runtime::content_version(); !version.empty())
            {
                platform::set_crash_report_details(crash_report_details(m_argc, m_argv, registry) +
                                                   "\ncontent version: " + version);
            }
            startup_scene = install_project(engine, *selected, resolved->installed, m_modules);
        }
        catch (const std::exception& e)
        {
            LOG_ERR("Start-up failed: %s", e.what());
            if (show_message_box && engine.window != nullptr)
            {
                engine.window->show_message("Initialization Error", e.what());
            }
            // Nothing was started, so there is no engine_stop to deliver; the
            // subsystems that did come up still need taking down in order.
            shut_down_after_failure(engine, false);
            return EXIT_FAILURE;
        }

        // --bake-lighting bakes the startup scene as it loaded, before any
        // frame moves it, writes its lightmaps into its file and ends the run.
        if (!engine.settings->diagnostics.bake_lighting_directory.empty())
        {
            bool baked = false;
            if (startup_scene == nullptr)
            {
                LOG_ERR("--bake-lighting: the project has no startup scene to bake");
            }
            else
            {
                try
                {
                    baked = engine.bake_lighting(*startup_scene);
                }
                catch (const std::exception& e)
                {
                    LOG_ERR("--bake-lighting: %s", e.what());
                }
            }
            engine.quit();
            if (!baked)
            {
                LOG_ERR("Exiting with failure: the bake the run asked for failed");
                return EXIT_FAILURE;
            }
            const std::size_t fatal_count = core::logging::fatal_count();
            const std::size_t error_count =
                engine.settings->diagnostics.fail_on_error ? core::logging::error_count() : 0;
            if (fatal_count > 0 || error_count > 0)
            {
                LOG_ERR("Exiting with failure: %zu fatal and %zu error message(s) were logged during the bake",
                        fatal_count,
                        error_count);
                return EXIT_FAILURE;
            }
            return EXIT_SUCCESS;
        }

        LOG_INF("Engine initialized: entering main loop");

        try
        {
            engine.broadcast_engine_start();

#if defined(ALPHAENGINE_TOOLS)
            // A tool's request, and with modules.hot_reload the reload key,
            // reload every library at the next frame boundary.
            std::vector<core::subscription>& reload_triggers = state->reload_triggers;
            if (libraries.hot_reload_enabled())
            {
                reload_triggers.push_back(engine.events->subscribe<runtime::reload_module_libraries>(
                    [&libraries](const runtime::reload_module_libraries&) { libraries.request_reload(); }));
            }
            if (libraries.hot_reload_enabled() && module_options.hot_reload)
            {
                if (!module_options.reload_key.empty())
                {
                    reload_triggers.push_back(engine.events->subscribe<core::key_down>(
                        [&libraries, key = module_options.reload_key](const core::key_down& event)
                        {
                            if (!event.m_repeat && core::key_name(event.m_key_code) == key)
                            {
                                libraries.request_reload();
                            }
                        }));
                }
                LOG_INF("Module libraries reload when rebuilt%s%s",
                        module_options.reload_key.empty() ? "" : " or on the key ",
                        module_options.reload_key.c_str());
            }
#endif
        }
        catch (const std::exception& e)
        {
            fail_running(*state, e.what());
            return EXIT_FAILURE;
        }
        m_running = std::move(state);
        return std::nullopt;
    }

    void application::fail_running(running& state, const char* what)
    {
        runtime::engine& engine = *state.engine;
        LOG_ERR("Unrecoverable error in main loop: %s", what);
        if (state.show_message_box && engine.window != nullptr)
        {
            engine.window->show_message("Error", what);
        }
        // engine_start went out (at least partly), so its listeners may hold
        // live engine objects: tell them to let go, then take the subsystems
        // down.
        shut_down_after_failure(engine, true);
        state.failed = true;
    }

    bool application::frame()
    {
        if (m_running == nullptr || m_running->failed)
        {
            return false;
        }
        runtime::engine& engine = *m_running->engine;
        if (engine.is_quit_requested())
        {
            return false;
        }
        try
        {
            engine.tick();
#if defined(ALPHAENGINE_TOOLS)
            // Between two frames: no scene is being walked.
            m_running->libraries.update(&engine.services());
            install_late_modules(engine, m_running->libraries, m_modules);
#endif
        }
        catch (const std::exception& e)
        {
            fail_running(*m_running, e.what());
            return false;
        }
        return !engine.is_quit_requested();
    }

    int application::stop()
    {
        if (m_running == nullptr)
        {
            return EXIT_SUCCESS;
        }
        // Taken out of the application first, so the run is over however
        // this returns; the engine goes before the module libraries.
        const std::unique_ptr<running> state = std::move(m_running);
        if (state->failed)
        {
            return EXIT_FAILURE;
        }
        runtime::engine& engine = *state->engine;
        try
        {
            LOG_INF("Quit requested: broadcasting engine_stop");
            engine.broadcast_engine_stop();
        }
        catch (const std::exception& e)
        {
            fail_running(*state, e.what());
            return EXIT_FAILURE;
        }
        LOG_INF("Engine shutting down: tearing down subsystems");
        engine.quit();
        LOG_INF("Engine stopped cleanly");

        // A clean shutdown is not a clean run: [FTL] always fails the process, and with fail_on_error so does any
        // [ERR], which is where Vulkan validation messages arrive.
        const std::size_t fatal_count = core::logging::fatal_count();
        const std::size_t error_count = engine.settings->diagnostics.fail_on_error ? core::logging::error_count() : 0;
        if (fatal_count > 0 || error_count > 0)
        {
            LOG_ERR("Exiting with failure: %zu fatal and %zu error message(s) were logged during the run",
                    fatal_count,
                    error_count);
            return EXIT_FAILURE;
        }

        return EXIT_SUCCESS;
    }
} // namespace app
