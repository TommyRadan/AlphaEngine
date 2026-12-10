// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_event_component.hpp
 * @brief Component that plays an audio middleware's event at its node's position.
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <runtime/audio_middleware.hpp>
#include <runtime/audio_velocity.hpp>

namespace runtime
{
    struct node;

    /** @brief A parameter value an event instance starts with and keeps (@ref audio_event_component). */
    struct audio_event_parameter
    {
        std::string name;
        float value{0.0f};
    };

    /**
     * @brief Gives a node a sound of the audio middleware (runtime/audio_middleware.hpp):
     *        an event, by the middleware's name for it, played as one instance.
     *
     * The instance is made the first time the component plays and released
     * with the component (@ref on_destroy); @ref stop leaves it to play
     * again. It starts with the component's volume and parameters, which a
     * change through @ref set_volume or @ref set_parameter keeps and hands
     * to a live instance. A @ref config::spatial event is placed at its
     * node every frame (@ref sync, run by the engine's
     * @c audio_middleware_driver), with the node's velocity; a disabled
     * node pauses it (@ref on_active_changed).
     *
     * With no middleware (none chosen, or a build or a scene without one)
     * the component plays nothing, and its first @ref play says so once per
     * run; @ref is_playing is false.
     */
    struct ALPHA_API audio_event_component
    {
        /** @brief How an event plays; see the field comments. */
        struct config
        {
            std::string event;                             // the middleware's name for the event
            float volume{1.0f};                            // a linear gain, 1 as authored
            bool spatial{true};                            // placed at the node every frame
            bool play_on_attach{false};                    // starts as it is attached
            bool allow_fadeout{true};                      // a stop lets the event play out its fade
            std::vector<audio_event_parameter> parameters; // the values the instance starts with
        };

        audio_event_component() = default;

        explicit audio_event_component(config cfg);

        /** @brief Takes the middleware from the node's scene, its pose, and, with @ref config::play_on_attach, plays.
         */
        void on_attach(node& owner);

        /**
         * @brief Places a spatial event at @p owner, moving at the speed it moved
         *        at over @p delta_seconds (none for 0). Run by
         *        @c audio_middleware_driver::update.
         */
        void sync(node& owner, double delta_seconds);

        /** @brief Releases the instance. */
        void on_destroy();

        /** @brief Pauses a playing event while the node is disabled. Called by @ref node::set_active. */
        void on_active_changed(node& owner, bool active);

        /**
         * @brief Starts (or restarts) the event, making its instance the first
         *        time. No-op without an event, or before the component is
         *        attached to a node of a scene with a middleware.
         */
        void play();

        /** @brief Stops the event, letting it fade when @ref config::allow_fadeout says so. */
        void stop();

        /** @brief Whether the event is playing (paused or not). */
        bool is_playing() const;

        /**
         * @brief Sets the event the component plays. A live instance of the
         *        previous one is released, so the next @ref play makes one of
         *        this event.
         */
        void set_event(std::string event);
        const std::string& event() const noexcept
        {
            return m_config.event;
        }

        /** @brief Sets the volume, live if there is an instance. */
        void set_volume(float volume);
        float volume() const noexcept
        {
            return m_config.volume;
        }

        /** @brief Sets the parameter @p name to @p value, kept for the next instance and live on this one. */
        void set_parameter(std::string_view name, float value);

        /** @brief The value the component holds for the parameter @p name; none when it holds none. */
        std::optional<float> parameter(std::string_view name) const;

        /** @brief Replaces every parameter value the component holds, live on the instance. */
        void set_parameters(std::vector<audio_event_parameter> parameters);

        bool is_spatial() const noexcept
        {
            return m_config.spatial;
        }

        /** @brief The 3D attributes the last @ref sync or @ref on_attach took. */
        const audio_3d_attributes& attributes() const noexcept
        {
            return m_attributes;
        }

        /**
         * @brief How the node's velocity is measured for the event's Doppler
         *        shift: @c audio_velocity::set gives it an explicit one,
         *        @c audio_velocity::reset starts afresh after a teleport.
         */
        audio_velocity& motion() noexcept
        {
            return m_motion;
        }

        /** @brief The instance, while there is one; 0 otherwise. */
        audio_event_handle instance() const noexcept
        {
            return m_instance;
        }

        /** @brief Every setting at once, as the component was built with it and changed since. */
        const config& configuration() const noexcept
        {
            return m_config;
        }

        /** @brief Sets @ref config::spatial, @ref config::play_on_attach and @ref config::allow_fadeout. */
        void set_flags(bool spatial, bool play_on_attach, bool allow_fadeout) noexcept
        {
            m_config.spatial = spatial;
            m_config.play_on_attach = play_on_attach;
            m_config.allow_fadeout = allow_fadeout;
        }

    private:
        // Makes the instance when there is none, with the volume, parameters
        // and attributes held; false when there is no middleware or it has no
        // such event.
        bool ensure_instance();

        config m_config;
        // The middleware of the engine whose scene the owner belongs to, taken
        // in on_attach; null before that, or without one.
        audio_middleware* m_middleware{nullptr};
        audio_event_handle m_instance{0};
        audio_3d_attributes m_attributes;
        audio_velocity m_motion;
        bool m_attached{false};
    };

    /**
     * @brief Reads parameter values written as @c name=value pairs separated
     *        by commas (@c "RPM=1200, Surface=2"), as a scene file holds an
     *        @c audio_event's: spaces around a name or value are dropped, and
     *        a pair with no name or with a value that is not a number is
     *        skipped (logged).
     */
    ALPHA_API std::vector<audio_event_parameter> parse_audio_event_parameters(std::string_view text);

    /** @brief @p parameters as @ref parse_audio_event_parameters reads them back. */
    ALPHA_API std::string format_audio_event_parameters(const std::vector<audio_event_parameter>& parameters);
} // namespace runtime
