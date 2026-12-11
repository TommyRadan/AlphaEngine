// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file engine_settings.hpp
 * @brief The composition root's settings bundle: one struct per module, registered with a
 *        @c core::settings_registry in the fixed order that fixes the `--help` layout and the "resolved"
 *        log lines.
 */

#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include <alpha/config.hpp>
#include <core/export.hpp>
#include <core/input.hpp>
#include <core/time.hpp>
#include <platform/window_settings.hpp>
#include <rendering_engine/camera/camera_settings.hpp>
#include <rendering_engine/graphics_settings.hpp>
#include <rendering_engine/passes/shadow_settings.hpp>
#include <rendering_engine/post_process_settings.hpp>
#include <rendering_engine/resources/streaming_settings.hpp>
#include <rendering_engine/resources/virtual_texturing_settings.hpp>
#include <rendering_engine/ui/ui_settings.hpp>
#include <runtime/animation/update_lod.hpp>
#include <runtime/gameplay/gameplay_settings.hpp>
#if ALPHA_WITH_AUDIO
#include <core/audio/audio_settings.hpp>
#endif
#if ALPHA_WITH_PHYSICS
#include <runtime/navigation/navigation_settings.hpp>
#include <runtime/physics/physics_settings.hpp>
#endif

namespace core
{
    struct audio;
    class settings_registry;
} // namespace core

namespace runtime
{
    /** @brief Content location configuration. Owned by @c runtime: it has no other natural home. */
    struct content_settings
    {
        /**
         * @brief Directory the engine mounts as the root of the virtual filesystem (see core/vfs/vfs.hpp), so
         *        relative asset paths resolve under it. The application sets it from the project's content root
         *        (app/project.hpp), below the user's own settings; empty means the @c content directory beside
         *        the executable. Set from @c content.root in settings.json, @c ALPHAENGINE_CONTENT_ROOT or
         *        @c --content-root.
         */
        std::string root;

        /**
         * @brief The engine's own content directory (assets/engine_content.hpp), which the engine mounts read-only
         *        under the VFS prefix @c engine:/, below the content root. Empty means the @c engine_content
         *        directory beside the executable, else the engine's source tree's. Set from @c content.engine_root in
         *        settings.json, @c ALPHAENGINE_ENGINE_CONTENT_ROOT or @c --engine-content-root.
         */
        std::string engine_root;
    };

    /**
     * @brief Bounded / fail-loud run configuration, read once by @ref engine. Owned by @c runtime: it
     *        configures the main loop itself, not any one subsystem.
     *
     * Exists for headless verification (a CI smoke run under the Vulkan validation layer): a frame limit turns
     * an otherwise-endless @c while(!is_quit_requested()) loop into one that exits on its own, and fail-on-error
     * turns a validation message or any other @c LOG_ERR into a non-zero process exit without the caller having
     * to grep the log.
     */
    struct diagnostics_settings
    {
        /**
         * @brief Frames to render before @ref engine requests a normal quit. 0 (the default) means run
         * forever. Only rendered frames count: a tick skipped while the window is minimized does not advance this
         * counter. Set from @c diagnostics.frame_limit in settings.json, @c ALPHAENGINE_FRAMES or @c --frames.
         */
        unsigned int frame_limit{0};

        /**
         * @brief Whether a @c LOG_ERR logged during the run makes the process exit non-zero, same as a @c LOG_FTL
         * always does. Off by default. Set from @c diagnostics.fail_on_error in settings.json,
         * @c ALPHAENGINE_FAIL_ON_ERROR or @c --fail-on-error (a presence-only flag on the command line).
         */
        bool fail_on_error{false};

        /**
         * @brief Whether nobody is at the screen to answer the run: a failure at start-up or in the frame loop is
         *        then reported through the log and the exit code alone, never in a modal message box, which
         *        would block the process until dismissed. Off by default; a run with a @ref frame_limit or with
         *        @ref fail_on_error is unattended as well (@c app::may_show_message_box). For any other run that
         *        nobody watches: a tool running a project, a script. Set from @c diagnostics.unattended in
         *        settings.json, @c ALPHAENGINE_UNATTENDED or @c --unattended (a presence-only flag on the command
         *        line).
         */
        bool unattended{false};

        /**
         * @brief Where to write a PNG of one rendered frame's tonemapped image (the renderer's LDR target at the
         *        output resolution: the scene after the temporal upscaler and the post chain, before FXAA and
         *        before the UI and debug overlays; see @c runtime::frame_capture). Empty (the default) writes none.
         *        The frame is @ref screenshot_frame, or the last frame of a run limited by @ref frame_limit. Set
         *        from @c diagnostics.screenshot in settings.json, @c ALPHAENGINE_SCREENSHOT or @c --screenshot.
         */
        std::string screenshot_path;

        /**
         * @brief The 1-based rendered frame @ref screenshot_path captures; 0 (the default) means the last frame of a
         *        run limited by @ref frame_limit. Set from @c diagnostics.screenshot_frame in settings.json,
         *        @c ALPHAENGINE_SCREENSHOT_FRAME or @c --screenshot-frame.
         */
        unsigned int screenshot_frame{0};

        /**
         * @brief Where to write a PNG of the image frame generation presented before the screenshot's frame (see
         *        @ref screenshot_frame): the generated frame between it and the frame before, as composed for the
         *        display with the UI drawn over it (where @ref screenshot_path is the rendered frame before FXAA and
         *        the UI). Empty (the default) writes none. Set from
         *        @c diagnostics.screenshot_generated in settings.json, @c ALPHAENGINE_SCREENSHOT_GENERATED or
         *        @c --screenshot-generated.
         */
        std::string screenshot_generated_path;

        /**
         * @brief Where to write one JSON object per rendered frame (JSON Lines): the frame number, the render
         *        passes in recording order with their enabled state, the renderer's draw statistics, and a
         *        @c timing object with the CPU stage and GPU pass times. Everything outside @c timing is
         *        reproducible for a run with a fixed frame time, so two runs compare by value. Empty (the default)
         *        writes none. Set from @c diagnostics.stats_out in settings.json, @c ALPHAENGINE_STATS_OUT or
         *        @c --stats-out.
         */
        std::string stats_path;

        /**
         * @brief Where to write, at exit, a Chrome trace (@c chrome://tracing, Perfetto) of the CPU profiler's
         *        zones: what its per-thread rings still hold of the run's last frames. Needs a build with the
         *        profiler's zones (the @c ALPHAENGINE_PROFILER CMake option; tools builds by default). Empty (the
         *        default) writes none. Set from @c diagnostics.trace_out in settings.json,
         *        @c ALPHAENGINE_TRACE_OUT or @c --trace-out.
         */
        std::string trace_path;

        /**
         * @brief Where to write, as the run ends, what the AI agents did over its last
         *        @ref ai_record_seconds of game time (runtime/ai/ai_recorder.hpp), a recording a tool opens to
         *        scrub through. Tools builds only (the recorder runs there alone). Empty (the default) writes
         *        none. Set from @c diagnostics.ai_record in settings.json, @c ALPHAENGINE_AI_RECORD or
         *        @c --ai-record.
         */
        std::string ai_record_path;

        /**
         * @brief The seconds of game time the AI recorder keeps, the oldest frames dropped first (30 by
         *        default). Set from @c diagnostics.ai_record_seconds in settings.json,
         *        @c ALPHAENGINE_AI_RECORD_SECONDS or @c --ai-record-seconds.
         */
        unsigned int ai_record_seconds{30};

        /**
         * @brief Where to write, as the run ends, the navigation mesh baked
         *        (@c runtime::navigation::world::bake, assets/navmesh_data.hpp): a @c .navmesh file a
         *        @c "navmesh" component's @c baked field names. With @ref frame_limit, the run ends after that many
         *        frames, so a mesh built from colliders that come with assets still loading is baked whole. A run
         *        with no navigation mesh to bake logs an error. Empty (the default) bakes none. Set from
         *        @c diagnostics.bake_navmesh in settings.json, @c ALPHAENGINE_BAKE_NAVMESH or @c --bake-navmesh;
         *        with the engine's physics only.
         */
        std::string bake_navmesh_path;

        /**
         * @brief Whether @ref bake_navmesh_path is checked instead of written: the run logs an error when the file
         *        there is missing or differs from what the bake would write (a bake writes the same bytes for the
         *        same scene and settings), so a check run with @c --fail-on-error fails on a baked mesh that is out
         *        of date. Off by default. Set from @c diagnostics.bake_navmesh_check in settings.json,
         *        @c ALPHAENGINE_BAKE_NAVMESH_CHECK or @c --bake-navmesh-check (a presence-only flag on the command
         *        line).
         */
        bool bake_navmesh_check{false};

        /**
         * @brief Where under the content root to write the startup scene's lightmaps
         *        (@c runtime::bake_lighting): the application bakes the scene as it loaded, once its assets
         *        are resident and before the first frame, writes the lightmap fields into its file
         *        (@c runtime::write_baked_lightmaps) and exits, with a failing exit code when the bake
         *        fails. Empty (the default) bakes none. Set from @c diagnostics.bake_lighting in settings.json,
         *        @c ALPHAENGINE_BAKE_LIGHTING or @c --bake-lighting.
         */
        std::string bake_lighting_directory;

        /** @brief The side of every baked lightmap, in texels (@c --bake-lighting-resolution, 512 by default). */
        unsigned int bake_lighting_resolution{512};

        /** @brief Paths traced per lightmap texel (@c --bake-lighting-samples, 256 by default). */
        unsigned int bake_lighting_samples{256};

        /** @brief The seed of the bake's random numbers: the same seed bakes the same lightmaps (@c
         * --bake-lighting-seed). */
        unsigned int bake_lighting_seed{1};
    };

    /** @brief The @c accessibility section: what a screen reader is told (runtime/accessibility_bridge.hpp). */
    struct accessibility_settings
    {
        /**
         * @brief A file the engine writes what a screen reader would be told to, frame by frame; empty for none.
         *        Set from @c accessibility.log in settings.json, @c ALPHAENGINE_ACCESSIBILITY_LOG or
         *        @c --accessibility-log.
         */
        std::string log_path;
    };

    /**
     * @brief Game-time configuration, read once by @ref engine into its clock (@c core::time). Owned by
     *        @c runtime: the scheduler it paces is the world layer's.
     */
    struct time_settings
    {
        /**
         * @brief The game time scale the engine starts at: 1 (the default) is real time, below 1 slows the game
         *        down, above 1 speeds it up and 0 starts it paused. Physics, animation, behaviours, scripts and
         *        audio run at it; the frame loop, the editor and the UI do not. Changed at run time through
         *        @c core::time::set_time_scale (the editor's Profiler panel, Lua's @c time.scale), which clamps it
         *        to [0, @c core::time::max_time_scale]. Set from @c time.scale in settings.json,
         *        @c ALPHAENGINE_TIME_SCALE or @c --time-scale, each of which rejects a value outside that range
         *        and keeps the earlier one.
         */
        float scale{1.0f};

        /**
         * @brief Seconds the clock advances per frame, in place of the wall-clock time between frames; 0 (the
         *        default) follows real time. A fixed frame time makes a run reproducible: the same frame count
         *        gives the same game and render time, so screenshots and statistics of two runs can be compared.
         *        Set from @c time.frame_time in settings.json, @c ALPHAENGINE_FRAME_TIME or @c --frame-time.
         */
        float frame_time{0.0f};

        /**
         * @brief The longest real time, in seconds, one frame reports (@c core::time::max_delta_time): after a
         *        stall, a debugger break or a long hitch, per-frame updates, animation and audio take one step of at
         *        most this long instead of jumping by the whole pause. Set from @c time.max_delta in settings.json,
         *        @c ALPHAENGINE_TIME_MAX_DELTA or @c --time-max-delta.
         */
        float max_delta{static_cast<float>(core::time::default_max_delta_time)};
    };

    /**
     * @brief The network transport's settings (runtime/networking.hpp), read once by the engine's
     *        @c network_hub when it comes up; with the engine's networking only.
     */
    struct network_settings
    {
        /**
         * @brief The key a game's servers and clients share, as 64 hexadecimal digits: a client makes its connect
         *        token with it and a server accepts only tokens made with its own. Empty, the hub uses a fixed
         *        development key and warns that any build of the engine can connect. Set from
         *        @c networking.key in settings.json (a project's settings, say) or @c ALPHAENGINE_NETWORK_KEY.
         */
        std::string key;

        /** @brief Seconds a connection may stay silent before it times out. @c networking.timeout_seconds. */
        unsigned int timeout_seconds{10};

        /**
         * @brief Network conditions simulated on what every server and client the hub makes sends: a delay in
         *        milliseconds, up to this much more or less at random, the share of packets dropped and of
         *        packets sent twice, in percent. @c networking.simulate_latency_ms (@c --net-latency),
         *        @c simulate_jitter_ms (@c --net-jitter), @c simulate_loss_percent (@c --net-loss) and
         *        @c simulate_duplicate_percent (@c --net-duplicates).
         */
        float simulate_latency_ms{0.0f};
        float simulate_jitter_ms{0.0f};
        float simulate_loss_percent{0.0f};
        float simulate_duplicate_percent{0.0f};

        /**
         * @brief Snapshots a second a server's replication sends each client, and the bytes a second they may take
         *        per client (runtime/replication/replication.hpp). @c networking.replication_rate_hz and
         *        @c networking.replication_bytes_per_second.
         */
        float replication_rate_hz{20.0f};
        unsigned int replication_bytes_per_second{16000};
    };

    /**
     * @brief The limits every script runs under, read once by the script host when it comes up. Owned by
     *        @c runtime: the host lives in its scripting layer.
     */
    struct scripting_settings
    {
        /**
         * @brief The most Lua instructions one call into a script may run — a hook, a callback, or the script's
         *        top-level code as it loads — before it is stopped with an error, so a runaway loop stops its
         *        behaviour instead of hanging the game; 0 means no limit. Counted in steps of a thousand. Set from
         *        @c scripting.instruction_budget in settings.json, @c ALPHAENGINE_SCRIPT_INSTRUCTION_BUDGET or
         *        @c --script-instruction-budget.
         */
        unsigned int instruction_budget{10'000'000};

        /**
         * @brief The most memory, in MiB, the Lua state may hold; an allocation a script makes past it fails with
         *        an out-of-memory error that stops the behaviour that made it. 0 means no limit. Set from
         *        @c scripting.memory_limit_mb in settings.json, @c ALPHAENGINE_SCRIPT_MEMORY_LIMIT_MB or
         *        @c --script-memory-limit.
         */
        unsigned int memory_limit_mb{256};

        /**
         * @brief The loopback port the script debugger listens on for an editor speaking the Debug Adapter
         *        Protocol (runtime/scripting/script_host.hpp); 0, the default, starts no debugger. Tools builds
         *        only: a build without the tools warns and ignores it. Set from @c scripting.debugger_port in
         *        settings.json, @c ALPHAENGINE_SCRIPT_DEBUGGER_PORT or @c --script-debugger-port.
         */
        unsigned int debugger_port{0};

        /**
         * @brief Whether start-up waits, once the script debugger listens, until an editor has attached, so a
         *        breakpoint on a script's first lines is hit. Set from @c scripting.debugger_wait,
         *        @c ALPHAENGINE_SCRIPT_DEBUGGER_WAIT or @c --script-debugger-wait.
         */
        bool debugger_wait{false};

        /**
         * @brief Whether the script host runs a full collection of the Lua state on the first frame after a
         *        scene load, once the loaded scripts' @c on_start hooks have run (runtime/scripting/script_host.hpp),
         *        so the garbage a load leaves is freed at once instead of over the thousands of frames the
         *        collector's per-frame step takes to reach it. On by default; a game whose state is so large that
         *        a full collection at a load costs more than it is willing to pay turns it off. Set from
         *        @c scripting.collect_after_load, @c ALPHAENGINE_SCRIPT_COLLECT_AFTER_LOAD or
         *        @c --script-collect-after-load.
         */
        bool collect_after_load{true};
    };

    /**
     * @brief How the application reloads the game module libraries a project names (app/module_libraries.hpp),
     *        in tools builds only: a build without the tools loads each once and keeps it.
     */
    struct module_settings
    {
        /**
         * @brief Whether a module library is reloaded when its file changes (a rebuild) or the reload key is
         *        pressed: its components and behaviours are taken out of the scenes with their fields, the library
         *        is unloaded, its new build loaded, and they come back. On by default in tools builds. A tool's
         *        request (@c runtime::reload_module_libraries) reloads whether or not it is on: a tools build
         *        loads every library from a copy, so its file can be rebuilt while it runs. Set from
         *        @c modules.hot_reload in settings.json, @c ALPHAENGINE_MODULE_HOT_RELOAD or
         *        @c --module-hot-reload.
         */
        bool hot_reload{true};

        /**
         * @brief The physical key that reloads every module library, by its binding name (@c core::key_name:
         *        @c "f5", ...); empty for none. Neither the engine nor its tools bind a function key, so F5 is free
         *        unless the game binds it; a game that wants it sets another key, or none, in its project's
         *        settings. Set from @c modules.reload_key, @c ALPHAENGINE_MODULE_RELOAD_KEY or
         *        @c --module-reload-key.
         */
        std::string reload_key{"f5"};
    };

    /** @brief Which audio middleware plays in place of the engine's mixer (runtime/audio_middleware.hpp). */
    struct audio_middleware_settings
    {
        /**
         * @brief The name of the middleware to play through, one a plugin of the executable offers
         *        (@c app::application::add_audio_middleware, @c "fmod" say); empty for the engine's own mixer, and
         *        a name no plugin offers plays through the mixer with a warning. Set from @c audio_middleware.name,
         *        @c ALPHAENGINE_AUDIO_MIDDLEWARE or @c --audio-middleware.
         */
        std::string name;
    };

    /** @brief Which locale's text the game shows (runtime/localization.hpp). */
    struct localization_settings
    {
        /**
         * @brief The locale shown at start-up, a language tag (@c "de", @c "pt-BR"); empty for the default locale.
         *        Set from @c localization.locale, @c ALPHAENGINE_LOCALE or @c --locale.
         */
        std::string locale;

        /**
         * @brief The locale whose text stands in for a key the shown locale lacks. Set from
         *        @c localization.default_locale, @c ALPHAENGINE_DEFAULT_LOCALE or @c --default-locale.
         */
        std::string default_locale{"en"};
    };

    /**
     * @brief Every module-owned settings struct the engine is constructed around.
     *
     * Plain data. Each member's own default constructor holds its compiled defaults; @ref register_engine_settings
     * followed by @c core::load_settings layers the config file, the environment and the command line on top.
     * @ref engine takes the resolved struct by value at construction and subsystems read it afterwards. Nothing
     * writes to it once the engine is up, except the one documented write-back of the resolved native window
     * size in @c platform::window::init.
     */
    struct engine_settings
    {
        platform::window_settings window;
        rendering_engine::graphics_settings graphics;
        rendering_engine::camera_settings camera;
        rendering_engine::shadow_settings shadows;
        rendering_engine::streaming_settings streaming;
        rendering_engine::ui_settings ui;
        rendering_engine::virtual_texturing_settings virtual_texturing;
        rendering_engine::post_process_settings post;
        core::input_settings input;
#if ALPHA_WITH_AUDIO
        core::audio_settings audio;
        audio_middleware_settings audio_middleware;
#endif
        content_settings content;
        diagnostics_settings diagnostics;
        accessibility_settings accessibility;
        time_settings time;
        scripting_settings scripting;
        network_settings networking;
        animation::update_lod_settings animation;
        module_settings modules;
        localization_settings localization;
        gameplay::gameplay_settings gameplay;
#if ALPHA_WITH_PHYSICS
        physics::physics_settings physics;
        navigation::navigation_settings navigation;
#endif

        /**
         * @brief The user's settings file (@c core::settings_load_result::settings_file), which
         *        @ref engine::save_audio_settings writes to; empty when there is none. Not a setting: the
         *        application sets it once the settings resolve.
         */
        std::filesystem::path settings_file;
    };

    /**
     * @brief Registers every module's settings section against @p registry, in the order that fixes the
     *        `--help` layout and the "resolved" log lines: window, graphics / camera / shadows, streaming, input,
     *        audio and audio_middleware (with the engine's audio), content, diagnostics, accessibility,
     *        time, scripting, animation, modules, localization, physics (with the engine's physics), and finally
     *        post-processing (registered last so its many options print as their own trailing `--help` block,
     *        matching the historical command-line layout).
     */
    ALPHA_API void register_engine_settings(core::settings_registry& registry, engine_settings& out);

#if ALPHA_WITH_AUDIO
    /**
     * @brief Takes the volumes @p mixer's built-in buses have now, and its spatialization, into @p settings and
     *        writes them to the `audio` section of the user's settings file (@ref engine_settings::settings_file),
     * keeping the rest of the file, so the next start resolves them as the user's own.
     * @return false (logged) when there is no settings file or it cannot be written.
     */
    ALPHA_API bool save_audio_settings(engine_settings& settings, const core::audio& mixer);
#endif

    /**
     * @brief The file the players' rebinds are saved to and read back from at start
     *        (@c core::input::save_user_bindings): `input_bindings.json` in the user's preference directory;
     *        empty when there is no preference directory.
     */
    ALPHA_API std::filesystem::path input_bindings_file();

    /**
     * @brief Assembles the full `--help` text: the registered sections' own lines (see
     *        @c core::settings_registry::help_lines_for), interleaved with the handful of literal fragments
     *        @c core owns directly (the preamble, `--log-level` / `--settings` / `-h`, the epilogue) and the
     *        post-processing block's own header.
     * @param leading_options The `--help` lines of the options the caller reads itself, before the settings
     *                        resolve (the application's `--project`), printed first.
     */
    ALPHA_API std::string settings_help_text(const core::settings_registry& registry,
                                             std::string_view leading_options = {});
} // namespace runtime
