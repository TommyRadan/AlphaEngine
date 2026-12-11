// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_types.hpp
 * @brief Lightweight handle and parameter types for @ref core::audio.
 *
 * Split out from audio.hpp (mirroring gpu/handle.hpp and gpu/types.hpp next
 * to gpu/device.hpp) so a caller that only needs to name a voice or fill in
 * playback parameters — such as a component header — does not have to pull
 * in the whole mixer/device declaration.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include <core/audio/audio_attenuation.hpp>
#include <core/audio/audio_spatial.hpp>
#include <core/math/vec3.hpp>

namespace core
{
    struct audio_clip;
    class audio_graph_instance;

    /**
     * @brief Names a bus of @ref audio's mixer: the index @ref audio::add_bus
     *        gave it. A voice mixes into a bus, a bus into its parent, and the
     *        master bus into the device.
     */
    using audio_bus_id = std::uint32_t;

    /** @brief The buses every mixer starts with, children of @ref master. */
    namespace audio_buses
    {
        /** @brief The root: what the device plays. */
        inline constexpr audio_bus_id master = 0;
        inline constexpr audio_bus_id music = 1;
        inline constexpr audio_bus_id effects = 2;
        inline constexpr audio_bus_id voice = 3;
        inline constexpr audio_bus_id ui = 4;
        /** @brief No bus: what a lookup of an unknown name returns. */
        inline constexpr audio_bus_id none = UINT32_MAX;
    } // namespace audio_buses

    /**
     * @brief Opaque handle to one voice in @ref audio's fixed-size mixer pool.
     *
     * Returned by @ref audio::play and used to control that playback (stop,
     * pause, update its gain / pitch / pan / 3D position) for as long as it
     * is still playing. Mirrors @ref core::pool_handle: a default-constructed
     * handle (@c generation == 0) names no voice, and @c generation guards
     * against a handle outliving the voice slot it named — a finished
     * one-shot recycled by a later @ref audio::play reads as invalid rather
     * than aliasing the new sound. Every @ref audio method that takes one is
     * a safe no-op for an invalid or stale handle, which is what lets the
     * whole subsystem degrade to doing nothing when there is no playback
     * device (see @ref audio::init).
     */
    struct audio_voice_id
    {
        std::uint32_t index{0};
        std::uint32_t generation{0};

        bool valid() const noexcept
        {
            return generation != 0;
        }
    };

    /**
     * @brief A ducking rule (@ref audio::add_duck): while the level of the
     *        @ref trigger bus is above @ref threshold_db, the @ref target bus
     *        is turned down by @ref amount_db, easing in over @ref attack
     *        seconds and back out over @ref release seconds once the trigger
     *        falls quiet, as music dips under dialogue.
     */
    struct audio_duck_params
    {
        audio_bus_id target{audio_buses::music};
        audio_bus_id trigger{audio_buses::voice};
        float amount_db{-12.0f};    // the target's gain while fully ducked, in decibels (0 or less)
        float threshold_db{-40.0f}; // the trigger's peak level, in decibels of full scale, it ducks above
        float attack{0.05f};        // seconds to duck most of the way
        float release{0.5f};        // seconds to come back most of the way
    };

    /**
     * @brief A mixer snapshot: the volume and mute of some buses, which
     *        @ref audio::apply_snapshot blends the mixer to. A bus it does not
     *        name keeps what it has.
     */
    struct audio_snapshot
    {
        struct bus_state
        {
            audio_bus_id bus{audio_buses::master};
            float volume{1.0f};
            bool muted{false};
        };
        std::vector<bus_state> buses;
    };

    /** @brief Names a ducking rule @ref audio::add_duck added; 0 names none. */
    using audio_duck_id = std::uint32_t;

    /** @brief Names an effect @ref audio::add_effect put on a bus; 0 names none. */
    using audio_effect_id = std::uint32_t;

    /** @brief Names a concurrency group @ref audio::define_concurrency defined; 0 names none. */
    using audio_concurrency_id = std::uint32_t;

    /**
     * @brief What a limit on how many voices play at once (a concurrency
     *        group's, or a clip's, @ref audio_play_params::clip_limit) does
     *        with a voice that would go past it: stop one of those playing,
     *        which fades out over a block, or refuse the new one.
     *
     * Every rule but @ref steal_oldest refuses the new voice instead when it
     * would itself be the one chosen: quieter, farther or of a lower priority
     * than every voice the limit holds.
     */
    enum class audio_limit_rule : std::uint8_t
    {
        steal_oldest,          // stop the voice that started first
        steal_quietest,        // stop the least audible voice at the active listener
        steal_farthest,        // stop the voice farthest from the active listener (a non-spatial one is at 0)
        steal_lowest_priority, // stop the voice of the lowest priority, the oldest of those
        refuse,                // play nothing
    };

    /** @brief The name of @p rule as scene files and scripts write it. */
    constexpr std::string_view to_string(audio_limit_rule rule) noexcept
    {
        switch (rule)
        {
        case audio_limit_rule::steal_oldest:
            return "oldest";
        case audio_limit_rule::steal_quietest:
            return "quietest";
        case audio_limit_rule::steal_farthest:
            return "farthest";
        case audio_limit_rule::steal_lowest_priority:
            return "lowest_priority";
        case audio_limit_rule::refuse:
            return "refuse";
        }
        return "oldest";
    }

    /** @brief The rule @p name names (see @ref to_string), or @c std::nullopt. */
    constexpr std::optional<audio_limit_rule> audio_limit_rule_from_string(std::string_view name) noexcept
    {
        for (const audio_limit_rule rule : {audio_limit_rule::steal_oldest,
                                            audio_limit_rule::steal_quietest,
                                            audio_limit_rule::steal_farthest,
                                            audio_limit_rule::steal_lowest_priority,
                                            audio_limit_rule::refuse})
        {
            if (to_string(rule) == name)
            {
                return rule;
            }
        }
        return std::nullopt;
    }

    /**
     * @brief A concurrency group (@ref audio::define_concurrency): at most
     *        @ref max_voices of the voices played in it at once, real or
     *        virtual, and what @ref rule does with one more.
     */
    struct audio_concurrency
    {
        std::uint32_t max_voices{8};
        audio_limit_rule rule{audio_limit_rule::steal_oldest};
    };

    /**
     * @brief The voices @ref audio plays: those holding a slot of the mix
     *        (@ref real) and those silent and keeping their place until one
     *        frees up (@ref virtualized).
     */
    struct audio_voice_counts
    {
        std::size_t real{0};
        std::size_t virtualized{0};
    };

    /**
     * @brief Parameters for one @ref audio::play call.
     *
     * A non-spatial voice (@ref spatial false) uses @ref gain and @ref pan
     * directly. A spatial one is mixed against the active listener instead
     * (see @ref audio_listener_component): @ref position, @ref min_distance,
     * @ref max_distance, @ref rolloff, @ref curve and @ref curve_points feed
     * the distance attenuation (@ref audio_attenuation) and the placement
     * computed for every block the mix renders, stereo panning or, with
     * @ref audio_spatialization::hrtf and a mono @ref clip, the head model
     * (core/audio/audio_hrtf.hpp); @ref pan is then unused. A spatial voice mixed with no listener attached plays
     * silently (its playback position still advances) rather than guessing
     * a placement.
     */
    struct audio_play_params
    {
        std::shared_ptr<audio_clip> clip;
        // A procedural sound (core/audio/audio_graph_voice.hpp) the voice plays in place of a clip, until it is
        // stopped or reaches its stop frame; its pitch is unused.
        std::shared_ptr<audio_graph_instance> graph;
        float gain{1.0f};
        float pitch{1.0f}; // playback-rate multiplier: 1 = the clip's original speed and pitch
        bool loop{false};
        // Whether the voice plays at real time whatever the game's time scale (audio::set_time_scale): a tool's
        // audition while the game is held, a pause menu's sounds. Otherwise it slows, speeds up and, at 0, holds its
        // place in silence with the game.
        bool unscaled{false};

        float pan{0.0f}; // -1 (left) .. 1 (right); only used when !spatial
        // The share of the voice sent to the low-frequency channel of a layout that has one (5.1, 7.1), 0 to 1.
        float lfe_send{0.0f};

        bool spatial{false};
        core::math::vec3 position{};
        float min_distance{1.0f};  // full volume at or inside this distance
        float max_distance{50.0f}; // silent at or beyond this distance
        float rolloff{1.0f};       // shapes the falloff curve between the two distances; 1 is linear
        audio_distance_curve curve{audio_distance_curve::linear}; // the falloff's shape
        std::vector<audio_curve_point> curve_points;              // a custom curve's, at most k_max_audio_curve_points
        // A spatial voice's velocity, for Doppler, and its facing, for its cone (a unit vector; zero for none), both
        // in the mix's frame, and how it is shaped besides its distance curve (core/audio/audio_spatial.hpp).
        core::math::vec3 velocity{};
        core::math::vec3 direction{};
        audio_spatial_shape shape{};

        audio_bus_id bus{audio_buses::master}; // the bus the voice mixes into

        // Voice management (see audio::play): how much the voice matters, 0 to 255, weighed by how audible it is
        // when the mix chooses which voices are real; the concurrency group it plays in (0 for none); at most how
        // many voices of this clip play at once (0 for no limit) and what a voice past that does.
        std::uint8_t priority{128};
        audio_concurrency_id concurrency{0};
        std::uint32_t clip_limit{0};
        audio_limit_rule clip_limit_rule{audio_limit_rule::steal_oldest};

        // Where in the clip the voice starts, in seconds of the clip (a looping voice's taken modulo its length).
        double start_offset{0.0};

        // The frame of the mix's clock (audio::mix_frame) the voice starts on, silent and holding its place until
        // then (0, or a frame already passed: the next block the mix renders), and the one it ends on (0 for none).
        std::uint64_t start_frame{0};
        std::uint64_t stop_frame{0};
    };
} // namespace core
