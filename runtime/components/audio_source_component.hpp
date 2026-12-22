// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_source_component.hpp
 * @brief Component that plays a clip at its node's position.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <core/audio/audio_attenuation.hpp>
#include <core/audio/audio_types.hpp>
#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <runtime/components/audio_velocity.hpp>
#include <runtime/sound_player.hpp>

namespace core
{
    struct audio;
    struct audio_clip;
    struct audio_graph_program;
} // namespace core

namespace assets
{
    struct sound_container;
} // namespace assets

namespace runtime
{
    struct node;
    class wind_system;

    /** @brief The gain and low-pass cutoff an occlusion gives a voice (@c core::audio::set_occlusion). */
    struct occlusion_shaping
    {
        float gain{1.0f};
        float cutoff{20000.0f};
    };

    /**
     * @brief The shaping of a voice @p amount occluded (0 to 1), when fully
     *        occluded it is @p gain_db quieter and low-passed at @p cutoff:
     *        the gain falls evenly in decibels and the cutoff evenly in
     *        octaves from open as the amount grows.
     */
    ALPHA_API occlusion_shaping shape_occlusion(float amount, float gain_db, float cutoff) noexcept;

    /**
     * @brief Gives a node a sound source: a clip plus how it plays.
     *
     * Wraps one @c core::audio voice (@ref core::audio_voice_id), started by
     * @ref play (directly, or automatically on attach when
     * @ref config::play_on_attach is set) and stopped by @ref stop or
     * @ref on_destroy. @ref sync, which the engine's audio stage runs once
     * per frame after the transforms have settled, tracks the node's world
     * position, which a @ref config::spatial source's voice is mixed against
     * (distance attenuation and stereo panning from the active listener, see
     * @c audio_listener_component); a non-spatial source ignores the node's
     * position and plays at a fixed 2D @ref config::pan instead.
     *
     * The voice handle needs no heap indirection for address stability (it
     * is a plain value, like @c core::pool_handle), so unlike
     * @c camera_component / @c mesh_component this component owns no
     * @c unique_ptr.
     */
    struct ALPHA_API audio_source_component
    {
        /** @brief How a source plays; see the field comments. */
        struct config
        {
            std::shared_ptr<core::audio_clip> clip;
            // A sound container (assets/sound_container.hpp) the source plays in place of the clip when set,
            // through the engine's sound player (runtime/sound_player.hpp).
            std::shared_ptr<const assets::sound_container> sound;
            // A procedural sound (assets/audio_graph.hpp) the source plays in place of its clip and sound when set,
            // its parameters the source's (set_parameter) and its triggers fired through trigger.
            std::shared_ptr<const core::audio_graph_program> graph;
            float gain{1.0f};
            float pitch{1.0f}; // playback-rate multiplier; 1 = the clip's original speed and pitch
            bool loop{false};
            bool play_on_attach{false};

            float pan{0.0f};      // -1 (left) .. 1 (right); only used when !spatial
            float lfe_send{0.0f}; // the share sent to the low-frequency channel of a 5.1 or 7.1 layout, 0 to 1

            bool spatial{false};
            float min_distance{1.0f};  // full volume at or inside this distance
            float max_distance{50.0f}; // silent at or beyond this distance
            float rolloff{1.0f};       // shapes the falloff curve between the two distances; 1 is linear
            // the falloff's shape (core::audio_attenuation)
            core::audio_distance_curve curve{core::audio_distance_curve::linear};
            std::vector<core::audio_curve_point> curve_points; // a custom curve's, by distance

            // Occlusion (runtime/components/audio_occlusion.hpp), in a build with physics: how far the bodies
            // between the listener and a spatial source muffle it.
            bool occlusion{true};                        // whether bodies in the way muffle the source
            float occlusion_gain_db{-12.0f};             // the gain when fully occluded, in decibels (0 or less)
            float occlusion_cutoff{800.0f};              // the low-pass cutoff when fully occluded, in Hz
            float occlusion_radius{0.3f};                // how far off the source the four outer rays aim, in metres
            std::uint32_t occlusion_layers{0xffffffffu}; // the collision layers whose bodies occlude
            float occlusion_time{0.15f};                 // seconds to ease most of the way to a new occlusion

            std::string bus{"master"}; // the mixer bus the source plays into, by name (core::audio::find_bus)

            // How much the source matters, 0 to 255, when the mixer chooses which voices are real
            // (core::audio_play_params::priority), and the concurrency group it plays in, by name
            // (core::audio::define_concurrency; empty for none).
            std::uint8_t priority{128};
            std::string concurrency;
            // How a spatial source sounds besides its distance curve (core/audio/audio_spatial.hpp): how strongly its
            // and the listener's velocities shift its pitch (0, the default: no Doppler; 1 as in air); its directivity,
            // full within the inner cone around the node's forward axis (+X) and outer_gain and a low-pass at
            // outer_cutoff beyond the outer one, the cones' full widths in degrees (360: all around); its size, a
            // radius in metres within which it sounds all around the listener (0: a point); and the air's absorption, a
            // low-pass falling to air_absorption_cutoff at air_absorption_distance metres (20000 Hz: none).
            float doppler{0.0f};
            float cone_inner_angle{360.0f};
            float cone_outer_angle{360.0f};
            float cone_outer_gain{1.0f};
            float cone_outer_cutoff{20000.0f};
            float spread{0.0f};
            float air_absorption_cutoff{20000.0f};
            float air_absorption_distance{100.0f};
            // How the source follows the scenes' wind (runtime/wind.hpp) where its node stands: how much of its gain
            // comes and goes with the wind's level (0, the default: none of it; 1: silent in the calm, its gain at 20
            // metres a second), and the parameter of its sound's blends or audio graph the level drives, by name
            // (empty for none).
            float wind_gain{0.0f};
            std::string wind_parameter;
        };

        /** @brief Empty component — plays nothing until @ref set_clip / a new @ref config is applied. */
        audio_source_component() = default;

        explicit audio_source_component(config cfg);

        /** @brief Records the node's starting position and, if @ref config::play_on_attach, starts playback. */
        void on_attach(node& owner);

        /**
         * @brief Tracks @p owner's world position, facing and velocity (over the
         *        @p delta_seconds of real time since the last sync; see
         *        @ref audio_velocity_tracker) for a spatial source's next mix.
         *        Run by the engine's audio stage.
         */
        void sync(node& owner, double delta_seconds = 0.0);

        /** @brief Stops playback. */
        void on_destroy();

        /**
         * @brief Pauses playback when the owning node is disabled and
         *        resumes it when re-enabled. A source with nothing playing
         *        is unaffected either way.
         *
         * Called by @ref node::set_active.
         */
        void on_active_changed(node& owner, bool active);

        /**
         * @brief Starts (or restarts) playback of @ref config::graph when set, else of @ref config::sound, else of
         *        @ref config::clip. No-op if it has none, or before the component is attached to a node of a scene
         *        with an audio mixer (see @ref on_attach).
         */
        void play();

        /** @brief Stops playback. No-op if nothing is playing. */
        void stop();

        /** @brief Whether this source's voice, or its sound's instance, is still playing (or paused). */
        bool is_playing() const;

        void set_clip(std::shared_ptr<core::audio_clip> clip) noexcept
        {
            m_config.clip = std::move(clip);
        }
        const std::shared_ptr<core::audio_clip>& clip() const noexcept
        {
            return m_config.clip;
        }

        /** @brief Changes gain, live if a voice is currently playing. */
        void set_gain(float gain);
        float gain() const noexcept
        {
            return m_config.gain;
        }

        /**
         * @brief Sets how much of the gain comes and goes with the wind's
         *        level where the node stands, 0 to 1 (@ref config::wind_gain),
         *        live if a voice is currently playing; @ref gain stays what
         *        it was set to.
         */
        void set_wind_gain(float share);

        /**
         * @brief Names the parameter of the source's sound's blends, or of its
         *        audio graph, that the wind's level drives from the next
         *        @ref sync on; empty for none.
         */
        void set_wind_parameter(std::string name);

        /** @brief The wind's level where the node stood at the last @ref sync, 0 to 1; 0 while the source follows none
         *         of it. */
        float wind_level() const noexcept
        {
            return m_wind_level;
        }

        /** @brief Changes the playback-rate multiplier, live if a voice is currently playing. */
        void set_pitch(float pitch);
        float pitch() const noexcept
        {
            return m_config.pitch;
        }

        /** @brief Changes the 2D pan (unused while @ref is_spatial), live if a voice is currently playing. */
        void set_pan(float pan);
        float pan() const noexcept
        {
            return m_config.pan;
        }

        /** @brief Changes the share sent to the low-frequency channel (0 to 1), live if a voice is currently playing.
         */
        void set_lfe_send(float send);
        float lfe_send() const noexcept
        {
            return m_config.lfe_send;
        }

        void set_loop(bool loop) noexcept
        {
            m_config.loop = loop;
        }
        bool loop() const noexcept
        {
            return m_config.loop;
        }

        /**
         * @brief Sets the mixer bus the source plays into, by name; moves a
         *        playing voice there. An unknown name plays into the master
         *        bus (logged once the source plays).
         */
        void set_bus(std::string bus);
        const std::string& bus() const noexcept
        {
            return m_config.bus;
        }

        bool is_spatial() const noexcept
        {
            return m_config.spatial;
        }

        /** @brief Changes the priority (0 to 255), live if a voice is currently playing. */
        void set_priority(std::uint8_t priority);
        std::uint8_t priority() const noexcept
        {
            return m_config.priority;
        }

        /**
         * @brief Sets the concurrency group the source plays in, by name, from
         *        its next @ref play; empty for none. An unknown name plays in
         *        none (logged once the source plays).
         */
        void set_concurrency(std::string group) noexcept
        {
            m_config.concurrency = std::move(group);
        }
        const std::string& concurrency() const noexcept
        {
            return m_config.concurrency;
        }

        /** @brief Whether the source's voice plays virtually: silent while more important voices hold the mix. */
        bool is_virtual() const;

        /** @brief Sets the sound container the source plays in place of its clip from its next @ref play; null for
         * none. */
        void set_sound(std::shared_ptr<const assets::sound_container> sound) noexcept
        {
            m_config.sound = std::move(sound);
        }
        const std::shared_ptr<const assets::sound_container>& sound() const noexcept
        {
            return m_config.sound;
        }

        /**
         * @brief Plays @p sound now as this source plays (its position, gain,
         *        distance curve, bus, priority, parameters and switches),
         *        replacing what it plays, without making it the source's own
         *        sound. A sequence's audio key that names a sound plays it so.
         */
        void play_sound(const std::shared_ptr<const assets::sound_container>& sound);

        /** @brief Sets the audio graph the source plays in place of its clip and sound from its next @ref play; null
         * for none. */
        void set_graph(std::shared_ptr<const core::audio_graph_program> graph) noexcept
        {
            m_config.graph = std::move(graph);
        }
        const std::shared_ptr<const core::audio_graph_program>& graph() const noexcept
        {
            return m_config.graph;
        }

        /** @brief Fires the trigger @p name of the audio graph the source plays; nothing without one of that name. */
        void trigger(const std::string& name);

        /**
         * @brief Sets the value of the parameter @p name the source's sound's blends, or its audio graph, read, live
         *        while it plays.
         */
        void set_parameter(const std::string& name, float value);

        /** @brief The value of the blend parameter @p name set on the source; 0 when unset. */
        float parameter(const std::string& name) const;

        /** @brief Sets the source's own value of the switch @p name, which its sound's switches read from their next
         * choice. */
        void set_switch(const std::string& name, const std::string& value);

        /**
         * @brief Changes the distances and rolloff of the distance curve,
         *        live if a voice is currently playing; the curve keeps its shape.
         */
        void set_attenuation(float min_distance, float max_distance, float rolloff);

        /**
         * @brief Changes the distance curve's shape and, for a custom one, its
         *        points (at most @c core::k_max_audio_curve_points, the rest
         *        dropped), live if a voice is currently playing.
         */
        void set_distance_curve(core::audio_distance_curve curve, std::vector<core::audio_curve_point> points = {});

        /** @brief The distance attenuation a voice of this source plays with, as the mixer takes it. */
        core::audio_attenuation attenuation() const;

        /** @brief Changes how the source is occluded (the @c occlusion fields of @ref config); takes effect next frame.
         */
        void set_occlusion(
            bool enabled, float gain_db, float cutoff, float radius, std::uint32_t layers, float ease_seconds) noexcept;

        /**
         * @brief Eases the source's occlusion towards @p target (0: open, 1:
         *        every ray blocked) by @p delta_seconds and hands the gain
         *        and cutoff it gives to the playing voice. Run by the engine's
         *        audio stage (@c runtime::update_audio_occlusion).
         */
        void apply_occlusion(float target, float delta_seconds);

        /** @brief How occluded the source is now, 0 (open) to 1, as the last @ref apply_occlusion eased it. */
        float occlusion_amount() const noexcept
        {
            return m_occlusion;
        }

        /** @brief Sets how strongly velocities shift the source's pitch (0: no Doppler), live while it plays. */
        void set_doppler(float factor);

        /**
         * @brief Sets the source's directivity: the inner and outer cones' full
         *        widths in degrees around the node's forward axis, and the gain
         *        and low-pass cutoff beyond the outer one, live while it plays.
         */
        void set_cone(float inner_degrees, float outer_degrees, float outer_gain, float outer_cutoff);

        /** @brief Sets the source's radius, within which it sounds all around the listener, live while it plays. */
        void set_spread(float radius);

        /**
         * @brief Sets the air's absorption of the source: the low-pass cutoff
         *        reached at @p distance metres (20000 Hz for none), live while
         *        it plays.
         */
        void set_air_absorption(float cutoff, float distance);

        /** @brief How the source's voice is shaped besides its distance curve, as the mixer takes it. */
        core::audio_spatial_shape spatial_shape() const;

        /** @brief Reports @p velocity, in metres a second, for Doppler from now on in place of the measured one. */
        void set_velocity(const core::math::vec3& velocity) noexcept
        {
            m_velocity.set_explicit(velocity);
        }

        /** @brief Measures the velocity again from the node's movement. */
        void clear_velocity() noexcept
        {
            m_velocity.clear_explicit();
        }

        /** @brief Forgets the last position, so a teleport does not read as a burst of speed. */
        void reset_velocity() noexcept
        {
            m_velocity.reset();
        }

        /** @brief The velocity the last @ref sync handed the voice. */
        const core::math::vec3& velocity() const noexcept
        {
            return m_velocity.velocity();
        }

        /**
         * @brief The playback-rate ratio Doppler gives the source's voice now
         *        (@c core::audio::doppler_rate); 1 with nothing playing.
         */
        float doppler_rate() const;

        /**
         * @brief Plays the source from @p position, at @p gain and low-passed at
         *        @p cutoff in place of its occlusion's, until
         *        @ref clear_propagation: how the engine's sound propagation
         *        (runtime/components/audio_propagation.hpp) places a source in
         *        another room than the listener, @p apparent being where its
         *        sound seems to come from and @p weight how much of it comes
         *        through the portals rather than the wall.
         */
        void set_propagation(const core::math::dvec3& position,
                             float gain,
                             float cutoff,
                             const core::math::dvec3& apparent,
                             float weight);

        /** @brief Plays the source from its node again, shaped by its occlusion alone. */
        void clear_propagation();

        /** @brief How much of the source comes through portals, 0 to 1, as the propagation eased it; 0 without. */
        float propagation_weight() const noexcept
        {
            return m_propagated ? m_propagation_weight : 0.0f;
        }

        /** @brief Where the source seems to come from: its path's point on the listener's side, or its node. */
        const core::math::dvec3& apparent_position() const noexcept
        {
            return m_propagated ? m_apparent : m_position;
        }

        /** @brief Whether the engine's sound propagation places the source now. */
        bool is_propagated() const noexcept
        {
            return m_propagated;
        }

        /** @brief The node's world position the last @ref sync took, which a spatial voice plays at. */
        const core::math::dvec3& position() const noexcept
        {
            return m_position;
        }

        /** @brief Every setting at once, as the component was built with it and changed since. */
        const config& configuration() const noexcept
        {
            return m_config;
        }

    private:
        // The play parameters of a voice or sound of this source, from its settings.
        core::audio_play_params play_params(const core::audio& audio) const;

        // Takes the wind's level at the node and hands it to what follows it.
        void follow_wind();
        // The gain a voice plays at: the source's, by the wind's level as wind_gain says.
        float played_gain() const noexcept;
        // Hands a playing voice or sound that gain.
        void post_gain();

        config m_config;
        // The mixer of the engine whose scene the owner belongs to, taken in
        // on_attach; null before that, or without one.
        core::audio* m_audio{nullptr};
        core::audio_voice_id m_voice;
        // The engine's sound player, taken in on_attach, the instance of a
        // sound playing, and the parameters and switches it plays with.
        sound_player* m_sounds{nullptr};
        // The engine's wind, taken in on_attach, its level at the last sync and whether what follows it has it.
        const wind_system* m_wind{nullptr};
        float m_wind_level{0.0f};
        bool m_wind_posted{false};
        sound_instance_id m_instance;
        sound_controls m_controls;
        core::math::dvec3 m_position;
        // The node's forward axis as the last sync found it, and its velocity.
        core::math::vec3 m_direction{1.0f, 0.0f, 0.0f};
        audio_velocity_tracker m_velocity;
        // Hands a playing voice or sound the shape the settings give.
        void post_shape();
        // Where the sound propagation plays the source from, where it seems to come from and how much of it comes
        // through portals, while it does.
        bool m_propagated{false};
        core::math::dvec3 m_propagated_position{};
        core::math::dvec3 m_apparent{};
        float m_propagation_weight{0.0f};
        // The occlusion eased to so far, and the one last handed to the voice (-1 for none yet).
        float m_occlusion{0.0f};
        float m_posted_occlusion{-1.0f};
    };
} // namespace runtime
