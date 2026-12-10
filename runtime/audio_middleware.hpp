// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_middleware.hpp
 * @brief The engine's extension point for audio middleware (FMOD Studio,
 *        Wwise, ...): @ref runtime::audio_middleware, the sound engine a
 *        plugin puts in place of the engine's own mixer, and
 *        @ref runtime::audio_middleware_driver, which feeds it the scenes'
 *        listener and event sources every frame.
 *
 * The engine knows no middleware. A plugin (cmake/plugins.cmake) offers one
 * by name from its registration function
 * (@c app::application::add_audio_middleware), and the project's settings
 * choose it (`audio_middleware.name`, @ref audio_middleware_settings). The
 * application makes the chosen one and hands it to the engine before
 * @ref engine::init (@ref engine::set_audio_middleware). The engine then:
 *
 * - **Bypasses its mixer.** @c core::audio does not open the playback
 *   device; the middleware opens its own. The mixer stays, with no device:
 *   its listeners still arbitrate, its clips still load and an
 *   @c audio_source_component plays silently, so game code needs no branch
 *   of its own. The engine's occlusion and reverb zones do not run.
 * - **Brings it up** once the content is mounted, so it reads its banks
 *   through the VFS (@ref audio_middleware_context), before the startup
 *   scene loads. A middleware whose @ref audio_middleware::init fails is
 *   dropped with a warning and the engine's mixer opens instead.
 * - **Drives it** in the @c audio stage (the @c audio_middleware system,
 *   @c engine_order::audio_middleware), on real time: the active listener's
 *   pose, every @c audio_event_component's 3D attributes, and
 *   @ref audio_middleware::update, once per frame.
 * - **Takes it down** after the scenes, whose event components release
 *   their instances as they go.
 *
 * A game plays the middleware's events through @c audio_event_component
 * (@c "audio_event" in a scene file, Lua's @c node:audio_event()) and
 * reaches the middleware itself through @c engine_services::audio_middleware
 * (Lua's @c audio.middleware, @c audio.load_bank, @c audio.set_parameter):
 * banks, global parameters, anything else through the plugin's own API.
 *
 * Everything here runs on the main thread. A middleware lives in the
 * executable (a plugin's library, linked into it), never in a game module
 * library, which may unload while the engine still holds it.
 *
 * **Coordinates.** Positions are in metres in the engine's world frame:
 * +X forward, +Y left, +Z up, right-handed. A middleware converts to its
 * own convention (FMOD's and Wwise's default: +X right, +Y up, +Z
 * forward, left-handed: x = -y, y = z, z = x).
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <runtime/audio_velocity.hpp>

namespace core
{
    struct audio;
} // namespace core

namespace runtime
{
    struct scene_manager;

    /**
     * @brief Where a listener or an event is and how it moves, in the engine's
     *        world frame (see the file notes): its position, its velocity in
     *        metres per second (for Doppler) and its forward and up axes, unit
     *        and perpendicular.
     */
    struct audio_3d_attributes
    {
        core::math::vec3 position{0.0f, 0.0f, 0.0f};
        core::math::vec3 velocity{0.0f, 0.0f, 0.0f};
        core::math::vec3 forward{1.0f, 0.0f, 0.0f};
        core::math::vec3 up{0.0f, 0.0f, 1.0f};
    };

    /** @brief An event instance a middleware made (@ref audio_middleware::create_event); 0 names none. */
    using audio_event_handle = std::uint64_t;

    /** @brief What the engine offers a middleware as it brings it up. */
    struct audio_middleware_context
    {
        /**
         * @brief Reads the whole file at @p path through the engine's VFS, with
         *        the content root, the engine's content and the plugins' content
         *        mounted (a bank's path, as @ref audio_middleware::load_bank is
         *        handed it), from loose content or a cooked archive alike.
         *        Returns false, with the reason in @p error, when it cannot.
         *        Valid until @ref audio_middleware::quit.
         */
        std::function<bool(std::string_view path, std::vector<std::byte>& bytes, std::string& error)> read_file;
    };

    /**
     * @brief A sound engine that plays in place of the engine's mixer (see the
     *        file notes). A plugin implements it over its SDK.
     *
     * Every function but @ref init, @ref quit and @ref name is called only
     * between a successful @ref init and @ref quit. A handle the middleware
     * does not know (0, or one already released) is ignored by every
     * function that takes one.
     */
    class ALPHA_API audio_middleware
    {
    public:
        virtual ~audio_middleware();

        /** @brief The middleware's name, for the log (@c "fmod", @c "wwise"). */
        virtual std::string_view name() const = 0;

        /**
         * @brief Brings the sound engine up and opens its playback device.
         * @param error Receives a one-line reason when it cannot.
         * @return false when it cannot; the engine then plays through its own
         *         mixer and calls nothing else of this middleware.
         */
        virtual bool init(const audio_middleware_context& context, std::string& error) = 0;

        /** @brief Takes the sound engine down: every instance and bank is released. */
        virtual void quit() = 0;

        /**
         * @brief Loads the bank at @p path (a VFS path, read with
         *        @ref audio_middleware_context::read_file). A bank loaded already is
         *        loaded once.
         * @return false (logged) when it cannot be read or loaded.
         */
        virtual bool load_bank(std::string_view path) = 0;

        /** @brief Unloads the bank @ref load_bank loaded from @p path. No-op if none is loaded from it. */
        virtual void unload_bank(std::string_view path) = 0;

        /**
         * @brief Makes an instance of the event @p event (FMOD's
         *        @c "event:/Ambience/Country", a Wwise event's name), stopped.
         * @return 0 (logged) when no loaded bank has the event.
         */
        virtual audio_event_handle create_event(std::string_view event) = 0;

        /** @brief Starts, or restarts, the instance @p instance. */
        virtual void start_event(audio_event_handle instance) = 0;

        /** @brief Stops @p instance: at once, or letting it play out its fade (@p allow_fadeout). */
        virtual void stop_event(audio_event_handle instance, bool allow_fadeout) = 0;

        /** @brief Releases @p instance: it stops, and the handle names nothing from here on. */
        virtual void release_event(audio_event_handle instance) = 0;

        /** @brief Whether @p instance is playing (starting, playing or fading out, paused or not). */
        virtual bool is_event_playing(audio_event_handle instance) const = 0;

        /** @brief Pauses @p instance, or resumes it where it paused. */
        virtual void set_event_paused(audio_event_handle instance, bool paused) = 0;

        /** @brief Sets @p instance's volume, a linear gain (1 as authored). */
        virtual void set_event_volume(audio_event_handle instance, float volume) = 0;

        /** @brief Places @p instance for 3D playback. Ignored by an event authored 2D. */
        virtual void set_event_3d_attributes(audio_event_handle instance, const audio_3d_attributes& attributes) = 0;

        /** @brief Sets @p instance's parameter @p parameter to @p value (logged once when it has none so named). */
        virtual void set_event_parameter(audio_event_handle instance, std::string_view parameter, float value) = 0;

        /** @brief Sets the global parameter (an FMOD global parameter, a Wwise game parameter) @p parameter. */
        virtual void set_global_parameter(std::string_view parameter, float value) = 0;

        /** @brief Places the listener every 3D event is heard from. */
        virtual void set_listener(const audio_3d_attributes& attributes) = 0;

        /**
         * @brief Runs the sound engine's frame, after this frame's listener and
         *        events are placed.
         * @param real_delta_seconds Real time since the previous update.
         * @param time_scale The game's time scale; 0 while paused, which a
         *        middleware may answer by pausing its game sounds.
         */
        virtual void update(double real_delta_seconds, double time_scale) = 0;
    };

    /**
     * @brief Makes an audio middleware (@c app::application::add_audio_middleware).
     *        Null makes none; a factory that cannot make its middleware
     *        throws, with the reason, and the engine's mixer plays instead.
     */
    using audio_middleware_factory = std::function<std::unique_ptr<audio_middleware>()>;

    /**
     * @brief Feeds a middleware the scenes' sound each frame: the active
     *        listener (@c audio_listener_component, arbitrated by
     *        @c core::audio) and every enabled @c audio_event_component's
     *        3D attributes, then the middleware's own @ref audio_middleware::update.
     *        The engine runs one in its @c audio_middleware system; a test runs
     *        one over scenes of its own.
     *
     * Velocities are measured as the engine's mixer measures them
     * (@ref audio_velocity): the distance a node moved since the previous
     * update over the real time between them, unless the listener's or the
     * event's component holds an explicit velocity, so a node that jumps (a
     * teleport, a respawn) reads as fast for one frame unless its component
     * resets its velocity.
     */
    class ALPHA_API audio_middleware_driver
    {
    public:
        /** @brief One frame: the listener and the events of @p scenes, then @p middleware's update. */
        void update(scene_manager& scenes,
                    const core::audio& mixer,
                    audio_middleware& middleware,
                    double real_delta_seconds,
                    double time_scale);

    private:
        // The active listener's velocity, measured here since the mixer's
        // audio_poses system measures the component's own; an explicit
        // velocity or a reset of the component's carries over. Whether the
        // previous update found a listener, and the component's resets it
        // had seen: a listener found afresh, or reset, starts at rest.
        audio_velocity m_listener;
        bool m_has_listener{false};
        std::uint32_t m_listener_resets{0};
    };

    /**
     * @brief Where @p world (a node's world matrix) is and how it faces, as
     *        middleware takes it, moving at @p velocity: the translation, and
     *        the +X and +Z columns normalised (the engine's forward and up),
     *        the unrotated axes for a column too short to carry a direction.
     */
    ALPHA_API audio_3d_attributes audio_attributes_of(const core::math::mat4& world, const core::math::vec3& velocity);
} // namespace runtime
