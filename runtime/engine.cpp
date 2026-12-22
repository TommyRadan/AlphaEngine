// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/engine.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/content_chunks.hpp>
#include <assets/derived_data_cache.hpp>
#include <assets/engine_content.hpp>
#include <core/event_engine.hpp>
#include <core/guid.hpp>
#include <core/input.hpp>
#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/settings.hpp>
#include <core/time.hpp>
#include <core/vfs/archive.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/vfs.hpp>
#include <platform/platform.hpp>
#include <platform/window.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/surface.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <runtime/accessibility_bridge.hpp>
#include <runtime/ai/ai_recorder.hpp>
#include <runtime/ai/env_query.hpp>
#include <runtime/ai/smart_objects.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/particle_component.hpp>
#include <runtime/components/sequence_player_component.hpp>
#include <runtime/components/state_tree_component.hpp>
#include <runtime/components/time_of_day_component.hpp>
#include <runtime/content_chunks.hpp>
#include <runtime/crowd/crowd_world.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/frame_capture.hpp>
#include <runtime/gameplay/game_framework.hpp>
#include <runtime/gameplay/player_controller.hpp>
#include <runtime/lighting_bake.hpp>
#include <runtime/localization.hpp>
#include <runtime/reflection.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/save_game.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/shader_binary_cache.hpp>
#include <runtime/tool.hpp>
#include <runtime/ui_pointer.hpp>
#include <runtime/ui_reload.hpp>
#include <runtime/ui_screens.hpp>
#include <runtime/wind.hpp>
#include <runtime/world_streaming.hpp>

#if defined(__EMSCRIPTEN__)
#include <platform/web_content.hpp>
#endif

#if ALPHA_WITH_AUDIO
#include <core/audio/audio.hpp>
#include <core/audio/audio_settings.hpp>
#include <platform/audio_device.hpp>
#include <runtime/audio_middleware.hpp>
#include <runtime/components/audio_event_component.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_propagation.hpp>
#include <runtime/components/audio_reverb_zone_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/dialogue.hpp>
#include <runtime/lip_sync.hpp>
#include <runtime/music_player.hpp>
#include <runtime/sound_player.hpp>
#endif
#if ALPHA_WITH_PHYSICS
#include <assets/navmesh_data.hpp>
#include <runtime/ai/perception.hpp>
#include <runtime/components/ragdoll_component.hpp>
#include <runtime/debris_pool.hpp>
#include <runtime/navigation/navigation_world.hpp>
#include <runtime/physics/physics_settings.hpp>
#include <runtime/physics/physics_world.hpp>
#endif
#if ALPHA_WITH_AUDIO && ALPHA_WITH_PHYSICS
#include <runtime/components/audio_occlusion.hpp>
#endif
#if ALPHA_WITH_SCRIPTING
#include <runtime/scripting/script_game_rules.hpp>
#include <runtime/scripting/script_host.hpp>
#endif
#if ALPHA_WITH_NETWORKING
#include <runtime/networking.hpp>
#endif

namespace runtime
{
    namespace
    {
        // Whether an engine is live: set by the constructor, cleared by the
        // destructor. Only ever read by the constructor, which refuses a
        // second instance (see engine); nothing reaches the engine through it.
        bool g_engine_live = false;

        rendering_engine::gpu::backend_type to_backend_type(rendering_engine::graphics_backend b)
        {
            switch (b)
            {
            case rendering_engine::graphics_backend::vulkan:
                return rendering_engine::gpu::backend_type::vulkan;
            case rendering_engine::graphics_backend::d3d12:
                return rendering_engine::gpu::backend_type::d3d12;
            case rendering_engine::graphics_backend::metal:
                return rendering_engine::gpu::backend_type::metal;
            case rendering_engine::graphics_backend::webgpu:
                return rendering_engine::gpu::backend_type::webgpu;
            case rendering_engine::graphics_backend::null:
                return rendering_engine::gpu::backend_type::null;
            }
            throw std::logic_error{"to_backend_type: unknown graphics_backend"};
        }

        // The backend the engine brings up for the configured one: a backend
        // this build has no implementation of (Direct3D 12 off Windows,
        // Metal off Apple platforms, or one its feature options leave out)
        // falls back to the build's default backend, which it always has.
        // The settings then name the backend that runs, so the window, the
        // editor and the settings panel agree with the device.
        rendering_engine::gpu::backend_type resolve_backend(rendering_engine::graphics_settings& graphics)
        {
            const rendering_engine::gpu::backend_type wanted = to_backend_type(graphics.backend);
            if (rendering_engine::gpu::backend_available(wanted))
            {
                return wanted;
            }
            LOG_WRN("graphics backend '%s' is not available in this build; using %s",
                    rendering_engine::graphics_backend_name(graphics.backend),
                    rendering_engine::graphics_backend_name(rendering_engine::default_graphics_backend));
            graphics.backend = rendering_engine::default_graphics_backend;
            return to_backend_type(rendering_engine::default_graphics_backend);
        }

        rendering_engine::gpu::device_options device_options_for(const rendering_engine::graphics_settings& graphics)
        {
            rendering_engine::gpu::device_options options{};
            options.software_adapter = graphics.adapter == rendering_engine::d3d12_adapter::warp;
            switch (graphics.webgpu_device_limits)
            {
            case rendering_engine::webgpu_limits::adapter:
                options.webgpu_limits = rendering_engine::gpu::webgpu_tier::adapter;
                break;
            case rendering_engine::webgpu_limits::desktop:
                options.webgpu_limits = rendering_engine::gpu::webgpu_tier::desktop;
                break;
            case rendering_engine::webgpu_limits::core:
                options.webgpu_limits = rendering_engine::gpu::webgpu_tier::core;
                break;
            }
            options.debug_layer = graphics.debug_layer;
            return options;
        }

        // The window as the GPU device sees it: its native handle and the
        // platform's Vulkan surface factory, the drawable's pixel size (the
        // logical settings size while the window cannot report one) and the
        // vsync preference.
        rendering_engine::gpu::surface_desc surface_for(const platform::window& window, const engine_settings& settings)
        {
            rendering_engine::gpu::surface_desc surface{};
            surface.native_window = window.sdl_window();
            surface.native_handle = window.native_handle();
            surface.native_display = window.native_display();
            surface.native_window_id = window.native_window_id();
            surface.native_instance = window.native_instance();
            surface.create_vulkan_surface = &platform::window::create_vulkan_surface;
            surface.destroy_vulkan_surface = &platform::window::destroy_vulkan_surface;
            surface.create_metal_view = &platform::window::create_metal_view;
            surface.metal_layer = &platform::window::metal_layer;
            surface.destroy_metal_view = &platform::window::destroy_metal_view;
            surface.vulkan_instance_extensions = window.vulkan_instance_extensions();
            const platform::window_extent drawable = window.pixel_size();
            surface.width = drawable.width;
            surface.height = drawable.height;
            if (surface.width == 0 || surface.height == 0)
            {
                surface.width = settings.window.width;
                surface.height = settings.window.height;
            }
            surface.vsync = settings.window.vsync;
            return surface;
        }

        // The window system's report of the display's HDR state, as the GPU
        // device takes it.
        rendering_engine::gpu::display_hdr_state display_hdr_state_of(const platform::window& window)
        {
            const platform::window_hdr_state hdr = window.hdr_state();
            rendering_engine::gpu::display_hdr_state state;
            state.enabled = hdr.enabled;
            state.sdr_white_nits = hdr.sdr_white_nits;
            state.headroom = hdr.headroom;
            return state;
        }

        // The Vulkan loader does not look beside the executable for
        // explicit-layer JSON manifests by default. CI ships the validation
        // layer alongside AlphaEngine.exe (the Windows build job in ci.yml);
        // pointing VK_LAYER_PATH at the executable directory before the GPU
        // device creates its instance lets the loader discover
        // VkLayer_khronos_validation.json there. Skipped when VK_LAYER_PATH
        // is already set, so a user's own SDK install wins.
        void publish_bundled_layer_path()
        {
            if (core::os::environment_variable("VK_LAYER_PATH").has_value())
            {
                return;
            }
            // Without a trailing separator, so the loader's path
            // concatenation produces a well-formed lookup.
            const std::filesystem::path base_path = platform::base_path();
            if (base_path.empty() || !core::os::file_exists(base_path / "VkLayer_khronos_validation.json"))
            {
                return;
            }
            const std::string layer_path = core::os::path_to_utf8(base_path);
            platform::set_environment_variable("VK_LAYER_PATH", layer_path.c_str());
            LOG_INF("Published VK_LAYER_PATH=%s for bundled validation layer", layer_path.c_str());
        }

        // Runs @p fn(node&, C&) on every C the latest walk of each loaded
        // scene reached, scene by scene, in walk order.
        template<typename C, typename Fn>
        void each_visited(scene_manager& scenes, Fn fn)
        {
            for (std::size_t index = 0; index < scenes.scene_count(); ++index)
            {
                scenes.scene_at(index).each_visited<C>(fn);
            }
        }

        // Logs what the type registry holds once every registration has run:
        // the engine's built-in types and those of the game modules linked
        // into this executable.
        void log_registered_types()
        {
            const char* const category_names[] = {"components", "behaviours", "objects"};
            std::size_t counts[3] = {};
            std::string names[3];
            for (const type_info* type : default_type_registry().types())
            {
                const auto category = static_cast<std::size_t>(type->category);
                ++counts[category];
                names[category] += names[category].empty() ? type->name : ", " + type->name;
            }
            LOG_INF("Type registry: %zu %s, %zu %s, %zu %s",
                    counts[0],
                    category_names[0],
                    counts[1],
                    category_names[1],
                    counts[2],
                    category_names[2]);
            for (std::size_t category = 0; category < 3; ++category)
            {
                LOG_DBG("Type registry %s: %s", category_names[category], names[category].c_str());
            }
        }

        // The directory of the save game slots of the project @p project.
        std::filesystem::path save_directory(const std::filesystem::path& preferences, std::string_view project)
        {
            // One directory per game, since every game shares the engine's
            // preference directory; named after the project, kept to the
            // characters every file system takes.
            std::string name;
            for (const char c : project)
            {
                const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                                   c == '_' || c == '-' || c == '.';
                name += plain ? c : '_';
            }
            if (name.empty() || name.find_first_not_of('.') == std::string::npos)
            {
                name = "game";
            }
            const std::filesystem::path root = preferences.empty() ? platform::base_path() : preferences;
            return root / "saves" / core::os::utf8_path(name);
        }

#if ALPHA_WITH_PHYSICS
        // The cells of the streamed world @p navigation's source scene
        // belongs to, each with its scenes while it is loaded; none when the
        // source is no world's.
        std::vector<navigation::streamed_cell>
        streamed_cells(const world_streamer& world, scene_manager& scenes, const navigation::world& navigation)
        {
            std::vector<navigation::streamed_cell> cells;
            const scene* source = navigation.source();
            const assets::world_layout* layout = world.layout();
            if (source == nullptr || layout == nullptr || !world.owns(*source))
            {
                return cells;
            }
            const std::span<const cell_status> states = world.cells();
            cells.reserve(layout->cells.size());
            for (std::size_t index = 0; index < layout->cells.size(); ++index)
            {
                const assets::world_cell& cell = layout->cells[index];
                navigation::streamed_cell& made = cells.emplace_back();
                made.name = cell.name;
                made.min = cell.min;
                made.max = cell.max;
                const cell_state state = index < states.size() ? states[index].state : cell_state::unloaded;
                made.loaded = state == cell_state::loaded || state == cell_state::activated;
                if (!made.loaded)
                {
                    continue;
                }
                if (scene* own = scenes.find(world_streamer::scene_name(cell)))
                {
                    made.scenes.push_back(own);
                }
                for (const assets::world_cell_part& part : cell.parts)
                {
                    if (scene* layered = scenes.find(world_streamer::part_scene_name(cell, part.layers)))
                    {
                        made.scenes.push_back(layered);
                    }
                }
            }
            return cells;
        }
#endif
    } // namespace

    engine::engine(engine_settings values)
    {
        if (g_engine_live)
        {
            LOG_FTL("engine: another instance is already live");
            throw std::logic_error{"engine: another instance is already live"};
        }
        g_engine_live = true;
        m_tools = std::make_unique<runtime::tool_host>();
        // Before the workers start, so the main thread's timeline is the
        // profiler's first.
        PROFILE_THREAD("main");

        // Construction order mirrors the declaration order in the header.
        // The settings arrive resolved (defaults, file, environment, command
        // line — see core::load_settings), so every subsystem below reads a
        // final value.
        settings = std::make_unique<engine_settings>(std::move(values));
        time = std::make_unique<core::time>();
        time->set_time_scale(static_cast<double>(settings->time.scale));
        time->set_fixed_frame_time(static_cast<double>(settings->time.frame_time));
        time->set_max_delta_time(static_cast<double>(settings->time.max_delta));
        // The frame's schedule; the engine adds its own systems in init(),
        // once every subsystem they run is up.
        systems = std::make_unique<runtime::scheduler>(*time);
        // The worker pool has no dependencies and is brought up early so any
        // subsystem can hand it work during init or per frame. Its threads
        // idle until the first job is dispatched.
        jobs = std::make_unique<core::job_pool>();
        // The I/O thread reads through the process-wide VFS; it waits for
        // its first request, so it is up before anything that reads.
        io = std::make_unique<core::async_io>(core::default_vfs());
        events = std::make_unique<core::event_bus>();
        const rendering_engine::gpu::backend_type backend = resolve_backend(settings->graphics);
        m_headless = backend == rendering_engine::gpu::backend_type::null;
#if ALPHA_WITH_AUDIO
        // The mixer plays and decodes through the platform's audio device;
        // a headless engine opens none, and its mixer decodes but plays
        // nothing.
        std::unique_ptr<core::audio_output> audio_output;
        if (!m_headless)
        {
            audio_output = platform::make_audio_output();
        }
        audio = std::make_unique<core::audio>(std::move(audio_output), std::make_unique<platform::sdl_audio_decoder>());
        // A container or a clip it names may be referenced by its asset's
        // GUID, which the asset database, once scanned, maps to its path.
        sounds = std::make_unique<sound_player>(*audio,
                                                [this](const std::string& reference) -> std::string
                                                {
                                                    if (asset_database != nullptr)
                                                    {
                                                        if (const std::optional<core::guid> id =
                                                                core::guid::parse(reference))
                                                        {
                                                            return asset_database->path_of(*id).value_or(std::string{});
                                                        }
                                                    }
                                                    return reference;
                                                });
        music = std::make_unique<music_player>(*audio,
                                               events.get(),
                                               [this](const std::string& reference) -> std::string
                                               {
                                                   if (asset_database != nullptr)
                                                   {
                                                       if (const std::optional<core::guid> id =
                                                               core::guid::parse(reference))
                                                       {
                                                           return asset_database->path_of(*id).value_or(std::string{});
                                                       }
                                                   }
                                                   return reference;
                                               });
#endif
        // Maps physical input to actions and axes from the same raw events the window will emit once it starts
        // pumping OS events; it only needs the bus, so it can be constructed here, ahead of the window.
        input = std::make_unique<core::input>();
        window = std::make_unique<platform::window>();
        gpu = rendering_engine::gpu::create_device(backend, device_options_for(settings->graphics));
        // Vulkan presents through a Vulkan surface and Metal through the
        // CAMetalLayer of a Metal view; any other backend presents to the
        // window's native handle.
        settings->window.vulkan_surface = backend == rendering_engine::gpu::backend_type::vulkan;
        settings->window.metal_view = backend == rendering_engine::gpu::backend_type::metal;
#if defined(__APPLE__)
        // WebGPU on Apple platforms presents through Dawn's Metal backend, to
        // the same layer.
        settings->window.metal_view =
            settings->window.metal_view || backend == rendering_engine::gpu::backend_type::webgpu;
#endif
        // The asset cache hands out GPU-resource-backed handles, so it is
        // constructed after the device; its loaders are only usable once the
        // device is brought up in init().
        assets = std::make_unique<rendering_engine::asset_cache>();
        // Asynchronous loads decode on the worker pool; the pool outlives the
        // cache (it is destroyed after it, below), and the cache waits for
        // its in-flight decodes before it goes.
        assets->set_jobs(jobs.get());
        // ...after reading their files on the I/O thread, which outlives the
        // cache too.
        assets->set_io(io.get());
        // Cooked textures stream within the configured budget once the
        // cache is initialised on the device.
        assets->set_streaming(settings->streaming);
        // Virtual textures stream their pages on the same thread.
        assets->set_virtual_texturing(settings->virtual_texturing);
#if ALPHA_WITH_AUDIO
        // Long clips stream from disk on the I/O thread too.
        audio->set_io(io.get());
        // A clip asked for by its source path reads the file the cook wrote
        // for it, in whatever format its import settings chose.
        audio->set_path_resolver(
            [this](const std::filesystem::path& path) -> std::filesystem::path
            {
                if (asset_database == nullptr || path.is_absolute())
                {
                    return {};
                }
                const std::optional<std::string> cooked =
                    asset_database->cooked_path_of(core::os::generic_path_to_utf8(path.lexically_normal()));
                return cooked.has_value() ? core::os::utf8_path(*cooked) : std::filesystem::path{};
            });
        // An audio asset's meta says whether it is an ambisonic sound field
        // (`"ambisonic": true` in its import settings), which keeps its four channels.
        audio->set_clip_settings_resolver(
            [this](const std::filesystem::path& path)
            {
                core::audio_clip_settings settings;
                if (asset_database == nullptr || path.is_absolute())
                {
                    return settings;
                }
                const assets::asset_record* record =
                    asset_database->find(core::os::generic_path_to_utf8(path.lexically_normal()));
                if (record != nullptr && record->settings.is_object())
                {
                    const auto found = record->settings.find("ambisonic");
                    settings.ambisonic = found != record->settings.end() && found->is_boolean() && found->get<bool>();
                }
                return settings;
            });
#endif
        // The built-in materials inside @c renderer are deferred
        // until init() because they build shader modules and pipelines
        // on the device, which needs the window to be live first.
        renderer = std::make_unique<rendering_engine::renderer>();
#if ALPHA_WITH_PHYSICS
        physics = std::make_unique<runtime::physics::world>();
        navigation = std::make_unique<runtime::navigation::world>();
        perception = std::make_unique<runtime::ai::perception_world>();
        debris = std::make_unique<runtime::debris_pool>();
#endif
        queries = std::make_unique<runtime::ai::query_system>();
        smart_objects = std::make_unique<runtime::ai::smart_objects>();
        smart_objects->set_event_bus(events.get());
        crowds = std::make_unique<runtime::crowd::crowd_world>();
        crowds->set_services(&m_services);
#if ALPHAENGINE_TOOLS
        ai_recorder = std::make_unique<runtime::ai::ai_recorder>();
#endif
#if ALPHA_WITH_SCRIPTING
        scripts = std::make_unique<runtime::script_host>();
#endif
#if ALPHA_WITH_NETWORKING
        network = std::make_unique<runtime::network_hub>();
#endif
        // Every scene the manager creates feeds this renderer's world: its
        // render_world member exists from construction (renderer::init has
        // not built the passes yet, but the world holds no GPU resource),
        // so components can attach to it before the engine finishes
        // starting up.
        m_services = engine_services{.settings = settings.get(),
                                     .time = time.get(),
                                     .systems = systems.get(),
                                     .jobs = jobs.get(),
                                     .io = io.get(),
                                     .events = events.get(),
                                     .input = input.get(),
                                     .window = window.get(),
                                     .gpu = gpu.get(),
                                     .assets = assets.get(),
                                     .renderer = renderer.get(),
                                     .queries = queries.get(),
                                     .smart_objects = smart_objects.get(),
                                     .crowds = crowds.get(),
                                     .scenes = nullptr};
        // The subsystems of the optional features, null in a build without
        // them.
#if ALPHA_WITH_AUDIO
        m_services.audio = audio.get();
        m_services.sounds = sounds.get();
        m_services.music = music.get();
#endif
#if ALPHAENGINE_TOOLS
        m_services.ai_recorder = ai_recorder.get();
#endif
#if ALPHA_WITH_PHYSICS
        m_services.physics = physics.get();
        m_services.navigation = navigation.get();
        m_services.perception = perception.get();
        m_services.debris = debris.get();
#endif
#if ALPHA_WITH_SCRIPTING
        m_services.scripts = scripts.get();
#endif
#if ALPHA_WITH_NETWORKING
        m_services.network = network.get();
#endif
        scenes = std::make_unique<runtime::scene_manager>(renderer->world(), &m_services);
        m_services.scenes = scenes.get();
        smart_objects->set_scenes(scenes.get());
        saves = std::make_unique<runtime::save_games>();
        m_services.saves = saves.get();
        localization = std::make_unique<runtime::localization>();
        content = std::make_unique<runtime::content_chunks>();
        localization->set_event_bus(events.get());
        localization->set_scenes(scenes.get());
        m_services.localization = localization.get();
        m_services.content = content.get();
#if ALPHA_WITH_AUDIO
        // A line's audio is there when the asset database lists it (cooked
        // content too, where the cooked file stands in for it) or the VFS
        // holds it.
        dialogue = std::make_unique<runtime::dialogue_system>(
            audio.get(),
            events.get(),
            localization.get(),
            [this](const std::string& path)
            {
                return (asset_database != nullptr && asset_database->guid_of(path).has_value()) ||
                       core::default_vfs().exists(core::os::utf8_path(path));
            });
        m_services.dialogue = dialogue.get();
        // The speakers' faces move with the lines the dialogue plays.
        lip_sync = std::make_unique<runtime::lip_sync_system>(audio.get(), events.get());
#endif
        ui_pointer = std::make_unique<runtime::ui_pointer>();
        m_services.ui_pointer = ui_pointer.get();
        ui_screens = std::make_unique<runtime::ui_screens>();
        m_services.ui_screens = ui_screens.get();
        accessibility = std::make_unique<runtime::accessibility_service>();
        m_services.accessibility = accessibility.get();
        wind = std::make_unique<runtime::wind_system>();
        m_services.wind = wind.get();
        world = std::make_unique<runtime::world_streamer>(*scenes, *io, *jobs);
        m_services.world = world.get();
        gameplay = std::make_unique<runtime::gameplay::game_framework>();
        m_services.gameplay = gameplay.get();
#if ALPHA_WITH_SCRIPTING
        // A mode node whose rules are a script runs them through the Lua state.
        gameplay->set_script_rules([this](node& mode_node)
                                   { return scripting::make_script_rules(m_services, mode_node); });
#endif
    }

    engine::~engine()
    {
        // Tear down in reverse construction order, then let another engine
        // be constructed. The tools sit on top of every subsystem, so they
        // go first.
        m_tools.reset();
        m_tool_context.reset();
        gameplay.reset();
        world.reset();
        m_services.wind = nullptr;
        wind.reset();
        m_services.accessibility = nullptr;
        accessibility.reset();
        m_services.ui_screens = nullptr;
        ui_screens.reset();
        m_services.ui_pointer = nullptr;
        ui_pointer.reset();
#if ALPHA_WITH_AUDIO
        lip_sync.reset();
        // The dialogue reads the localization's text.
        m_services.dialogue = nullptr;
        dialogue.reset();
#endif
        localization.reset();
        saves.reset();
        scenes.reset();
        // The queries' callbacks may hold Lua functions, released before the
        // state closes.
        queries.reset();
        smart_objects.reset();
        crowds.reset();
#if ALPHA_WITH_SCRIPTING
        scripts.reset();
#endif
#if ALPHA_WITH_PHYSICS
        debris.reset();
        perception.reset();
        navigation.reset();
        physics.reset();
#endif
        renderer.reset();
        // Destroyed after its consumers (renderer / scenes) so their handles
        // are already released, and before the gpu device so any asset still
        // alive can free its GPU resource against a live device.
        assets.reset();
        gpu.reset();
        window.reset();
        // Reverse of construction order: input was made after audio, so it goes first here.
        input.reset();
#if ALPHA_WITH_AUDIO
        // The players stop their voices in the mixer as they go.
        music.reset();
        sounds.reset();
        audio_middleware.reset();
        audio.reset();
#endif
        m_quit_subscription.reset();
        m_window_hdr_subscription.reset();
        m_ai_recorder_subscription.reset();
        events.reset();
        // Cancels the reads it has not started and joins the I/O thread; a
        // completion it runs may hand work to the pool, which is still up.
        io.reset();
        // Joins the worker threads. Every per-frame job is forked and joined
        // within tick(), so nothing is in flight by the time we get here.
        jobs.reset();
        systems.reset();
        time.reset();
        settings.reset();
        g_engine_live = false;
    }

    void engine::init()
    {
        events->init();
        // No renderer/VFS dependency: opens (or gracefully declines) the
        // playback device up front so a module's on_engine_start can play a
        // sound immediately.
#if ALPHA_WITH_AUDIO
        // An audio middleware plays in place of the mixer, which then opens
        // no device; it comes up below, once the content it reads its banks
        // from is mounted.
        // The speakers first, so the device opens with their channels.
        audio->set_speakers(settings->audio.speakers);
        if (audio_middleware == nullptr)
        {
            audio->init();
        }
        // The bus volumes the settings hold (audio.<bus>_volume).
        core::apply_settings(*audio, settings->audio);
#endif
        // Subscribes to the raw input events the window will start emitting once it is up, and picks up any
        // `input.bindings` rebind from settings ahead of the game modules' bind_action / bind_axis calls, which run
        // once the engine is up.
        input->init(*events, settings->input);
        // The per-user rebinds a player saved at runtime (core::input::save_user_bindings), read back the same
        // way before any bind_action / bind_axis call so they land on top of the compiled and settings.json
        // defaults as each name is registered.
        if (const std::filesystem::path bindings = input_bindings_file(); !bindings.empty())
        {
            input->load_user_bindings(bindings);
        }

        // Mount the engine's own content first, read-only and under the
        // engine:/ prefix, so the game's content root above it can override
        // any of its files by path (engine/<path>).
        const std::filesystem::path engine_content_root = settings->content.engine_root.empty()
                                                              ? assets::find_engine_content(platform::base_path())
                                                              : core::os::utf8_path(settings->content.engine_root);
        if (engine_content_root.empty())
        {
            LOG_WRN("Engine content: no engine_content directory beside the executable or in the engine's source "
                    "tree; engine:/ paths are read only from the content root");
        }
        else
        {
            LOG_INF("Engine content: %s", core::os::path_to_utf8(engine_content_root).c_str());
            core::default_vfs().mount_directory(engine_content_root, assets::engine_content_prefix, false);
        }
        // The plugins' content the same way, each under its plugin's name.
        for (const auto& [name, root] : m_plugin_content)
        {
            LOG_INF("Plugin content: %s:/ from %s", name.c_str(), core::os::path_to_utf8(root).c_str());
            core::default_vfs().mount_directory(root, name, false);
        }

        // Mount the content root before anything loads a file: the configured
        // directory (the project's, unless the user's settings name another),
        // else the content directory beside the executable. A root that is a
        // file is cooked content packed into an archive.
        const std::filesystem::path content_root = settings->content.root.empty()
                                                       ? platform::base_path() / "content"
                                                       : core::os::utf8_path(settings->content.root);
        LOG_INF("Content root: %s", core::os::path_to_utf8(content_root).c_str());
        std::error_code root_kind;
        bool archived = std::filesystem::is_regular_file(content_root, root_kind);
        std::shared_ptr<core::archive_mount> content_archive;
        if (archived)
        {
            content_archive = std::make_shared<core::archive_mount>(content_root);
            core::default_vfs().mount(content_archive);
        }
#if defined(__EMSCRIPTEN__)
        // The web build's archive is no local file: the page serves it beside
        // itself, read by range over HTTP (platform/web_content.hpp), at the
        // path the preloaded project names it by under the page's directory.
        else if (content_root.extension() == core::archive_extension)
        {
            archived = true;
            content_archive = std::make_shared<core::archive_mount>(
                platform::http_byte_source(core::os::generic_path_to_utf8(content_root.relative_path())));
            core::default_vfs().mount(content_archive);
        }
#endif
        else
        {
            core::default_vfs().mount_directory(content_root);
        }
        // The content patches beside a cooked root, above it, in version order (runtime/content_chunks.hpp).
        std::error_code manifest_kind;
        const bool cooked_root =
            archived || std::filesystem::is_regular_file(
                            content_root / std::filesystem::path{assets::asset_manifest_name}, manifest_kind);
        content->patch_base(content_root, project().content_version, !cooked_root, core::default_vfs());
        // Give every asset under the root its GUID. Tools builds write the
        // meta files a scan creates or moves; a shipped build reads them, as
        // its content root may not be writable.
#if defined(ALPHAENGINE_TOOLS)
        constexpr bool write_meta_files = true;
#else
        constexpr bool write_meta_files = false;
#endif
        asset_database = std::make_unique<assets::asset_database>(content_root, write_meta_files);
        if (content->top_base_patch().has_value())
        {
            asset_database->set_manifest_source(content_root, *content->top_base_patch());
        }
        // An archive's manifest is read through its mount, as every other
        // file of it is, unless a content patch's replaces it.
        asset_database->set_root_mount(content_archive);
        // The engine's content is listed under engine:/ beside the game's;
        // its meta files ship with the engine and are never written here.
        if (!engine_content_root.empty())
        {
            asset_database->add_root(std::string{assets::engine_content_prefix}, engine_content_root, false);
        }
        for (const auto& [name, root] : m_plugin_content)
        {
            asset_database->add_root(name, root, false);
        }
        asset_database->scan();
        m_services.asset_database = asset_database.get();
        // The project's chunks installed beside the content root, mounted above it and listed with it, before
        // anything reads an asset.
        if (!project().chunks.empty())
        {
            std::string error;
            const std::optional<std::vector<assets::content_chunk>> chunks =
                assets::parse_content_chunks(nlohmann::json::parse(project().chunks, nullptr, false), error);
            if (chunks.has_value())
            {
                content->configure(*chunks,
                                   content_root,
                                   !asset_database->cooked(),
                                   &core::default_vfs(),
                                   asset_database.get(),
                                   events.get());
                content->mount_installed();
            }
            else
            {
                LOG_ERR("content: the project's chunks do not read: %s", error.c_str());
            }
        }
#if defined(ALPHAENGINE_TOOLS)
        // A tools build compiles its shaders at run time over cooked content too, so it keeps the cache either way.
        {
            const std::filesystem::path local = assets::derived_data_cache::default_local_directory();
            std::filesystem::path shared;
            // A folder: a server's http:// URL is the build tools' to reach (assets/ddc_http.hpp).
            if (const std::optional<std::string> set = core::os::environment_variable("ALPHAENGINE_DDC_SHARED");
                set.has_value() && !set->starts_with("http://"))
            {
                shared = core::os::utf8_path(*set);
            }
            if (!local.empty() || !shared.empty())
            {
                derived_data = std::make_unique<assets::derived_data_cache>(local, shared);
                m_services.derived_data = derived_data.get();
                // An installed engine ships the binaries of its own variants beside its built-in content, which
                // seed the local store.
                const std::filesystem::path seed = runtime::find_engine_shader_cache(engine_content_root);
                if (!seed.empty())
                {
                    LOG_INF("Shader cache: seeded from %s", core::os::path_to_utf8(seed).c_str());
                }
                shader_binaries = std::make_unique<runtime::shader_binary_cache>(*derived_data, seed);
            }
        }
#endif
#if ALPHA_WITH_PHYSICS
        navigation->set_derived_data_cache(derived_data.get());
        // A mesh built in a streamed world takes its cells' tiles as they load and unload.
        navigation->set_cell_provider([this] { return streamed_cells(*world, *scenes, *navigation); });
        {
            std::vector<std::string> problems;
            navigation->set_areas(runtime::navigation::resolve_areas(settings->navigation, &problems));
            for (const std::string& problem : problems)
            {
                LOG_WRN("settings: %s", problem.c_str());
            }
            navigation->set_agent_types(settings->navigation.agent_types);
        }
#endif
        // The text of every locale, read through the mounts above, and the
        // locale the settings name; nothing is on screen yet to follow it.
        localization->load(*asset_database);
        localization->set_default_locale(settings->localization.default_locale);
        localization->set_locale(settings->localization.locale);
#if ALPHA_WITH_AUDIO
        dialogue->load(*asset_database);
        init_audio_middleware();
#endif

        // The window first, then the gpu device against its surface, then
        // the renderer, which builds its passes and materials on the live
        // device. The renderer is handed every subsystem and setting it
        // reads; it loads through the asset cache only from its first frame,
        // after the cache is initialised below.
        if (m_headless)
        {
            window->init_headless();
        }
        else
        {
            window->init(settings->window);
            // The clipboard a text field cuts, copies and pastes through is the system's.
            platform::install_clipboard();
            // A hidden or minimised window stops game time and silences the
            // mix at once (a hidden tab runs no frame to do it in), and the
            // game hears of it with the next frame's events.
            window->set_suspend_handler(
                [this](bool suspended)
                {
                    time->set_suspended(suspended);
#if ALPHA_WITH_AUDIO
                    audio->set_time_scale(static_cast<float>(time->time_scale()));
                    audio->set_suspended(suspended);
#endif
                    if (suspended)
                    {
                        events->enqueue<core::app_suspended>();
                    }
                    else
                    {
                        events->enqueue<core::app_resumed>();
                    }
                });
        }
        // What the GPU device reads from the process before it comes up: the
        // per-user directory its shader and pipeline caches live in, and the
        // loader's layer path when a validation layer ships beside the
        // executable.
#if !defined(__EMSCRIPTEN__)
        // The web build compiles no shader, and keeps its preferences small.
        if (const std::filesystem::path pref_path = platform::pref_path("AlphaEngine", "AlphaEngine");
            !pref_path.empty())
        {
            rendering_engine::gpu::set_default_shader_cache_directory(pref_path / "shader_cache");
        }
#endif
        // Past that per-machine cache, the derived data cache's stores, shared with other machines.
        rendering_engine::gpu::set_shader_binary_store(shader_binaries.get());
        publish_bundled_layer_path();
        // A headless engine's null device presents nothing, so it takes no
        // surface.
        gpu->init(m_headless ? rendering_engine::gpu::surface_desc{} : surface_for(*window, *settings),
                  settings->graphics.frames_in_flight);
        gpu->set_display_hdr_state(display_hdr_state_of(*window));
        gpu->set_texture_anisotropy(static_cast<float>(settings->graphics.anisotropy));
        // Graphics pipeline variants compile ahead of the draw on the job
        // pool, which outlives the device's use of it (see shutdown).
        gpu->set_pipeline_compile_jobs(jobs.get());
        rendering_engine::render_services render{};
        render.device = gpu.get();
        const platform::window_extent drawable = window->pixel_size();
        render.drawable_width = drawable.width;
        render.drawable_height = drawable.height;
        render.fallback_aspect = settings->window.aspect_ratio();
        render.events = events.get();
        render.jobs = jobs.get();
        render.assets = assets.get();
        render.time = time.get();
        render.graphics = &settings->graphics;
        render.shadows = &settings->shadows;
        render.post = &settings->post;
        renderer->init(render);
        m_capture = std::make_unique<runtime::frame_capture>();
        m_capture->init(settings->diagnostics);
        // The tools draw through the window, the device and the renderer's
        // debug pass, all live from here on. Every OS event reaches them
        // before the engine; an input class any of them is capturing is
        // withheld from the game.
        if (!m_tools->empty())
        {
            m_tool_context = std::make_unique<runtime::tool_context>(*this);
            window->set_event_filter([this](const void* native_event) { return m_tools->handle_event(native_event); });
            m_tools->init(*m_tool_context);
        }
        // The asset cache's loaders need a live device, so it is initialised
        // right after the renderer, handed the device its uploads (and every
        // asset's release) go to and the renderer its glTF materials are
        // built through.
        assets->init(*gpu, *renderer);
        assets->set_database(asset_database.get());
        assets->set_derived_data_cache(derived_data.get());
#if defined(ALPHAENGINE_TOOLS)
        // Tools builds reload a texture whose file under the content root
        // changes on disk (polled from assets->pump()); an archive's files
        // do not change.
        if (!archived)
        {
            assets->enable_hot_reload(content_root);
            ui_reload = std::make_unique<runtime::ui_file_watcher>(content_root);
        }
#endif
#if ALPHA_WITH_PHYSICS
        // Jolt runs its jobs on the engine's worker pool rather than on
        // threads of its own.
        physics->init(events.get(), *jobs);
        debris->init(events.get());
        {
            std::vector<std::string> problems;
            physics->set_layers(runtime::physics::resolve_collision_layers(settings->physics, &problems));
            for (const std::string& problem : problems)
            {
                LOG_WRN("settings: %s", problem.c_str());
            }
        }
#endif
#if ALPHA_WITH_NETWORKING
        network->init(settings->networking);
#endif
#if ALPHA_WITH_SCRIPTING
        // Before the scenes, so the game modules' bootstraps and scene files
        // can attach scripted behaviours; scripts read through the VFS
        // mounted above.
        scripts->init(m_services);
#endif
        scenes->init();
        ui_pointer->attach(m_services);
        ui_screens->attach(
            scenes->persistent_scene(), ui_pointer.get(), input.get(), std::string{assets::default_font_path});
        gameplay->init(m_services, settings->gameplay);
        world->set_asset_database(asset_database.get());
        saves->init(m_services, save_directory(platform::pref_path("AlphaEngine", "AlphaEngine"), project().name));

        // Every subsystem the frame runs is up: schedule it.
        add_engine_systems();

        // Register our own quit_requested listener now that the event
        // bus is initialised.
        m_quit_subscription = events->subscribe<core::quit_requested>(
            [this](const core::quit_requested&)
            {
                if (!m_quit_guard || m_quit_guard())
                {
                    m_quit_requested = true;
                }
            });
        // A log of what a screen reader would be told, for a smoke run to check.
        if (!settings->accessibility.log_path.empty())
        {
            if (m_headless)
            {
                // A headless run draws no frame, so the accessibility system never runs.
                LOG_WRN("accessibility: a headless run draws no frame, so the log '%s' stays empty",
                        settings->accessibility.log_path.c_str());
            }
            auto log = std::make_shared<runtime::accessibility_log_bridge>(settings->accessibility.log_path);
            if (log->is_open())
            {
                accessibility->add_bridge(std::move(log));
            }
            else
            {
                LOG_ERR("accessibility: cannot write the log '%s'", settings->accessibility.log_path.c_str());
            }
        }
#if ALPHAENGINE_TOOLS
        // The recorder keeps the seconds the diagnostics settings ask for, and
        // hears the smart objects' claims, uses and releases on the bus.
        ai_recorder->set_seconds(settings->diagnostics.ai_record_seconds);
        m_ai_recorder_subscription = events->subscribe<runtime::ai::smart_object_event>(
            [this](const runtime::ai::smart_object_event& event) { ai_recorder->smart_object(event); });
#else
        if (!settings->diagnostics.ai_record_path.empty())
        {
            LOG_WRN("--ai-record needs a tools build (Debug or Development); no AI recording will be written");
        }
#endif
        // The device completes what its graphics API reports about the
        // display from the window system's report; the window announces a
        // change (the system's HDR mode toggled, a move to another display).
        m_window_hdr_subscription = events->subscribe<core::window_hdr_changed>(
            [this](const core::window_hdr_changed&)
            {
                const rendering_engine::gpu::display_hdr_state state = display_hdr_state_of(*window);
                LOG_INF("Display HDR state: %s, SDR white %.0f nits, headroom %.2f",
                        state.enabled ? "on" : "off",
                        static_cast<double>(state.sdr_white_nits),
                        static_cast<double>(state.headroom));
                gpu->set_display_hdr_state(state);
            });

        log_registered_types();

        // From here on the log reaches its sinks in batches: every frame
        // ends with a flush (see tick), and a warning or worse goes out at
        // once.
        core::logging::set_buffered(true);
    }

    void engine::quit()
    {
        // The teardown logs line by line again.
        core::logging::set_buffered(false);

        // Nothing runs a frame from here on; the systems go before the
        // subsystems they call into.
        m_engine_systems.clear();
        // The navigation mesh is baked while its scenes are still up.
        bake_navmesh();
        write_ai_recording();
        // The saves in flight finish first: a write reaches its slot, and a
        // read is applied to the scenes, which are still up.
        saves->quit();
        // The game mode ends while the scenes it runs over are up, and the
        // gameplay camera goes with it.
        gameplay->quit();
        // The streamed world's cells go with the scenes below; its reads
        // in flight are cancelled first.
        world->unload_world();
        world->update();
        // The screens and the pointer let go of the widgets before their scenes go.
        ui_screens->detach();
        ui_pointer->detach();
        // Scenes first: freeing their nodes unwinds every component's
        // renderer, light and camera registration and releases its GPU
        // buffers, which needs the renderer and the asset cache still up.
        scenes->quit();
        // The queries still waiting go, and the Lua functions their callbacks
        // hold with them.
        queries->cancel_all();
#if ALPHA_WITH_SCRIPTING
        // Every scripted behaviour went with its scene; close the Lua state.
        scripts->quit();
#endif
#if ALPHA_WITH_NETWORKING
        // The servers and clients game code still holds stop and disconnect.
        network->quit();
#endif
#if ALPHA_WITH_PHYSICS
        // Every physics component has unregistered with its scene.
        debris->quit();
        physics->quit();
#endif
        if (m_capture != nullptr)
        {
            m_capture->quit();
            m_capture.reset();
        }
        // Scene teardown is where the bulk of the asset handles drop; reclaim
        // the index slots they leave behind before the cache itself goes.
        const std::size_t swept = assets->collect_unused();
        if (swept != 0)
        {
            LOG_INF("Asset cache: swept %zu expired entries at scene teardown", swept);
        }
        assets->set_database(nullptr);
        assets->set_derived_data_cache(nullptr);
        assets->quit();
        // The tools go while the window, the device and the renderer they
        // draw through are still up; then nothing routes events to them or
        // records an overlay of theirs.
        if (m_tool_context != nullptr)
        {
            m_tools->shutdown();
            window->set_event_filter(nullptr);
            renderer->set_overlay(nullptr);
            m_quit_guard = nullptr;
        }
        renderer->quit();
        // Reverse of init: the device goes before the window its surface
        // was created on.
        gpu->quit();
        rendering_engine::gpu::set_shader_binary_store(nullptr);
        if (shader_binaries != nullptr && shader_binaries->seeded() > 0)
        {
            LOG_INF("Shader cache: %zu binaries taken from the engine's shipped cache", shader_binaries->seeded());
        }
        shader_binaries.reset();
        platform::remove_clipboard();
        window->set_suspend_handler(nullptr);
        window->quit();
        core::default_vfs().unmount_all();
        m_services.asset_database = nullptr;
        asset_database.reset();
#if ALPHA_WITH_PHYSICS
        navigation->set_derived_data_cache(nullptr);
        navigation->set_cell_provider({});
#endif
        m_services.derived_data = nullptr;
        derived_data.reset();
        m_services.content = nullptr;
        input->quit();
#if ALPHA_WITH_AUDIO
        // Every event component released its instance with its scene.
        if (m_services.audio_middleware != nullptr)
        {
            audio_middleware->quit();
            m_services.audio_middleware = nullptr;
        }
        sounds->stop_all();
        music->stop(0.0);
        dialogue->stop_all();
        audio->quit();
#endif
        m_quit_subscription.reset();
        m_window_hdr_subscription.reset();
        m_ai_recorder_subscription.reset();
        events->quit();
        // What the quit wrote to the preferences (the settings written back) persists.
        platform::sync_preferences();
    }

    void engine::write_ai_recording()
    {
        const std::string& path = settings->diagnostics.ai_record_path;
#if ALPHAENGINE_TOOLS
        if (path.empty() || !ai_recorder)
        {
            return;
        }
        std::string error;
        if (ai_recorder->save(path, &error))
        {
            LOG_INF("Wrote the AI recording of %zu frames and %zu agents to %s",
                    ai_recorder->recording().frames.size(),
                    ai_recorder->recording().agents.size(),
                    path.c_str());
        }
        else
        {
            LOG_ERR("Cannot write the AI recording to %s: %s", path.c_str(), error.c_str());
        }
#else
        (void)path;
#endif
    }

    bool engine::bake_lighting(scene& scene)
    {
        const diagnostics_settings& diagnostics = settings->diagnostics;
        if (scene.source_path().empty() || asset_database == nullptr)
        {
            LOG_ERR(
                "--bake-lighting: the scene was not loaded from a file, so its lightmaps cannot be written into it");
            return false;
        }
        // Every asset the scene loads asynchronously is resident first, so
        // the bake sees the scene as it is drawn.
        while (assets->pending_count() > 0)
        {
            assets->wait_pending();
            assets->pump();
        }
        lighting_bake_options options;
        options.directory = diagnostics.bake_lighting_directory;
        options.resolution = diagnostics.bake_lighting_resolution;
        options.trace.samples = diagnostics.bake_lighting_samples;
        options.trace.seed = diagnostics.bake_lighting_seed;
        const std::filesystem::path file = asset_database->root() / scene.source_path();
        options.scene_file = file;
        std::string error;
        const std::optional<lighting_bake_result> baked = runtime::bake_lighting(scene, options, error);
        if (!baked.has_value())
        {
            LOG_ERR("--bake-lighting: %s", error.c_str());
            return false;
        }
        LOG_INF("--bake-lighting: baked %zu meshes (%zu texels) into %zu lightmaps and wrote them into %s",
                baked->meshes,
                baked->texels,
                baked->lightmaps.size(),
                core::os::path_to_utf8(file).c_str());
        return true;
    }

    void engine::bake_navmesh()
    {
        const std::string& path = settings->diagnostics.bake_navmesh_path;
        if (path.empty())
        {
            return;
        }
#if ALPHA_WITH_PHYSICS
        // A streamed world's mesh is baked from every cell, so each tile,
        // one on a border too, is baked from all the cells it reaches: the
        // cells not loaded load from their files for the bake, with the
        // parts of the data layers that are in, and so do those parts of a
        // loaded cell that have not streamed in.
        std::vector<scene*> loaded_for_bake;
        std::vector<runtime::navigation::streamed_cell> cells = streamed_cells(*world, *scenes, *navigation);
        if (!cells.empty())
        {
            const assets::world_layout& layout = *world->layout();
            for (std::size_t index = 0; index < cells.size(); ++index)
            {
                runtime::navigation::streamed_cell& cell = cells[index];
                std::vector<std::string_view> files;
                if (!cell.loaded && !layout.cells[index].scene.empty())
                {
                    files.push_back(layout.cells[index].scene);
                }
                for (const assets::world_cell_part& part : layout.cells[index].parts)
                {
                    // A part is baked while its layers are in, as it streams.
                    const std::vector<std::string> names = assets::layer_set_names(part.layers);
                    if (std::all_of(names.begin(),
                                    names.end(),
                                    [&](const std::string& name)
                                    {
                                        const std::optional<assets::data_layer_state> state = world->layer_state(name);
                                        return state.has_value() && *state != assets::data_layer_state::unloaded;
                                    }))
                    {
                        // A loaded cell's part may not have streamed in yet:
                        // read from its file as a cell that is out reads it,
                        // so the bake does not depend on when it runs.
                        if (!cell.loaded || scenes->find(runtime::world_streamer::part_scene_name(
                                                layout.cells[index], part.layers)) == nullptr)
                        {
                            files.push_back(part.scene);
                        }
                    }
                }
                for (const std::string_view file : files)
                {
                    scene* made = load_scene_reference(*scenes, file, true);
                    if (made == nullptr)
                    {
                        LOG_ERR("--bake-navmesh: the cell '%s' could not be loaded for the bake", cell.name.c_str());
                        for (scene* loaded : loaded_for_bake)
                        {
                            scenes->unload(*loaded);
                        }
                        return;
                    }
                    loaded_for_bake.push_back(made);
                    cell.scenes.push_back(made);
                }
                cell.loaded = true;
            }
            navigation->set_cell_provider([cells] { return cells; });
        }
        const std::optional<assets::navmesh::baked_mesh> baked = navigation->bake();
        if (!cells.empty())
        {
            navigation->set_cell_provider([this] { return streamed_cells(*world, *scenes, *navigation); });
            for (scene* loaded : loaded_for_bake)
            {
                scenes->unload(*loaded);
            }
        }
        if (!baked)
        {
            LOG_ERR("--bake-navmesh: there is no navigation mesh to bake (no scene with a \"navmesh\" component)");
            return;
        }
        const std::vector<std::byte> bytes = assets::navmesh::write_baked_mesh(*baked);
        std::string error;
        if (settings->diagnostics.bake_navmesh_check)
        {
            std::vector<std::byte> on_disk;
            if (!core::os::read_file(core::os::utf8_path(path), on_disk, &error))
            {
                LOG_ERR("--bake-navmesh-check: %s is missing (%s); bake it with --bake-navmesh",
                        path.c_str(),
                        error.c_str());
            }
            else if (on_disk != bytes)
            {
                LOG_ERR("--bake-navmesh-check: %s is out of date; bake it again with --bake-navmesh", path.c_str());
            }
            else
            {
                LOG_INF("--bake-navmesh-check: %s is up to date (%zu tiles)", path.c_str(), baked->tiles.size());
            }
            return;
        }
        if (!core::os::write_file(core::os::utf8_path(path), bytes.data(), bytes.size(), &error))
        {
            LOG_ERR("--bake-navmesh: could not write %s: %s", path.c_str(), error.c_str());
            return;
        }
        LOG_INF("--bake-navmesh: wrote %s (%zu tiles, %zu bytes)", path.c_str(), baked->tiles.size(), bytes.size());
#else
        LOG_ERR("--bake-navmesh: this build has no navigation (the engine's physics is off)");
#endif
    }

    std::vector<core::math::dvec3> engine::crowd_viewers()
    {
        std::vector<core::math::dvec3> viewers;
        for (std::size_t index = 0; index < gameplay->player_count(); ++index)
        {
            const runtime::gameplay::player_controller* player = gameplay->player(static_cast<int>(index));
            if (player != nullptr && player->pawn() != nullptr)
            {
                viewers.push_back(player->pawn()->world_position());
            }
        }
        if (viewers.empty())
        {
            const rendering_engine::render_world& view = renderer->world();
            if (const rendering_engine::camera_proxy* camera = view.camera(view.active_camera()))
            {
                const float* m = camera->world.data();
                viewers.push_back(view.render_origin() + core::math::dvec3{core::math::vec3{m[12], m[13], m[14]}});
            }
        }
        return viewers;
    }

    void engine::add_engine_systems()
    {
        namespace order = engine_order;
        // Whether a system runs while the game is paused.
        constexpr bool always = true;
        constexpr bool game = false;
        const auto add = [this](stage where, const char* name, int at, bool while_paused, auto run)
        {
            m_engine_systems.push_back(systems->add(
                where, name, scheduler::system_function{std::move(run)}, {.order = at, .while_paused = while_paused}));
        };

        // Input: pump OS input once per rendered frame (variable rate),
        // latch this frame's cursor motion now that every pumped event has
        // updated the live action / axis state, deliver the events buffered
        // through event_bus::enqueue since the last frame, then upload the
        // asynchronous asset loads whose decodes have landed, so a texture
        // that finished decoding is drawn this frame.
#if defined(ALPHAENGINE_TOOLS)
        // Before anything records this frame, age what the debug-draw
        // functions recorded by the frame's game time (none while paused)
        // and drop what expired: an entry drawn for no duration was drawn
        // last frame and goes now.
        add(stage::input,
            "debug_draw_expiry",
            order::debug_draw_expiry,
            always,
            [this](const frame_time& frame)
            { renderer->world().debug_draw_list().advance(static_cast<float>(frame.delta)); });
#endif
        add(stage::input,
            "window_events",
            order::window_events,
            always,
            [this](const frame_time&) { window->tick(*events); });
        add(stage::input, "input_frame", order::input_frame, always, [this](const frame_time&) { input->end_frame(); });
        add(stage::input, "event_queue", order::event_queue, always, [this](const frame_time&) { events->flush(); });
        add(stage::input,
            "ui_widgets",
            order::ui_widgets,
            always,
            [this](const frame_time& time) { ui_pointer->update(*scenes, static_cast<float>(time.unscaled_delta)); });
        add(stage::input, "asset_uploads", order::asset_uploads, always, [this](const frame_time&) { assets->pump(); });
        // The game mode, chosen once the frame's events are in, so a level
        // loaded since the last frame runs its mode before its first step.
        add(stage::input,
            "game_mode",
            order::game_mode,
            game,
            [this](const frame_time& frame) { gameplay->update(frame.delta); });

        // The fixed step: latch the step's pressed / released edges before
        // any game logic sees them, run every scene's on_fixed_update in
        // hierarchy order, then simulate — so forces and moves made in the
        // step's game logic apply to it; contact events are dispatched
        // before the next step — then advance the animators, and apply what
        // the step's hooks queued, so a node destroyed in on_fixed_update
        // loses its body before the next step.
        add(stage::scripts_fixed,
            "input_step",
            order::input_step,
            game,
            [this](const frame_time&) { input->begin_step(); });
        // Each player's input reaches its pawn before any behaviour's step.
        add(stage::scripts_fixed,
            "player_input",
            order::player_input,
            game,
            [this](const frame_time&) { gameplay->feed_input(); });
        // The wind at the step's time, before the scripts and the bodies it
        // blows on read it.
        add(stage::scripts_fixed,
            "wind",
            order::wind,
            game,
            [this](const frame_time&) { wind->update(*scenes, time->fixed_time()); });
        add(stage::scripts_fixed,
            "fixed_update",
            order::fixed_update,
            game,
            [this](const frame_time&) { scenes->fixed_update(); });
#if ALPHA_WITH_PHYSICS
        // Every ragdoll's targets come from its animator's latest pose,
        // before the world steps.
        add(stage::physics,
            "ragdoll_targets",
            order::ragdoll_targets,
            game,
            [this](const frame_time& frame) { drive_ragdolls(*scenes, frame.delta); });
        add(stage::physics,
            "physics_step",
            order::physics_step,
            game,
            [this](const frame_time& frame) { physics->step(frame.delta); });
#endif
        add(stage::post_physics,
            "animation_step",
            order::animation_step,
            game,
            [this](const frame_time& frame)
            { advance_animators(*scenes, jobs.get(), events.get(), frame.delta, settings->animation); });
#if ALPHA_WITH_PHYSICS
        // The destructible nodes the step's contacts broke go to pieces,
        // and the pieces whose time is up go, on game time.
        add(stage::post_physics,
            "debris",
            order::debris,
            game,
            [this](const frame_time& frame) { debris->update(static_cast<float>(frame.delta)); });
#endif
        add(stage::post_physics,
            "deferred_commands",
            order::deferred_commands,
            always,
            [this](const frame_time&) { scenes->apply_deferred(); });
#if defined(ALPHAENGINE_TOOLS)
        // The UI documents and stylesheets live documents read, reloaded in place when their files change, once a
        // second of real time, paused or not, so a tool's save shows in the running game.
        add(stage::update,
            "ui_reload",
            order::ui_reload,
            always,
            [this](const frame_time& frame)
            {
                if (ui_reload == nullptr)
                {
                    return;
                }
                m_ui_reload_wait += frame.unscaled_delta;
                if (m_ui_reload_wait < 1.0)
                {
                    return;
                }
                m_ui_reload_wait = 0.0;
                ui_reload->poll(*scenes);
            });
#endif
#if ALPHA_WITH_NETWORKING
        // Every server and client, in real time and paused or not, before
        // the scripts' updates read what arrived; what they send goes out at
        // the next frame's update.
        add(stage::update, "network", order::network, always, [this](const frame_time&) { network->update(); });
#endif
        // The streamed world's cells, after the drain, so no scene walk is
        // under way, and paused or not, so a paused game still finishes
        // loading what is around it.
        add(stage::update,
            "world_streaming",
            order::world_streaming,
            always,
            [this](const frame_time&) { world->update(); });
        // The asynchronous scene loads, after the drain as well, and paused
        // or not, so a pause menu's load finishes.
        add(stage::update,
            "scene_loads",
            order::scene_loads,
            always,
            [this](const frame_time&) { scenes->pump_loads(); });

        // The frame update: place the simulated nodes between the last two
        // physics steps, so they move smoothly at the render rate (not while
        // paused, so the tools can move them); run every scene's on_update;
        // apply what it queued.
#if ALPHA_WITH_PHYSICS
        add(stage::update,
            "physics_interpolation",
            order::physics_interpolation,
            game,
            [this](const frame_time& frame) { physics->interpolate(static_cast<float>(frame.alpha)); });
#endif
        add(stage::update, "scene_update", order::scene_update, game, [this](const frame_time&) { scenes->update(); });
        // Every sequence player, after the scripts' updates (so a cutscene
        // has the last word on the nodes it drives), on game time.
        add(stage::update,
            "sequences",
            order::sequences,
            game,
            [this](const frame_time& frame) { tick_sequence_players(*scenes, static_cast<float>(frame.delta)); });
        // The date and time, on game time, after the scripts and sequences
        // that may set them, then the sun's and the moon's places. Paused or
        // not, so a time set in the editor shows its sky; a paused frame's
        // delta is zero.
        add(stage::update,
            "time_of_day",
            order::time_of_day,
            always,
            [this](const frame_time& frame) { tick_times_of_day(*scenes, frame.delta); });
        // Every behaviour tree, after the scripts' updates and before the
        // navigation steps the agents the trees send, on game time.
        add(stage::update,
            "behavior_trees",
            order::behavior_trees,
            game,
            [this](const frame_time& frame) { tick_behavior_trees(*scenes, static_cast<float>(frame.delta)); });
        // Every state tree, beside the behaviour trees, on game time.
        add(stage::update,
            "state_trees",
            order::state_trees,
            game,
            [this](const frame_time& frame) { tick_state_trees(*scenes, static_cast<float>(frame.delta)); });
        // The environment queries, under their budget of tests, after the
        // trees that start them, on game time.
        add(stage::update, "env_queries", order::env_queries, game, [this](const frame_time&) { queries->update(); });
        // The smart objects' claims whose nodes went are released, after the
        // trees that claim and use them, on game time.
        add(stage::update,
            "smart_objects",
            order::smart_objects,
            game,
            [this](const frame_time& frame) { smart_objects->update(static_cast<float>(frame.delta)); });
#if ALPHA_WITH_PHYSICS
        // What the AI agents see and hear, before their behaviour trees
        // read it, on game time.
        add(stage::update,
            "perception",
            order::perception,
            game,
            [this](const frame_time& frame)
            { perception->update(*scenes, physics.get(), static_cast<float>(frame.delta)); });
        // The navigation mesh's changed tiles and the crowd, after the
        // frame's scripts asked their agents where to go, on game time;
        // the debug drawing of the mesh every frame, paused or not.
        add(stage::update,
            "navigation",
            order::navigation,
            game,
            [this](const frame_time& frame) { navigation->update(static_cast<float>(frame.delta)); });
        add(stage::update,
            "navigation_debug",
            order::navigation_debug,
            always,
            [this](const frame_time&) { navigation->draw_debug(); });
#endif
        // The mass crowds' agents, after the navigation, on game time, their
        // batches on the job pool, along the lanes the scenes' nodes make.
        add(stage::update,
            "crowd",
            order::crowd,
            game,
            [this](const frame_time& frame)
            {
                crowds->sync_lanes(*scenes);
                if (crowds->lod().follow_players)
                {
                    crowds->set_viewers(crowd_viewers());
                }
                crowds->update_levels();
                crowds->update(frame.delta, jobs.get());
            });
        // The crowds' lanes and flow fields, every frame, paused or not.
        add(stage::update,
            "crowd_debug",
            order::crowd_debug,
            always,
            [this](const frame_time&) { crowds->draw_debug(renderer->world()); });
#if ALPHAENGINE_TOOLS
        // What the AI agents did on the frame, once the trees, the queries
        // and the navigation have run, on game time.
        add(stage::update,
            "ai_recorder",
            order::ai_recorder,
            game,
            [this](const frame_time& frame) { ai_recorder->capture(*scenes, frame.delta); });
#endif
        // The particle effects' emitters spawn on game time, after the
        // frame's scripts played, stopped and steered them; a paused game
        // spawns nothing, and its particles stand still.
        add(stage::update,
            "particles",
            order::particles,
            game,
            [this](const frame_time& frame)
            {
                each_visited<particle_component>(
                    *scenes, [&frame](node&, particle_component& particles) { particles.advance(frame.delta); });
            });
        add(stage::update,
            "deferred_commands",
            order::deferred_commands,
            always,
            [this](const frame_time&) { scenes->apply_deferred(); });

        // The ragdolls lay their bodies' poses over their animators'; the
        // animators write their poses, between the last two fixed steps;
        // then every pose moved by the update and the animation settles.
#if ALPHA_WITH_PHYSICS
        add(stage::animation,
            "ragdoll_poses",
            order::ragdoll_poses,
            game,
            [this](const frame_time& frame) { pose_ragdolls(*scenes, frame.alpha); });
#endif
        add(stage::animation,
            "animation",
            order::animation,
            game,
            [this](const frame_time& frame)
            {
                each_visited<animator_component>(
                    *scenes, [&frame](node&, animator_component& animator) { animator.apply(frame.alpha); });
            });
        add(stage::transform_propagation,
            "transform_propagation",
            order::transform_propagation,
            always,
            [this](const frame_time&) { scenes->propagate_transforms(); });
        // The gameplay camera, from the settled poses, paused or not, so it
        // follows a target the tools move; its blend runs on game time.
        add(stage::transform_propagation,
            "gameplay_camera",
            order::gameplay_camera,
            always,
            [this](const frame_time& frame) { gameplay->update_camera(frame.delta); });

        // Audio, from the settled poses; independent of the drawable, so it
        // keeps being fed while the window is minimized. The poses, the time
        // scale and every other change reach the mixer through its command
        // queue; it mixes on the audio device's own thread, on real time,
        // and plays its voices at the time scale.
#if ALPHA_WITH_AUDIO
        add(stage::audio,
            "audio_poses",
            order::audio_poses,
            always,
            [this](const frame_time& frame) { sync_audio_poses(*scenes, *audio, frame.unscaled_delta); });
        // The reverb zones and the occlusion shape the mixer's sound; a
        // middleware does its own.
        if (m_services.audio_middleware == nullptr)
        {
            add(stage::audio,
                "audio_reverb_zones",
                order::audio_reverb_zones,
                always,
                [this, zones = std::make_shared<reverb_zone_mixer>()](const frame_time&)
                { zones->update(*scenes, *audio); });
#if ALPHA_WITH_PHYSICS
            add(stage::audio,
                "audio_occlusion",
                order::audio_occlusion,
                always,
                [this](const frame_time& frame)
                { update_audio_occlusion(*scenes, *physics, *audio, static_cast<float>(frame.unscaled_delta)); });
#endif
            // Without physics no rays reach between rooms: the walls muffle a source fully.
            add(stage::audio,
                "audio_propagation",
                order::audio_propagation,
                always,
                [this](const frame_time& frame) {
                    update_sound_propagation(
                        *scenes, *audio, ALPHA_WITH_PHYSICS != 0, static_cast<float>(frame.unscaled_delta));
                });
        }
        add(stage::audio,
            "sound_containers",
            order::sound_containers,
            always,
            [this](const frame_time& frame) { sounds->update(frame.unscaled_delta); });
        add(stage::audio, "music", order::music, always, [this](const frame_time&) { music->update(); });
        add(stage::audio,
            "dialogue",
            order::dialogue,
            always,
            [this](const frame_time& frame) { dialogue->update(frame.unscaled_delta); });
        add(stage::audio, "lip_sync", order::lip_sync, always, [this](const frame_time&) { lip_sync->update(); });
        add(stage::audio,
            "audio_sync",
            order::audio_sync,
            always,
            [this](const frame_time& frame)
            {
                audio->set_time_scale(static_cast<float>(frame.time_scale));
                audio->update(frame.unscaled_delta);
            });
        // Once the output plays (in a browser, after the first gesture), the game hears of it once.
        add(stage::audio,
            "audio_unlock",
            order::audio_unlock,
            always,
            [this, unlocked = false](const frame_time&) mutable
            {
                if (!unlocked && platform::audio_output_unlocked())
                {
                    unlocked = true;
                    LOG_INF("Audio unlocked");
                    events->emit<core::audio_unlocked>();
                }
            });
        // The middleware, after the listener arbitration above, on real time.
        if (m_services.audio_middleware != nullptr)
        {
            add(stage::audio,
                "audio_middleware",
                order::audio_middleware,
                always,
                [this, driver = std::make_shared<audio_middleware_driver>()](const frame_time& frame)
                { driver->update(*scenes, *audio, *audio_middleware, frame.unscaled_delta, frame.time_scale); });
        }
#endif

        // Render extraction, for a frame that is drawn: begin the tools'
        // frame (which may edit nodes too), then write the meshes, UI
        // elements, lights and cameras the renderer reads into its world,
        // once, from that final state, then have the tools finish their
        // frame from it
        // — the editor draws its light and camera gizmos from the proxies
        // just written, and the physics world's colliders, through the
        // debug-draw functions — so the renderer reads neither the scene nor
        // the physics world.
        add(stage::render_extract,
            "overlay",
            order::overlay,
            always,
            [this](const frame_time&) { m_tools->begin_frame(); });
        add(stage::render_extract,
            "render_proxies",
            order::render_proxies,
            always,
            [this](const frame_time&)
            {
                extract_render_proxies(*scenes);
                extract_wind(*scenes, *wind, *time);
            });
        // A screen reader is told what the UI laid out just now shows, and its actions reach the widgets.
        add(stage::render_extract,
            "accessibility",
            order::accessibility,
            always,
            [this](const frame_time&)
            { accessibility->update(*scenes, ui_screens.get(), localization.get(), ui_pointer.get()); });
        // Texture streaming reads the proxies just written: how large each
        // mesh is drawn tells how fine the textures it samples must be.
        add(stage::render_extract,
            "texture_streaming",
            order::texture_streaming,
            always,
            [this](const frame_time&)
            {
                const platform::window_extent drawable = window->pixel_size();
                collect_texture_demand(renderer->world(), static_cast<float>(drawable.height), m_texture_demand);
                assets->update_streaming(m_texture_demand);
                assets->update_cluster_streaming(
                    renderer->world(), static_cast<float>(drawable.height), settings->graphics.lod_error_pixels);
            });
        add(stage::render_extract,
            "overlay_finish",
            order::overlay_finish,
            always,
            [this](const frame_time&) { m_tools->end_frame(); });
    }

    void engine::pace_headless_frame()
    {
#if defined(__EMSCRIPTEN__)
        // In a browser the page's frame callback paces the frames; a sleep
        // here would block the page.
#else
        const unsigned int rate = settings->graphics.headless_frame_rate;
        if (rate == 0)
        {
            return;
        }
        const auto period = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(1.0 / static_cast<double>(rate)));
        const auto now = std::chrono::steady_clock::now();
        // A frame that ran past its share starts the next one from now
        // rather than running frames back to back to catch up.
        m_next_headless_frame = std::max(m_next_headless_frame + period, now);
        if (m_next_headless_frame > now)
        {
            PROFILE_SCOPE("headless frame pacing");
            std::this_thread::sleep_until(m_next_headless_frame);
        }
#endif
    }

    void engine::tick()
    {
        // A frame of the CPU profiler's timeline begins here, and its zone
        // spans the whole tick.
        PROFILE_FRAME();
        PROFILE_SCOPE("frame");
        // Advance the clock first so its deltas describe the frame about to
        // be processed — the time since the previous tick — rather than the
        // one before it. The first tick reports a zero delta (see
        // core::time), so frame one runs no fixed step and carries a zero
        // render delta; frame two carries frame one's real duration.
        time->perform_tick();

        // Without an I/O thread, the reads and writes queued since the last
        // frame are served here, between two frames.
        if (io != nullptr)
        {
            io->serve_pending();
        }

        // Input, every fixed step the clock drains, update, animation,
        // transform propagation and audio (see the list in engine.hpp).
        systems->run_frame();

        // A headless engine draws nothing: it counts the frame for the
        // frame limit and sleeps out the rest of the frame's share of a
        // second, since no swapchain paces it.
        if (m_headless)
        {
            ++m_frames_rendered;
            const unsigned int frame_limit = settings->diagnostics.frame_limit;
            if (frame_limit != 0 && m_frames_rendered >= frame_limit)
            {
                LOG_INF("Frame limit of %u reached; requesting quit", frame_limit);
                events->emit<core::quit_requested>();
                m_quit_requested = true;
            }
            pace_headless_frame();
        }
        // A minimized window has no drawable (the Vulkan surface reports a
        // zero extent), so the frame is neither extracted nor presented
        // until the window is restored; the stages above keep running.
        else if (!window->is_minimized())
        {
            systems->run_render_extract();
            // The device presents the frame at the end of renderer->render().
            const auto render_start = std::chrono::steady_clock::now();
            renderer->render();
            const double render_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - render_start).count();

            // Counts rendered frames only, so a run stuck minimized never reaches its limit.
            ++m_frames_rendered;
            if (m_capture)
            {
                m_capture->after_frame(m_frames_rendered,
                                       *renderer,
                                       assets->streaming(),
                                       assets->virtual_textures().stats(),
                                       *systems,
                                       *time,
                                       render_ms,
                                       m_services.scripts,
                                       world.get(),
#if ALPHA_WITH_NETWORKING
                                       &network->totals(),
#else
                                       nullptr,
#endif
                                       scenes.get(),
#if ALPHA_WITH_AUDIO
                                       audio.get());
#else
                                       nullptr);
#endif
            }
            const unsigned int frame_limit = settings->diagnostics.frame_limit;
            if (frame_limit != 0 && m_frames_rendered >= frame_limit)
            {
                LOG_INF("Frame limit of %u reached; requesting quit", frame_limit);
                events->emit<core::quit_requested>();
                // A bounded run ends here, whatever a quit guard would hold.
                m_quit_requested = true;
            }
        }

        // The frame's log lines reach the sinks together.
        {
            PROFILE_SCOPE("log flush");
            core::logging::flush();
        }
    }

    void engine::broadcast_engine_start()
    {
        events->emit<core::engine_start>();
    }

    void engine::broadcast_engine_stop()
    {
        events->emit<core::engine_stop>();
    }

    void engine::set_quit_guard(std::function<bool()> guard)
    {
        m_quit_guard = std::move(guard);
    }

    bool engine::is_quit_requested() const noexcept
    {
        return m_quit_requested;
    }

#if ALPHA_WITH_AUDIO
    void engine::set_audio_middleware(std::unique_ptr<runtime::audio_middleware> middleware)
    {
        audio_middleware = std::move(middleware);
    }

    void engine::init_audio_middleware()
    {
        if (audio_middleware == nullptr)
        {
            return;
        }
        const std::string name{audio_middleware->name()};
        std::string error;
        bool up = false;
        try
        {
            audio_middleware_context context;
            context.read_file = [](std::string_view path, std::vector<std::byte>& bytes, std::string& reason)
            { return core::default_vfs().read_file(core::os::utf8_path(path), bytes, &reason); };
            up = audio_middleware->init(context, error);
        }
        catch (const std::exception& e)
        {
            error = e.what();
        }
        if (up)
        {
            LOG_INF("Audio middleware: playing through %s in place of the engine's mixer", name.c_str());
            m_services.audio_middleware = audio_middleware.get();
            return;
        }
        LOG_WRN("Audio middleware %s did not come up (%s); playing through the engine's mixer",
                name.c_str(),
                error.empty() ? "no reason given" : error.c_str());
        audio_middleware.reset();
        audio->init();
    }
#endif

    void engine::add_plugin_content(std::string name, std::filesystem::path root)
    {
        m_plugin_content.emplace_back(std::move(name), std::move(root));
    }

    void engine::add_tool(std::unique_ptr<tool> value)
    {
        m_tools->add(std::move(value));
    }

    void engine::set_project(project_info value)
    {
        m_tools->set_project(std::move(value));
    }

    const project_info& engine::project() const noexcept
    {
        return m_tools->project();
    }

    bool engine::save_audio_settings()
    {
#if ALPHA_WITH_AUDIO
        return audio != nullptr && runtime::save_audio_settings(*settings, *audio);
#else
        LOG_WRN("engine: this build has no audio; no audio settings to save");
        return false;
#endif
    }

    void engine::set_settings_sources(core::settings_sources value)
    {
        m_tools->set_settings_sources(std::move(value));
    }

    const core::settings_sources& engine::settings_sources() const noexcept
    {
        return m_tools->settings_sources();
    }
} // namespace runtime
