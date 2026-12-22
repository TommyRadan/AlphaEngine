// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file engine_services.hpp
 * @brief The engine's subsystems as game code reaches them.
 *
 * Game code is handed its engine rather than looking one up: a game
 * module's bootstrap receives the @ref runtime::engine_services next to the
 * scene it fills (alpha/module.hpp), and a behaviour reaches the
 * same services through the scene its node belongs to
 * (@ref runtime::behavior::services, @ref runtime::scene::services).
 */

#pragma once

#include <core/export.hpp>

namespace assets
{
    struct asset_database;
    class derived_data_cache;
} // namespace assets
namespace core
{
    struct audio;
    struct event_bus;
    struct input;
    struct job_pool;
    struct time;
    class async_io;
} // namespace core
namespace platform
{
    struct window;
}
namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }
    struct asset_cache;
    struct renderer;
} // namespace rendering_engine
namespace runtime
{
    struct engine_settings;
    class localization;
    class content_chunks;
    struct node;
    struct save_games;
    struct scene_manager;
    class audio_middleware;
    class dialogue_system;
    class music_player;
    class sound_player;
    struct scheduler;
    struct script_host;
    struct ui_pointer;
    class ui_screens;
    class accessibility_service;
    class wind_system;
    class world_streamer;
    class network_hub;
    struct debris_pool;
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
     * @brief Non-owning pointers to the subsystems of one engine, named as
     *        the engine's members are.
     *
     * The @ref runtime::engine fills it as it constructs its subsystems and
     * hands it to its scene manager, which wires it into every scene it
     * creates; each pointer stays valid for the engine's lifetime, and the
     * subsystem behind it is up from @c engine::init until @c engine::quit,
     * so for every bootstrap and every behaviour hook. A view only: the
     * engine's lifecycle (@c init, @c tick, @c quit) is not reachable
     * through it.
     *
     * A scene that no engine created (a unit test's) has no services; the
     * pointers of a default-constructed value are all null.
     */
    struct engine_services
    {
        /** @brief The resolved settings. */
        engine_settings* settings{nullptr};
        /** @brief The clock: frame and fixed-step deltas, the time scale. */
        core::time* time{nullptr};
        /** @brief The frame's schedule, where game code adds systems (runtime/scheduler.hpp). */
        scheduler* systems{nullptr};
        /** @brief The worker pool. */
        core::job_pool* jobs{nullptr};
        /** @brief The I/O thread: asynchronous whole-file and range reads through the VFS, by priority. */
        core::async_io* io{nullptr};
        /** @brief The event bus: input, window, collision and quit events. */
        core::event_bus* events{nullptr};
        /** @brief The audio mixer. */
        core::audio* audio{nullptr};
        /**
         * @brief The audio middleware playing in place of the mixer (runtime/audio_middleware.hpp); null while the
         *        mixer plays, as it does unless a plugin's middleware is chosen and came up.
         */
        runtime::audio_middleware* audio_middleware{nullptr};
        /**
         * @brief Plays sound containers through the mixer (runtime/sound_player.hpp); null in a build without
         *        audio.
         */
        runtime::sound_player* sounds{nullptr};
        /** @brief Plays interactive music on the music bus (runtime/music_player.hpp); null in a build without audio.
         */
        runtime::music_player* music{nullptr};
        /**
         * @brief Plays spoken lines on the voice bus, with their subtitles as events (runtime/dialogue.hpp); null in
         *        a build without audio.
         */
        runtime::dialogue_system* dialogue{nullptr};
        /** @brief Actions and axes, polled from behaviours. */
        core::input* input{nullptr};
        /** @brief The window. */
        platform::window* window{nullptr};
        /** @brief The GPU device, for what a game creates on it (a line, an environment probe, a pass). */
        rendering_engine::gpu::device* gpu{nullptr};
        /** @brief The asset cache: meshes, textures and glTF models, deduplicated by key. */
        rendering_engine::asset_cache* assets{nullptr};
        /** @brief The GUIDs of the assets under the content root; set once the engine has mounted and scanned it. */
        assets::asset_database* asset_database{nullptr};
        /**
         * @brief The derived data cache loose model imports and navigation tiles are kept in
         *        (assets/derived_data_cache.hpp), whose hits, misses and size a tool shows; tools builds over loose
         *        content only, null otherwise.
         */
        assets::derived_data_cache* derived_data{nullptr};
        /** @brief The renderer: materials, passes, fog, the environment. */
        rendering_engine::renderer* renderer{nullptr};
        /** @brief The rigid-body simulation. */
        physics::world* physics{nullptr};
        /** @brief Navigation meshes, path queries and the crowd of agents; with the engine's physics. */
        navigation::world* navigation{nullptr};
        /** @brief What AI agents see and hear, and the noises gameplay makes (with the engine's physics). */
        ai::perception_world* perception{nullptr};
        /** @brief The environment queries the AI runs (runtime/ai/env_query.hpp). */
        ai::query_system* queries{nullptr};
        /** @brief The smart objects' slots and their claims (runtime/ai/smart_objects.hpp). */
        ai::smart_objects* smart_objects{nullptr};
        /** @brief The mass crowds' agents (runtime/crowd/crowd_world.hpp). */
        crowd::crowd_world* crowds{nullptr};
        /** @brief What the AI agents did, frame by frame (runtime/ai/ai_recorder.hpp); tools builds only, else null. */
        ai::ai_recorder* ai_recorder{nullptr};
        /** @brief The pieces of the broken destructible nodes (runtime/debris_pool.hpp; with the engine's physics). */
        debris_pool* debris{nullptr};
        /** @brief The Lua state scripted behaviours run in. */
        script_host* scripts{nullptr};
        /** @brief The servers and clients the game opens on the network transport (runtime/networking.hpp). */
        network_hub* network{nullptr};
        /** @brief Every scene: the persistent one plus whatever is loaded. */
        scene_manager* scenes{nullptr};
        /** @brief Save games: slots in the user's preference directory (runtime/save_game.hpp). */
        save_games* saves{nullptr};
        /** @brief The game's text in every locale, and the locale shown (runtime/localization.hpp). */
        runtime::localization* localization{nullptr};
        /**
         * @brief The UI's pointer and keyboard: the widget under the mouse and
         *        the text field that has the keyboard (runtime/ui_pointer.hpp).
         */
        runtime::ui_pointer* ui_pointer{nullptr};
        /** @brief The project's content chunks: which are installed and mounted, and mounting one
         * (runtime/content_chunks.hpp). */
        runtime::content_chunks* content{nullptr};
        /** @brief The UI's screen stack: menus and overlays (runtime/ui_screens.hpp). */
        runtime::ui_screens* ui_screens{nullptr};
        /** @brief What a screen reader is told and the actions it takes (runtime/accessibility_bridge.hpp). */
        runtime::accessibility_service* accessibility{nullptr};
        /** @brief The wind of the loaded scenes: how it blows at a point, and setting it (runtime/wind.hpp). */
        wind_system* wind{nullptr};
        /** @brief The streamed world's cells around the streaming sources (runtime/world_streaming.hpp). */
        world_streamer* world{nullptr};
        /**
         * @brief The game mode, the game's state, its players and the camera
         *        it is seen through (runtime/gameplay/game_framework.hpp).
         */
        gameplay::game_framework* gameplay{nullptr};
    };

    /**
     * @brief The services of the scene @p target belongs to, or @c nullptr
     *        when it belongs to none or its scene has none (a scene no
     *        engine created).
     *
     * What an engine component reaches its subsystems through from its
     * hooks (@c on_attach, @c on_destroy, ...), which are handed the node.
     */
    ALPHA_API const engine_services* services_of(const node& target) noexcept;
} // namespace runtime
