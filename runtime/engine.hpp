// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file engine.hpp
 * @brief Central, owning container for every engine subsystem.
 *
 * @ref engine owns each subsystem as a @c std::unique_ptr so
 * construction/destruction order is explicit and deterministic. Nothing
 * looks the engine up: its owner (the application) holds it, and game code
 * and the engine's components reach its subsystems through the
 * @ref runtime::engine_services it hands out (runtime/engine_services.hpp).
 */

#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <alpha/config.hpp>
#include <core/math/dvec3.hpp>
#include <core/subscription.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/scheduler.hpp>

// Forward declarations keep this header lightweight. Subsystem headers
// are included only in engine.cpp where the unique_ptrs are constructed
// and destroyed.
namespace runtime
{
    class shader_binary_cache;
    struct engine_settings;
} // namespace runtime
namespace core
{
    struct event_bus;
    class settings_sources;
} // namespace core
namespace core
{
    struct input;
}
namespace core
{
    struct job_pool;
    class async_io;
} // namespace core
namespace core
{
    struct time;
}
namespace core
{
    struct audio;
}
namespace platform
{
    struct window;
}
namespace assets
{
    struct asset_database;
    class derived_data_cache;
} // namespace assets
namespace rendering_engine
{
    struct texture_demand;
    namespace gpu
    {
        struct device;
    }
    struct asset_cache;
    struct renderer;
} // namespace rendering_engine
namespace runtime
{
    class audio_middleware;
    class frame_capture;
    class dialogue_system;
    class lip_sync_system;
    class music_player;
    class sound_player;
    struct debris_pool;
    struct scene;
    struct scene_manager;
    struct tool;
    struct project_info;
    class tool_context;
    class tool_host;
} // namespace runtime
namespace runtime
{
    struct save_games;
    struct script_host;
    class ui_file_watcher;
    class network_hub;
    class localization;
    class content_chunks;
    struct ui_pointer;
    class ui_screens;
    class accessibility_service;
    class wind_system;
    class world_streamer;
} // namespace runtime
namespace runtime::physics
{
    struct world;
}
namespace runtime::navigation
{
    struct world;
}
namespace runtime::ai
{
    struct ai_recorder;
    struct perception_world;
    struct query_system;
    struct smart_objects;
} // namespace runtime::ai
namespace runtime::crowd
{
    struct crowd_world;
}
namespace runtime::gameplay
{
    class game_framework;
}

namespace runtime
{
    /**
     * @brief Owning container for every engine subsystem.
     *
     * The constructor wires up each subsystem; the destructor tears them
     * down in reverse. Not copyable and not moveable — its scenes and the
     * game code hold the address of its @ref services.
     *
     * One engine per process, by choice: a second is refused while one is
     * live (the constructor logs a fatal error and throws), since the node
     * registry, the type registry, the VFS and the log it builds on are
     * process-wide.
     *
     * All methods are main-thread-only. Member access is not
     * synchronised.
     */
    struct engine
    {
        /**
         * @brief Wires every subsystem up around the resolved @p values
         *        (see @ref runtime::register_engine_settings and @ref core::load_settings).
         *        @c runtime::engine_settings{} gives the compiled defaults. Throws while another engine is live.
         */
        explicit engine(engine_settings values);
        ~engine();

        engine(const engine&) = delete;
        engine& operator=(const engine&) = delete;
        engine(engine&&) = delete;
        engine& operator=(engine&&) = delete;

        /**
         * @brief Initializes every subsystem in dependency order — the
         *        window, then the GPU device against it, then the renderer —
         *        and turns log buffering on (@c core::logging::set_buffered)
         *        for the frame loop. The game goes in afterwards: the
         *        application loads its project's startup scene and installs
         *        its game modules (runtime/game_module.hpp).
         */
        void init();

        /** @brief Turns log buffering off, then tears every subsystem down in reverse order. */
        void quit();

        /**
         * @brief Runs one iteration of the main loop: advances the clock,
         *        runs the frame's schedule (@ref systems), then, unless the
         *        window is minimized, its render extraction and the renderer,
         *        and finally flushes the frame's log lines
         *        (@c core::logging::flush).
         *
         * The engine's own systems, which @ref init adds to @ref systems,
         * are listed stage by stage, with their orders, in
         * @c runtime::engine_order (runtime/scheduler.hpp). While the game
         * is paused the fixed steps, @c physics_interpolation,
         * @c scene_update and @c animation do not run; everything else does.
         */
        void tick();

        /** @brief Broadcasts @c engine_start on the event bus. */
        void broadcast_engine_start();

        /** @brief Broadcasts @c engine_stop on the event bus. */
        void broadcast_engine_stop();

        /** @brief Returns true when a @c quit_requested event has been observed (and not held, see @ref
         * set_quit_guard). */
        bool is_quit_requested() const noexcept;

        /**
         * @brief Whether the engine runs headless: on the null graphics backend (`graphics.backend` `null`, a
         *        dedicated server's), with no window, GPU or audio device.
         *
         * A headless engine brings up SDL's events subsystem in place of the window (so a signal still quits
         * it), an audio mixer with no output and the renderer on the null GPU device, so scenes, materials and
         * meshes load as they do on a client; each frame runs every stage but `render_extract`, draws nothing,
         * and sleeps out the rest of its share of a second at `graphics.headless_frame_rate`.
         */
        bool is_headless() const noexcept
        {
            return m_headless;
        }

        /**
         * @brief Bakes @p scene's lightmaps as the diagnostics settings ask
         *        (diagnostics_settings::bake_lighting_directory and the
         *        resolution, samples and seed beside it), once its assets are
         *        resident, and writes the new lightmap fields into its scene
         *        file (runtime::write_baked_lightmaps); false, with the reason
         *        logged, on failure. The application calls it for the startup
         *        scene before the first frame, then exits.
         */
        bool bake_lighting(scene& scene);

        /**
         * @brief Lets @p guard hold a quit request: each @c quit_requested
         *        event asks it, and only a @c true answer ends the loop. An
         *        empty guard (the default) lets every request through.
         *
         * For a tool with unsaved work: the editor holds the quit, asks
         * whether to save, and emits @c quit_requested again once answered.
         * The frame limit (@c diagnostics.frame_limit) ends the loop
         * whatever the guard says.
         */
        void set_quit_guard(std::function<bool()> guard);

        /**
         * @brief The engine's subsystems as game code reaches them: what a
         *        game module's bootstrap is handed and what every scene this
         *        engine creates hands its behaviours
         *        (runtime/engine_services.hpp). Filled at construction; stable
         *        for the engine's lifetime.
         */
        const engine_services& services() const noexcept
        {
            return m_services;
        }

        /**
         * @brief Adds @p value to the tools the engine drives (an editor,
         *        any other tool; see runtime/tool.hpp), after any added
         *        before; null adds none. Call before @ref init. The engine
         *        owns it from then on.
         */
        void add_tool(std::unique_ptr<tool> value);

        /**
         * @brief Sets the project the engine runs as its tools see it
         *        (@c tool_context::project; the application sets the one it
         *        resolved). Call before @ref init, so the tools see it from
         *        their @c tool::init; the application sets it again when a
         *        reload request loads module libraries the project names that
         *        were skipped, with the modules and libraries still skipped
         *        (@c runtime::game_modules_installed).
         */
        void set_project(project_info value);

        /** @brief The project set with @ref set_project; a default @c project_info until then. */
        const project_info& project() const noexcept;

        /**
         * @brief Sets which settings layer gave each setting its value, as
         *        the engine's tools see it (@c tool_context::settings_sources;
         *        the application sets the record @c core::load_settings kept).
         *        Call before @ref init, so the tools see it from their
         *        @c tool::init.
         */
        void set_settings_sources(core::settings_sources value);

        /**
         * @brief Writes the volumes the mixer's built-in buses have now, and
         *        its spatialization, to the `audio` section of the user's
         *        settings file (@c engine_settings::settings_file), keeping
         *        the rest of the file, so the next start resolves them as the
         *        user's own.
         * @return false (logged) when there is no settings file, it cannot be
         *         written, or the build has no audio.
         */
        bool save_audio_settings();

        /** @brief The record set with @ref set_settings_sources; empty until then. */
        const core::settings_sources& settings_sources() const noexcept;

        /**
         * @brief Has @ref init mount the content directory @p root of the
         *        plugin @p name read-only under the VFS prefix @p name (its
         *        files read as @c <name>:/<path>, and a file at
         *        @c <name>/<path> in the content root overrides one) and
         *        list its assets in the asset database under that prefix,
         *        as it does the engine's own content. Call before
         *        @ref init; the application adds the project's
         *        (@c app::project::plugin_content). Its meta files ship with
         *        the plugin and are never written.
         */
        void add_plugin_content(std::string name, std::filesystem::path root);

#if ALPHA_WITH_AUDIO
        /**
         * @brief Has the engine play through @p middleware in place of its
         *        mixer (runtime/audio_middleware.hpp): @ref init leaves the
         *        mixer's device closed and brings @p middleware up once the
         *        content is mounted, falling back to the mixer, with a
         *        warning, when it cannot come up. Call before @ref init; the
         *        application hands over the one the settings choose
         *        (@c app::application::add_audio_middleware).
         */
        void set_audio_middleware(std::unique_ptr<runtime::audio_middleware> middleware);
#endif

        // Subsystems. Owned as unique_ptr so lifetime mirrors the
        // engine's own lifetime, in the order they are declared here.
        std::unique_ptr<engine_settings> settings;
        std::unique_ptr<core::time> time;
        // The frame's schedule: every engine and game system, stage by
        // stage. Paced by the clock above, so it goes before it.
        std::unique_ptr<runtime::scheduler> systems;
        std::unique_ptr<core::job_pool> jobs;
        // The I/O thread: file reads through the VFS that block on the disk
        // rather than on the workers above, served by priority.
        std::unique_ptr<core::async_io> io;
        std::unique_ptr<core::event_bus> events;
        // No rendering dependency (the platform's playback device, opened
        // independently of the window), so it lives here as a
        // core-level subsystem rather than under rendering_engine. A build
        // without audio has none (ALPHA_WITH_AUDIO), and neither has it
        // the physics world or the script host below without their
        // features: engine_services' pointers to them are null.
#if ALPHA_WITH_AUDIO
        std::unique_ptr<core::audio> audio;
        // The audio middleware playing in place of the mixer, when one was
        // set and came up; null otherwise (engine_services::audio_middleware).
        std::unique_ptr<runtime::audio_middleware> audio_middleware;
        // Plays sound containers through the mixer (engine_services::sounds).
        std::unique_ptr<runtime::sound_player> sounds;
        // Plays interactive music on the mixer's music bus (engine_services::music).
        std::unique_ptr<runtime::music_player> music;
        // Plays spoken lines on the mixer's voice bus (engine_services::dialogue), from the localization's text.
        std::unique_ptr<runtime::dialogue_system> dialogue;
        // Moves the faces of the dialogue lines' speakers with the lines (runtime/lip_sync.hpp).
        std::unique_ptr<runtime::lip_sync_system> lip_sync;
#endif
        std::unique_ptr<core::input> input;
        std::unique_ptr<platform::window> window;
        std::unique_ptr<rendering_engine::gpu::device> gpu;
        std::unique_ptr<rendering_engine::asset_cache> assets;
        // Tools builds over loose content: reloads the UI documents and stylesheets live documents read when their
        // files change (runtime/ui_reload.hpp), polled once a second; null otherwise.
        std::unique_ptr<runtime::ui_file_watcher> ui_reload;
        // The GUID of every asset under the content root, made and scanned
        // by init once the root is mounted; the asset cache loads by GUID
        // through it. It writes missing meta files only in tools builds.
        std::unique_ptr<assets::asset_database> asset_database;
        // What tools builds keep their compiled shaders in (runtime/shader_binary_cache.hpp) and, over loose content,
        // their loose model imports and navigation tiles: the local store
        // assets::derived_data_cache::default_local_directory names, shared with ALPHAENGINE_DDC_SHARED's when it is
        // set. Null in other builds and where there is no local store.
        std::unique_ptr<assets::derived_data_cache> derived_data;
        // The shader compiler's binary store over derived_data, installed before the device comes up; null without it.
        std::unique_ptr<runtime::shader_binary_cache> shader_binaries;
        std::unique_ptr<rendering_engine::renderer> renderer;
        // Rigid-body simulation, stepped once per fixed update. Outlives the
        // scenes so their physics components unregister against it.
#if ALPHA_WITH_PHYSICS
        std::unique_ptr<runtime::physics::world> physics;
        // Navigation meshes built from the scenes' colliders, path queries
        // and the crowd of agents. Outlives the scenes, so their navigation
        // components leave it.
        std::unique_ptr<runtime::navigation::world> navigation;
        // What AI agents see and hear, and the noises gameplay makes.
        std::unique_ptr<runtime::ai::perception_world> perception;
        // The pieces of the broken destructible nodes, within their lifetime
        // and budget.
        std::unique_ptr<runtime::debris_pool> debris;
#endif
        // The environment queries the AI runs. Outlives the scenes, so the
        // behaviour tree tasks waiting on one cancel it as they go.
        std::unique_ptr<runtime::ai::query_system> queries;
        // The smart objects' claims. Outlives the scenes, so the tasks using a
        // slot release it as they go.
        std::unique_ptr<runtime::ai::smart_objects> smart_objects;
        // The mass crowds' agents, kept outside the scenes.
        std::unique_ptr<runtime::crowd::crowd_world> crowds;
#if ALPHAENGINE_TOOLS
        // What the AI agents did over the last seconds of game time, which a
        // tool scrubs through and --ai-record writes as the run ends.
        std::unique_ptr<runtime::ai::ai_recorder> ai_recorder;
#endif
        // The Lua state scripted behaviours run in. Outlives the scenes, so
        // every scripted behaviour is gone before the state closes.
#if ALPHA_WITH_SCRIPTING
        std::unique_ptr<runtime::script_host> scripts;
#endif
        // The servers and clients the game opens, updated every frame. Outlives
        // the script host, so the scripts' servers and clients close first.
#if ALPHA_WITH_NETWORKING
        std::unique_ptr<runtime::network_hub> network;
#endif
        // Every scene: the persistent one plus whatever is loaded. New
        // content goes to scenes->active_scene().
        std::unique_ptr<runtime::scene_manager> scenes;
        // Save games over the scenes, written and read on the I/O thread;
        // their slots are under the user's preference directory.
        std::unique_ptr<runtime::save_games> saves;
        // The game's string tables and the locale shown; its labels with a
        // text key follow a change of locale in every scene above.
        std::unique_ptr<runtime::localization> localization;
        // The project's content chunks: which are installed, owned and mounted, mounted at init as they are and
        // later on request (runtime/content_chunks.hpp).
        std::unique_ptr<runtime::content_chunks> content;
        // The mouse pointer over the widgets of every scene's UI documents:
        // hover, press, click and drag (runtime/ui_pointer.hpp).
        std::unique_ptr<runtime::ui_pointer> ui_pointer;
        // The UI's screen stack: menus and overlays over the game's UI (runtime/ui_screens.hpp).
        std::unique_ptr<runtime::ui_screens> ui_screens;
        // What a screen reader is told and the actions it takes (runtime/accessibility_bridge.hpp).
        std::unique_ptr<runtime::accessibility_service> accessibility;
        // The wind of the scenes above, or the one the game sets in its
        // place (runtime/wind.hpp).
        std::unique_ptr<runtime::wind_system> wind;
        // The streamed world: its cells load and unload as additive scenes
        // above around the streaming sources (runtime/world_streaming.hpp).
        std::unique_ptr<runtime::world_streamer> world;
        // The game mode, the game's state, its players and the camera it is
        // seen through, over the scenes above
        // (runtime/gameplay/game_framework.hpp).
        std::unique_ptr<runtime::gameplay::game_framework> gameplay;

    private:
        // Adds the engine's own systems (see tick) to the scheduler.
        // Where the crowds measure their levels of detail and promotion from: the players' pawns, else the active
        // camera as the last frame drew it.
        std::vector<core::math::dvec3> crowd_viewers();
        void add_engine_systems();

        // Writes the navigation mesh baked, at quit, when the diagnostics
        // settings ask for it (diagnostics_settings::bake_navmesh_path).
        void bake_navmesh();

        // Writes the AI recorder's recording, at quit, when the diagnostics
        // settings ask for it (diagnostics_settings::ai_record_path).
        void write_ai_recording();

        // The services view of the subsystems above (see services); filled
        // in the constructor, before the scene manager that hands it out.
        engine_services m_services;

        // The texture streamer's demand, reused frame to frame.
        std::vector<rendering_engine::texture_demand> m_texture_demand;

        // Sleeps out the rest of a headless frame's share of a second at
        // graphics.headless_frame_rate (see is_headless).
        void pace_headless_frame();

        bool m_quit_requested{false};
        // Asked before a quit_requested event ends the loop (see set_quit_guard).
        std::function<bool()> m_quit_guard;
        // Owns the bus listener that sets m_quit_requested; dropped before the
        // bus is torn down so the [this] capture never outlives the engine.
        core::subscription m_quit_subscription;
        // Hands the GPU device the window's HDR state as it changes;
        // dropped with m_quit_subscription.
        core::subscription m_window_hdr_subscription;
        // Hands the AI recorder the smart objects' claims (tools builds);
        // dropped with m_quit_subscription.
        core::subscription m_ai_recorder_subscription;
        // Frames rendered so far (every frame, headless), for
        // diagnostics.frame_limit and the capture.
        unsigned int m_frames_rendered{0};
        // Whether the engine runs on the null graphics backend (see
        // is_headless), and when a headless frame's share of a second ends.
        bool m_headless{false};
        std::chrono::steady_clock::time_point m_next_headless_frame{};
        // Writes the screenshot and the per-frame statistics the diagnostics
        // settings ask for (see frame_capture).
        std::unique_ptr<runtime::frame_capture> m_capture;
        // The plugins' content directories, by plugin name, which init
        // mounts (see add_plugin_content).
        std::vector<std::pair<std::string, std::filesystem::path>> m_plugin_content;
        // The tools the executable added (see add_tool), and what the
        // engine offers them; the context is made by init, when there are
        // tools.
        std::unique_ptr<runtime::tool_host> m_tools;
        std::unique_ptr<runtime::tool_context> m_tool_context;
#if ALPHA_WITH_AUDIO
        // Brings up the middleware set with set_audio_middleware, or, when it
        // cannot come up, drops it and opens the mixer's device instead.
        void init_audio_middleware();
#endif
        // The engine's own systems; dropped in quit, before the subsystems
        // they run go down.
        std::vector<system_registration> m_engine_systems;
#if ALPHAENGINE_TOOLS
        // Seconds of real time since the UI file watcher last polled.
        double m_ui_reload_wait{0.0};
#endif
    };
} // namespace runtime
