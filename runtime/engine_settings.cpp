// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/engine_settings.hpp>

#include <string>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/settings.hpp>
#include <core/settings_registry.hpp>
#include <core/time.hpp>
#include <platform/platform.hpp>
#include <rendering_engine/settings_registration.hpp>
#if ALPHA_WITH_AUDIO
#include <core/audio/audio_settings.hpp>
#endif

namespace runtime
{
    namespace
    {
        void register_content_and_diagnostics(core::settings_registry& registry,
                                              content_settings& content,
                                              diagnostics_settings& diagnostics)
        {
            core::typed_section<content_settings> content_section =
                core::add_typed_section(registry, "content", content);
            content_section.add_text("root", &content_settings::root)
                .with_env("ALPHAENGINE_CONTENT_ROOT")
                .with_cli("--content-root")
                .with_help("  --content-root <path>    directory relative asset paths resolve under\n");
            content_section.add_text("engine_root", &content_settings::engine_root)
                .with_env("ALPHAENGINE_ENGINE_CONTENT_ROOT")
                .with_cli("--engine-content-root")
                .with_help("  --engine-content-root <path>\n"
                           "                           the engine's own content, read as engine:/<path>\n");
            content_section.set_log_resolved(
                [](const content_settings& s)
                {
                    LOG_INF("Content settings resolved: content_root='%s' engine_root='%s'",
                            s.root.empty() ? "(beside the executable)" : s.root.c_str(),
                            s.engine_root.empty() ? "(beside the executable, else the engine's source tree)"
                                                  : s.engine_root.c_str());
                });

            core::typed_section<diagnostics_settings> diagnostics_section =
                core::add_typed_section(registry, "diagnostics", diagnostics);
            diagnostics_section.add_count("frame_limit", &diagnostics_settings::frame_limit, 0, 1'000'000'000u)
                .with_env("ALPHAENGINE_FRAMES")
                .with_cli("--frames")
                .with_help("  --frames <n>             quit after rendering n frames (0 = run forever, the "
                           "default)\n");
            diagnostics_section.add_flag("fail_on_error", &diagnostics_settings::fail_on_error)
                .with_env("ALPHAENGINE_FAIL_ON_ERROR")
                .with_cli("--fail-on-error", core::settings_cli_style::presence)
                .with_help("  --fail-on-error          exit non-zero if any [ERR] line is logged, not only "
                           "[FTL]\n");
            diagnostics_section.add_flag("unattended", &diagnostics_settings::unattended)
                .with_env("ALPHAENGINE_UNATTENDED")
                .with_cli("--unattended", core::settings_cli_style::presence)
                .with_help("  --unattended             report a failure through the log and the exit code alone, "
                           "never in a message box\n");
            diagnostics_section.add_text("screenshot", &diagnostics_settings::screenshot_path)
                .with_env("ALPHAENGINE_SCREENSHOT")
                .with_cli("--screenshot")
                .with_help("  --screenshot <file.png>  write the tonemapped image of one frame (see "
                           "--screenshot-frame); <file.pfm> writes the frame as composed, as floats\n");
            diagnostics_section
                .add_count("screenshot_frame", &diagnostics_settings::screenshot_frame, 0, 1'000'000'000u)
                .with_env("ALPHAENGINE_SCREENSHOT_FRAME")
                .with_cli("--screenshot-frame")
                .with_help("  --screenshot-frame <n>   frame --screenshot captures (0 = the last of --frames, the "
                           "default)\n");
            diagnostics_section.add_text("screenshot_generated", &diagnostics_settings::screenshot_generated_path)
                .with_env("ALPHAENGINE_SCREENSHOT_GENERATED")
                .with_cli("--screenshot-generated")
                .with_help("  --screenshot-generated <file.png>  write the image frame generation presented before "
                           "the --screenshot-frame's own, with the UI\n");
            diagnostics_section.add_text("stats_out", &diagnostics_settings::stats_path)
                .with_env("ALPHAENGINE_STATS_OUT")
                .with_cli("--stats-out")
                .with_help("  --stats-out <file>       write each frame's passes, draw statistics and timings "
                           "as JSON Lines\n");
            diagnostics_section.add_text("trace_out", &diagnostics_settings::trace_path)
                .with_env("ALPHAENGINE_TRACE_OUT")
                .with_cli("--trace-out")
                .with_help("  --trace-out <file>       write the CPU profiler's zones as a Chrome trace at exit\n");
            diagnostics_section.add_text("ai_record", &diagnostics_settings::ai_record_path)
                .with_env("ALPHAENGINE_AI_RECORD")
                .with_cli("--ai-record")
                .with_help("  --ai-record <file>       write what the AI agents did over the run's last seconds "
                           "as the run ends (tools builds)\n");
            diagnostics_section.add_count("ai_record_seconds", &diagnostics_settings::ai_record_seconds, 1, 3600)
                .with_env("ALPHAENGINE_AI_RECORD_SECONDS")
                .with_cli("--ai-record-seconds")
                .with_help("  --ai-record-seconds <n>  seconds of game time the AI recorder keeps (30 by "
                           "default)\n");
            diagnostics_section.add_text("bake_navmesh", &diagnostics_settings::bake_navmesh_path)
                .with_env("ALPHAENGINE_BAKE_NAVMESH")
                .with_cli("--bake-navmesh")
                .with_help("  --bake-navmesh <file>    write the navigation mesh, baked, to file as the run ends "
                           "(see --frames)\n");
            diagnostics_section.add_flag("bake_navmesh_check", &diagnostics_settings::bake_navmesh_check)
                .with_env("ALPHAENGINE_BAKE_NAVMESH_CHECK")
                .with_cli("--bake-navmesh-check", core::settings_cli_style::presence)
                .with_help("  --bake-navmesh-check     check the --bake-navmesh file instead of writing it: an error "
                           "when it is out of date\n");
            diagnostics_section.add_text("bake_lighting", &diagnostics_settings::bake_lighting_directory)
                .with_env("ALPHAENGINE_BAKE_LIGHTING")
                .with_cli("--bake-lighting")
                .with_help("  --bake-lighting <dir>    bake the startup scene's lightmaps into dir under the content "
                           "root before the first frame, write them into its file, and exit\n");
            diagnostics_section
                .add_count("bake_lighting_resolution", &diagnostics_settings::bake_lighting_resolution, 16, 4096)
                .with_env("ALPHAENGINE_BAKE_LIGHTING_RESOLUTION")
                .with_cli("--bake-lighting-resolution")
                .with_help("  --bake-lighting-resolution <n>  texels across each baked lightmap (a power of two)\n");
            diagnostics_section
                .add_count("bake_lighting_samples", &diagnostics_settings::bake_lighting_samples, 1, 65536)
                .with_env("ALPHAENGINE_BAKE_LIGHTING_SAMPLES")
                .with_cli("--bake-lighting-samples")
                .with_help("  --bake-lighting-samples <n>  paths traced per lightmap texel\n");
            diagnostics_section
                .add_count("bake_lighting_seed", &diagnostics_settings::bake_lighting_seed, 0, 4'294'967'295u)
                .with_env("ALPHAENGINE_BAKE_LIGHTING_SEED")
                .with_cli("--bake-lighting-seed")
                .with_help("  --bake-lighting-seed <n> the bake's seed: the same seed bakes the same lightmaps\n");
            diagnostics_section.set_log_resolved(
                [](const diagnostics_settings& s)
                {
                    LOG_INF("Diagnostics settings: frames=%u%s fail_on_error=%s unattended=%s screenshot='%s' "
                            "(frame %u) stats_out='%s' trace_out='%s' bake_navmesh='%s'%s",
                            s.frame_limit,
                            s.frame_limit == 0 ? " (run forever)" : "",
                            core::on_off(s.fail_on_error),
                            core::on_off(s.unattended),
                            s.screenshot_path.c_str(),
                            s.screenshot_frame,
                            s.stats_path.c_str(),
                            s.trace_path.c_str(),
                            s.bake_navmesh_path.c_str(),
                            s.bake_navmesh_check ? " (check)" : "");
                });
        }

        void register_accessibility(core::settings_registry& registry, accessibility_settings& accessibility)
        {
            core::typed_section<accessibility_settings> section =
                core::add_typed_section(registry, "accessibility", accessibility);
            section.add_text("log", &accessibility_settings::log_path)
                .with_env("ALPHAENGINE_ACCESSIBILITY_LOG")
                .with_cli("--accessibility-log")
                .with_help("  --accessibility-log <file>\n"
                           "                           write what a screen reader would be told, frame by frame\n");
        }

        void register_time(core::settings_registry& registry, time_settings& time)
        {
            core::typed_section<time_settings> section = core::add_typed_section(registry, "time", time);
            section.add_number("scale", &time_settings::scale, 0.0f, static_cast<float>(core::time::max_time_scale))
                .with_env("ALPHAENGINE_TIME_SCALE")
                .with_cli("--time-scale")
                .with_help("  --time-scale <s>         game time scale: 1 real time (the default), 0 paused\n");
            section.add_number("frame_time", &time_settings::frame_time, 0.0f, 1.0f)
                .with_env("ALPHAENGINE_FRAME_TIME")
                .with_cli("--frame-time")
                .with_help("  --frame-time <seconds>   advance the clock by this much per frame, for reproducible "
                           "runs (0 = real time, the default)\n");
            section.add_number("max_delta", &time_settings::max_delta, 0.001f, 10.0f)
                .with_env("ALPHAENGINE_TIME_MAX_DELTA")
                .with_cli("--time-max-delta")
                .with_help("  --time-max-delta <s>     longest frame delta in seconds, after a stall (default "
                           "0.25)\n");
            section.set_log_resolved(
                [](const time_settings& s)
                {
                    LOG_INF("Time settings resolved: scale=%.3f%s frame_time=%.6f%s max_delta=%.3f s",
                            static_cast<double>(s.scale),
                            s.scale <= 0.0f ? " (paused)" : "",
                            static_cast<double>(s.frame_time),
                            s.frame_time <= 0.0f ? " (real time)" : "",
                            static_cast<double>(s.max_delta));
                });
        }

#if ALPHA_WITH_NETWORKING
        void register_networking(core::settings_registry& registry, network_settings& networking)
        {
            core::typed_section<network_settings> section = core::add_typed_section(registry, "networking", networking);
            section.add_text("key", &network_settings::key).with_env("ALPHAENGINE_NETWORK_KEY");
            section.add_count("timeout_seconds", &network_settings::timeout_seconds, 1u, 3600u);
            section.add_number("simulate_latency_ms", &network_settings::simulate_latency_ms, 0.0f, 10'000.0f)
                .with_cli("--net-latency")
                .with_help("  --net-latency <ms>        delay added to every packet each side sends\n");
            section.add_number("simulate_jitter_ms", &network_settings::simulate_jitter_ms, 0.0f, 10'000.0f)
                .with_cli("--net-jitter")
                .with_help("  --net-jitter <ms>         up to this much more or less delay per packet\n");
            section.add_number("simulate_loss_percent", &network_settings::simulate_loss_percent, 0.0f, 100.0f)
                .with_cli("--net-loss")
                .with_help("  --net-loss <percent>      share of the packets each side sends that are dropped\n");
            section
                .add_number("simulate_duplicate_percent", &network_settings::simulate_duplicate_percent, 0.0f, 100.0f)
                .with_cli("--net-duplicates")
                .with_help("  --net-duplicates <percent>\n"
                           "                           share of the packets each side sends that are sent twice\n");
            section.add_number("replication_rate_hz", &network_settings::replication_rate_hz, 1.0f, 120.0f);
            section.add_count(
                "replication_bytes_per_second", &network_settings::replication_bytes_per_second, 1000u, 1'000'000u);
        }
#endif

        void register_scripting(core::settings_registry& registry, scripting_settings& scripting)
        {
            core::typed_section<scripting_settings> section = core::add_typed_section(registry, "scripting", scripting);
            section.add_count("instruction_budget", &scripting_settings::instruction_budget, 0u, 4'000'000'000u)
                .with_env("ALPHAENGINE_SCRIPT_INSTRUCTION_BUDGET")
                .with_cli("--script-instruction-budget")
                .with_help("  --script-instruction-budget <n>\n"
                           "                           most Lua instructions one call into a script may run "
                           "(0 = no limit; default 10000000)\n");
            section.add_count("memory_limit_mb", &scripting_settings::memory_limit_mb, 0u, 65'536u)
                .with_env("ALPHAENGINE_SCRIPT_MEMORY_LIMIT_MB")
                .with_cli("--script-memory-limit")
                .with_help("  --script-memory-limit <MiB>\n"
                           "                           most memory the Lua state may hold (0 = no limit; "
                           "default 256)\n");
            section.add_count("debugger_port", &scripting_settings::debugger_port, 0u, 65'535u)
                .with_env("ALPHAENGINE_SCRIPT_DEBUGGER_PORT")
                .with_cli("--script-debugger-port")
                .with_help("  --script-debugger-port <port>\n"
                           "                           loopback port the script debugger (Debug Adapter Protocol) "
                           "listens on; tools builds only (0 = off; default 0)\n");
            section.add_flag("debugger_wait", &scripting_settings::debugger_wait)
                .with_env("ALPHAENGINE_SCRIPT_DEBUGGER_WAIT")
                .with_cli("--script-debugger-wait", core::settings_cli_style::presence)
                .with_help("  --script-debugger-wait     wait at start-up until an editor attaches to the script "
                           "debugger\n");
            section.add_flag("collect_after_load", &scripting_settings::collect_after_load)
                .with_env("ALPHAENGINE_SCRIPT_COLLECT_AFTER_LOAD")
                .with_cli("--script-collect-after-load")
                .with_help("  --script-collect-after-load <on|off>\n"
                           "                           collect the Lua state in full on the first frame after a "
                           "scene load (default on)\n");
            section.set_log_resolved(
                [](const scripting_settings& s)
                {
                    LOG_INF("Scripting settings resolved: instruction_budget=%u%s memory_limit=%u MiB%s "
                            "debugger_port=%u%s collect_after_load=%s",
                            s.instruction_budget,
                            s.instruction_budget == 0 ? " (no limit)" : "",
                            s.memory_limit_mb,
                            s.memory_limit_mb == 0 ? " (no limit)" : "",
                            s.debugger_port,
                            s.debugger_port == 0 ? " (off)" : (s.debugger_wait ? " (waits for an editor)" : ""),
                            s.collect_after_load ? "on" : "off");
                });
        }

        void register_animation(core::settings_registry& registry, animation::update_lod_settings& lod)
        {
            using animation::update_lod_settings;
            core::typed_section<update_lod_settings> section = core::add_typed_section(registry, "animation", lod);
            section.add_flag("update_lod", &update_lod_settings::enabled)
                .with_env("ALPHAENGINE_ANIMATION_UPDATE_LOD")
                .with_cli("--animation-update-lod")
                .with_help("  --animation-update-lod <on|off>\n"
                           "                           update animators less often with distance and while unseen "
                           "(default off)\n");
            section.add_number("lod_distance", &update_lod_settings::distance, 0.1f, 100'000.0f)
                .with_env("ALPHAENGINE_ANIMATION_LOD_DISTANCE")
                .with_cli("--animation-lod-distance")
                .with_help("  --animation-lod-distance <m>\n"
                           "                           distance up to which animators update every step; the "
                           "interval doubles at each doubling of it (default 10)\n");
            section
                .add_count("lod_max_interval", &update_lod_settings::max_interval, 1u, animation::max_update_interval)
                .with_env("ALPHAENGINE_ANIMATION_LOD_MAX_INTERVAL")
                .with_cli("--animation-lod-max-interval")
                .with_help("  --animation-lod-max-interval <n>\n"
                           "                           most steps between two updates of a seen animator "
                           "(default 8)\n");
            section
                .add_count("lod_offscreen_interval",
                           &update_lod_settings::offscreen_interval,
                           1u,
                           animation::max_update_interval)
                .with_env("ALPHAENGINE_ANIMATION_LOD_OFFSCREEN_INTERVAL")
                .with_cli("--animation-lod-offscreen-interval")
                .with_help("  --animation-lod-offscreen-interval <n>\n"
                           "                           steps between two updates of an unseen animator (default 8)\n");
            section.set_log_resolved(
                [](const update_lod_settings& s)
                {
                    LOG_INF("Animation settings resolved: update_lod=%s lod_distance=%.2f m lod_max_interval=%u "
                            "lod_offscreen_interval=%u",
                            s.enabled ? "on" : "off",
                            static_cast<double>(s.distance),
                            s.max_interval,
                            s.offscreen_interval);
                });
        }

        void register_modules(core::settings_registry& registry, module_settings& modules)
        {
            core::typed_section<module_settings> section = core::add_typed_section(registry, "modules", modules);
            section.add_flag("hot_reload", &module_settings::hot_reload)
                .with_env("ALPHAENGINE_MODULE_HOT_RELOAD")
                .with_cli("--module-hot-reload")
                .with_help("  --module-hot-reload <on|off>\n"
                           "                           reload a game module library when it is rebuilt; tools builds "
                           "only (default on)\n");
            section.add_text("reload_key", &module_settings::reload_key)
                .with_env("ALPHAENGINE_MODULE_RELOAD_KEY")
                .with_cli("--module-reload-key")
                .with_help("  --module-reload-key <key>  key that reloads every game module library, by its binding "
                           "name; tools builds only (empty = none; default f5)\n");
        }

        void register_localization(core::settings_registry& registry, localization_settings& localization)
        {
            core::typed_section<localization_settings> section =
                core::add_typed_section(registry, "localization", localization);
            section.add_text("locale", &localization_settings::locale)
                .with_env("ALPHAENGINE_LOCALE")
                .with_cli("--locale")
                .with_help("  --locale <tag>           locale whose text the game shows, e.g. de or pt-BR (empty = the "
                           "default locale)\n");
            section.add_text("default_locale", &localization_settings::default_locale)
                .with_env("ALPHAENGINE_DEFAULT_LOCALE")
                .with_cli("--default-locale")
                .with_help("  --default-locale <tag>   locale whose text stands in for a key the shown locale lacks "
                           "(default en)\n");
            section.set_log_resolved(
                [](const localization_settings& s)
                {
                    LOG_INF("Localization settings: locale='%s' default_locale='%s'",
                            s.locale.empty() ? "(the default)" : s.locale.c_str(),
                            s.default_locale.c_str());
                });
        }

#if ALPHA_WITH_AUDIO
        void register_audio_middleware(core::settings_registry& registry, audio_middleware_settings& middleware)
        {
            core::typed_section<audio_middleware_settings> section =
                core::add_typed_section(registry, "audio_middleware", middleware);
            section.add_text("name", &audio_middleware_settings::name)
                .with_env("ALPHAENGINE_AUDIO_MIDDLEWARE")
                .with_cli("--audio-middleware")
                .with_help("  --audio-middleware <name> audio middleware a plugin offers to play through, e.g. "
                           "fmod (empty = the engine's mixer)\n");
            section.set_log_resolved(
                [](const audio_middleware_settings& s)
                { LOG_INF("Audio middleware: %s", s.name.empty() ? "none (the engine's mixer)" : s.name.c_str()); });
        }
#endif

        constexpr const char k_post_processing_header[] =
            "Post-processing options (settings.json \"post\" section; each key is also the\n"
            "ALPHAENGINE_<KEY> variable, e.g. --bloom-threshold, post.bloom_threshold and\n"
            "ALPHAENGINE_BLOOM_THRESHOLD):\n";
    } // namespace

    void register_engine_settings(core::settings_registry& registry, engine_settings& out)
    {
        platform::register_settings(registry, out.window);
        rendering_engine::register_settings(registry, out.graphics, out.camera, out.shadows);
        rendering_engine::register_streaming_settings(registry, out.streaming);
        rendering_engine::register_ui_settings(registry, out.ui);
        rendering_engine::register_virtual_texturing_settings(registry, out.virtual_texturing);
        core::register_settings(registry, out.input);
#if ALPHA_WITH_AUDIO
        core::register_settings(registry, out.audio);
        register_audio_middleware(registry, out.audio_middleware);
#endif
        register_content_and_diagnostics(registry, out.content, out.diagnostics);
        register_accessibility(registry, out.accessibility);
        register_time(registry, out.time);
        register_scripting(registry, out.scripting);
#if ALPHA_WITH_NETWORKING
        register_networking(registry, out.networking);
#endif
        register_animation(registry, out.animation);
        register_modules(registry, out.modules);
        register_localization(registry, out.localization);
        gameplay::register_settings(registry, out.gameplay);
#if ALPHA_WITH_PHYSICS
        physics::register_settings(registry, out.physics);
        navigation::register_settings(registry, out.navigation);
#endif
        // Registered last: post-processing's many options print as their own trailing --help block, after
        // every other section, matching the historical command-line layout (see register_post_settings).
        rendering_engine::register_post_settings(registry, out.post);
    }

#if ALPHA_WITH_AUDIO
    bool save_audio_settings(engine_settings& settings, const core::audio& mixer)
    {
        settings.audio = core::capture_settings(mixer);
        std::string error;
        if (!core::write_settings_section(settings.settings_file, "audio", core::to_json(settings.audio), &error))
        {
            LOG_WRN("settings: could not save the audio settings: %s", error.c_str());
            return false;
        }
        LOG_INF("settings: saved the audio settings to %s", core::os::path_to_utf8(settings.settings_file).c_str());
        return true;
    }
#endif

    std::filesystem::path input_bindings_file()
    {
        const std::filesystem::path preferences = platform::pref_path("AlphaEngine", "AlphaEngine");
        return preferences.empty() ? std::filesystem::path{} : preferences / "input_bindings.json";
    }

    std::string settings_help_text(const core::settings_registry& registry, std::string_view leading_options)
    {
        std::string text = core::settings_help_preamble();
        text += leading_options;
        text += registry.help_lines_for("window");
        text += registry.help_lines_for("graphics");
        text += registry.help_lines_for("shadows");
        text += registry.help_lines_for("streaming");
        text += registry.help_lines_for("ui");
        text += registry.help_lines_for("input");
        text += registry.help_lines_for("audio");
        text += registry.help_lines_for("audio_middleware");
        text += registry.help_lines_for("content");
        text += registry.help_lines_for("diagnostics");
        text += registry.help_lines_for("time");
        text += registry.help_lines_for("scripting");
        text += registry.help_lines_for("networking");
        text += registry.help_lines_for("animation");
        text += registry.help_lines_for("modules");
        text += registry.help_lines_for("localization");
        text += registry.help_lines_for("gameplay");
        text += core::settings_meta_options_help();
        text += "\n";
        text += k_post_processing_header;
        text += registry.help_lines_for("post");
        text += core::settings_help_epilogue();
        return text;
    }
} // namespace runtime
