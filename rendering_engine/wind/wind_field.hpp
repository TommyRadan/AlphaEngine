// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file wind_field.hpp
 * @brief The wind of a scene: its settings, the zones that change it, and
 *        its velocity at a point and a time, on the CPU and as the block
 *        the shaders sample, with no device.
 *
 * The wind blows along a direction in the world's XY plane at a speed given
 * 10 metres above the ground, and faster the higher, by the power law of the
 * air near the ground. Gusts, two octaves of a smooth noise over the plane
 * that travel with the wind, speed it up and slow it down and turn it to
 * either side. Zones (@ref wind_zone) then scale it and turn it further.
 *
 * With @c d how far the wind has carried its gusts, @c n and @c m the
 * noise's two channels in [-1, 1], and @c h the height above the ground held
 * between 1 and 1000 metres, the wind at a point @c p blows at
 *
 *     speed (1 + gust_strength n((p - d) / gust_size)) (h / 10)^height_exponent
 *
 * turned from its direction by @c gust_turn m((p - d) / gust_size) degrees.
 * Under settings that do not change @c d is the wind's velocity times the
 * time, so the wind is a function of the settings, the point and the time
 * alone, whatever the frame rate. A change of the settings
 * (@ref wind_field::set) starts from where the gusts are.
 *
 * The noise, the profile and the zones are defined once, in
 * @c shaders/include/wind_field.hlsli, which the shaders and this file's
 * implementation both compile: @ref wind_at and a shader that samples the
 * @ref wind_block of the same time agree up to the precision of a float.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>

namespace rendering_engine
{
    /** @brief The wind of a scene, before its zones (see the file comment). */
    struct wind_settings
    {
        /** @brief The way the wind blows towards, in the world's XY plane, of any length but 0. */
        core::math::vec2 direction{1.0f, 0.0f};

        /** @brief Its speed 10 metres above the ground, in metres per second. */
        float speed{5.0f};

        /** @brief The share of its speed the gusts add and take at most, from 0 (steady) to 1 (from calm to twice as
         * strong). */
        float gust_strength{0.4f};

        /** @brief The distance from one gust to the next, in metres; at least 1. Changing it draws other gusts. */
        float gust_size{40.0f};

        /** @brief How far the gusts turn the wind to either side at most, in degrees. */
        float gust_turn{15.0f};

        /** @brief How fast the speed grows with the height above the ground: 0 not at all, 0.14 over open land, 0.3
         * over a town. */
        float height_exponent{0.14f};

        /** @brief The world height of the ground, in metres. */
        float ground_height{0.0f};

        /** @brief Which gusts blow: the same seed gives the same ones. */
        std::uint32_t seed{1};

        friend bool operator==(const wind_settings&, const wind_settings&) = default;
    };

    /** @brief A volume that scales and turns the wind in it: a box with rounded edges, a box without a radius and a
     *         sphere without extents. */
    struct wind_zone
    {
        /** @brief Its centre in the world. */
        core::math::dvec3 center{};

        /** @brief The box's turn in the world. */
        core::math::quat rotation{};

        /** @brief The box's half extents along its own axes, in metres. */
        core::math::vec3 half_extents{0.0f, 0.0f, 0.0f};

        /** @brief How far the volume reaches beyond the box, in metres: a sphere's radius. */
        float radius{0.0f};

        /** @brief The distance beyond the volume over which the zone eases out, in metres; 0 ends it at once. */
        float falloff{0.0f};

        /** @brief What the wind's speed is multiplied by in it: 0 for calm. */
        float scale{1.0f};

        /** @brief How far the wind is turned in it, in degrees from +X towards +Y. */
        float turn{0.0f};
    };

    /** @brief The zones a @ref wind_block holds. */
    inline constexpr std::size_t wind_block_zones = 8;

    /**
     * @brief The wind as the shaders read it (@c WindBlock of
     *        @c shaders/include/wind.hlsli, byte for byte): every member a
     *        vec4, all zero while the scene has no wind.
     */
    struct wind_block
    {
        /** @brief One @ref wind_zone, in render space. */
        struct zone
        {
            core::math::vec4 center_radius{0.0f};
            core::math::vec4 extents_falloff{0.0f};
            core::math::vec4 rotation{0.0f};
            core::math::vec4 effect{0.0f};
        };

        /** @brief xy the unit direction, z the speed, w the gusts' strength. */
        core::math::vec4 direction{0.0f};
        /** @brief The offsets of the gust noise's two octaves. */
        core::math::vec4 offsets{0.0f};
        /** @brief x one over the gusts' size, y their turn in radians, z the height exponent, w the ground's height
         * in render space. */
        core::math::vec4 shape{0.0f};
        /** @brief x 1 while the scene has a wind, y the zones held, z the seed; w unused. */
        core::math::vec4 state{0.0f};
        std::array<zone, wind_block_zones> zones{};
    };
    static_assert(sizeof(wind_block) == 576, "wind_block must match include/wind.hlsli's WindBlock");
    static_assert(offsetof(wind_block, zones) == 64);

    /** @brief The wind of a scene over time: its settings, how far it has carried its gusts, and its zones. */
    struct ALPHA_API wind_field
    {
        /** @brief The zones that change it; a point takes every one it is in or near. */
        std::vector<wind_zone> zones;

        /** @brief Whether the scene has a wind; without one it is calm everywhere. */
        bool active() const noexcept
        {
            return m_active;
        }

        /** @brief The settings it blows by, or last blew by. */
        const wind_settings& settings() const noexcept
        {
            return m_settings;
        }

        /**
         * @brief Blows by @p settings from @p time (seconds) on. The gusts of
         *        a wind that blows go on from where they are, so one that
         *        turns or freshens does not jump; a wind that starts takes
         *        the ones it would have by now, had it blown since time 0.
         *        Values out of range are held to it and a direction without
         *        a length is +X.
         */
        void set(const wind_settings& settings, double time) noexcept;

        /** @brief Leaves the scene without a wind. */
        void stop() noexcept
        {
            m_active = false;
        }

        /** @brief How far the wind has carried its gusts at @p time, in metres along world X and Y. */
        core::math::dvec3 drift(double time) const noexcept;

    private:
        bool m_active{false};
        wind_settings m_settings{};
        // How far the gusts were carried when the settings last changed, and when that was.
        core::math::dvec3 m_drift{};
        double m_since{0.0};
    };

    /** @brief The wind's velocity at the world point @p position at @p time seconds, in metres per second; 0 without a
     *         wind. */
    ALPHA_API core::math::vec3 wind_at(const wind_field& field, const core::math::dvec3& position, double time);

    /** @brief The speed of a wind of level 1 (@ref wind_level), in metres per second: a gale's. */
    inline constexpr float wind_full_speed = 20.0f;

    /** @brief How strongly a wind of @p velocity blows, from 0 (calm) to 1 (at @ref wind_full_speed or faster): what a
     *         sound follows. */
    ALPHA_API float wind_level(const core::math::vec3& velocity) noexcept;

    /**
     * @brief The wind's velocity @p height metres above the ground without
     *        its gusts and zones: what carries something as large as the
     *        clouds. 0 without a wind.
     */
    ALPHA_API core::math::vec2 mean_wind(const wind_field& field, float height) noexcept;

    /**
     * @brief The block the shaders sample @p field through at @p time, in the
     *        render space of @p render_origin, with the zones nearest to the
     *        render-space point @p camera when it has more than
     *        @ref wind_block_zones. All zero without a wind.
     */
    ALPHA_API wind_block pack_wind_block(const wind_field& field,
                                         double time,
                                         const core::math::dvec3& render_origin,
                                         const core::math::vec3& camera);

    /** @brief The velocity a shader finds in @p block at the render-space point @p position: the shaders' own function,
     *         run on the CPU. */
    ALPHA_API core::math::vec3 sample_wind_block(const wind_block& block, const core::math::vec3& position);
} // namespace rendering_engine
