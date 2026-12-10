// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_reverb_zone_component.hpp
 * @brief A volume around its node that gives the sound heard inside it a
 *        reverb, blended with its neighbours' at their boundaries, and the
 *        engine's system that drives each bus's reverb from where the
 *        listener stands.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include <core/audio/audio_types.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>

namespace core
{
    struct audio;
    class audio_impulse_response;
} // namespace core

namespace runtime
{
    struct node;
    struct scene_manager;

    /** @brief The shape of an @ref audio_reverb_zone_component's volume, around its node. */
    enum class reverb_zone_shape : std::uint8_t
    {
        box,    ///< @c half_extents along the node's axes
        sphere, ///< @c radius
    };

    /** @brief A reverb's character: the presets, or the zone's own room size, damping and mix. */
    enum class reverb_preset : std::uint8_t
    {
        room,     ///< a small furnished room: short and dull
        hall,     ///< a concert hall: long and bright
        cave,     ///< a cave: long, dark and wet
        arena,    ///< an arena: the longest, open and bright
        bathroom, ///< a tiled bathroom: short, bright and wet
        custom,   ///< the zone's own @c room_size, @c damping and @c mix
    };

    /** @brief A reverb's settings, as @c core::audio_effect_params' reverb fields take them. */
    struct reverb_settings
    {
        float room_size{0.5f};
        float damping{0.5f};
        float mix{0.3f};
    };

    /** @brief The settings of @p preset; a custom preset gives the defaults. */
    ALPHA_API reverb_settings reverb_preset_settings(reverb_preset preset) noexcept;

    /** @brief One zone's settings and how much it counts where the listener is, for @ref blend_reverb. */
    struct weighted_reverb
    {
        reverb_settings settings;
        float weight{0.0f};
    };

    /**
     * @brief The reverb the listener hears among @p zones: each zone's
     *        settings averaged by its weight, the mix scaled down too while
     *        the weights add up to less than one, so it fades to dry
     *        (@c mix 0) outside every zone and changes continuously as the
     *        weights do.
     */
    ALPHA_API reverb_settings blend_reverb(std::span<const weighted_reverb> zones) noexcept;

    /**
     * @brief Gives the space around a node a reverb: inside its box or
     *        sphere the listener hears its preset on its bus's reverb, which
     *        fades out across @c blend_distance beyond the volume and blends
     *        with any other zone the listener is in or near
     *        (@ref reverb_zone_mixer).
     *
     * A zone with an @c impulse_response is a recorded room instead: its
     * bus's convolution reverb (@c core::audio_effect_type::convolution)
     * plays the response at the zone's @c wet_gain times its weight, after
     * its @c pre_delay, and between two such zones with different responses
     * the convolution cross-fades the two by the zones' weights.
     */
    struct ALPHA_API audio_reverb_zone_component
    {
        /** @brief A zone's settings; see the field comments. */
        struct config
        {
            reverb_zone_shape shape{reverb_zone_shape::box};
            core::math::vec3 half_extents{5.0f, 5.0f, 5.0f}; // a box's, along the node's axes
            float radius{5.0f};                              // a sphere's
            float blend_distance{2.0f};                      // how far beyond the volume the zone fades out, in metres
            reverb_preset preset{reverb_preset::room};
            reverb_settings custom{};   // the custom preset's settings
            std::string bus{"effects"}; // the mixer bus whose reverb the zone drives, by name
            // A recorded room in place of the preset (core::audio::load_impulse_response); null for none.
            std::shared_ptr<const core::audio_impulse_response> impulse_response;
            float pre_delay{0.0f}; // seconds before the recorded room's response starts
            float wet_gain{0.5f};  // the recorded room's level inside the zone
        };

        audio_reverb_zone_component() = default;

        explicit audio_reverb_zone_component(config cfg) : m_config{std::move(cfg)} {}

        /** @brief The settings the zone gives: its preset's, or its own for a custom one. */
        reverb_settings settings() const noexcept;

        /**
         * @brief How much the zone counts for a listener at @p listener, the
         *        zone's node at @p world: 1 inside the volume, falling evenly
         *        to 0 at @c blend_distance beyond it (at once without one).
         */
        float weight(const core::math::mat4& world, const core::math::vec3& listener) const noexcept;

        const config& configuration() const noexcept
        {
            return m_config;
        }
        config& configuration() noexcept
        {
            return m_config;
        }

    private:
        config m_config;
    };

    /** @brief The node of @p mixer's active listener among @p scenes' listener components; null for none. */
    ALPHA_API const node* active_listener_node(scene_manager& scenes, const core::audio& mixer);

    /**
     * @brief What drives the buses' reverbs from the reverb zones: one reverb
     *        effect on each bus a zone of a preset names, and one convolution
     *        effect on each bus a zone of an impulse response names, each
     *        added to the bus's chain the first time and taken off once no
     *        such zone names the bus.
     *
     * A convolution plays the two responses that weigh most at the listener
     * at once, each at its zones' weight times their wet gain (scaled down
     * so the weights add up to no more than one), so walking from one
     * recorded room into another cross-fades them; a response that drops out
     * of the two is faded to silence before another takes its place.
     */
    class ALPHA_API reverb_zone_mixer
    {
    public:
        reverb_zone_mixer();
        ~reverb_zone_mixer();
        reverb_zone_mixer(const reverb_zone_mixer&) = delete;
        reverb_zone_mixer& operator=(const reverb_zone_mixer&) = delete;

        /**
         * @brief Sets each named bus's reverb to the blend of @p scenes'
         *        zones that drive it, weighed at @p mixer's active listener,
         *        dry with no listener. Run by the engine's audio stage.
         */
        void update(scene_manager& scenes, core::audio& mixer);

        /** @brief The reverb effect driving bus @p bus, or 0 when none does. */
        std::uint32_t effect_of(core::audio_bus_id bus) const noexcept;

        /** @brief The convolution effect driving bus @p bus, or 0 when none does. */
        std::uint32_t convolution_of(core::audio_bus_id bus) const noexcept;

    private:
        struct state;
        std::unique_ptr<state> m_state;
    };
} // namespace runtime
