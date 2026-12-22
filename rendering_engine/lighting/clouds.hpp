// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file clouds.hpp
 * @brief Volumetric clouds: their settings, the tileable noise their shape
 *        is carved from, the light that reaches them, and the GPU block the
 *        cloud pass marches them with.
 *
 * The clouds are a layer of the sky between two heights above the ground,
 * on the planet's curvature, whose density is the coverage of a 2D weather
 * map carved by a tileable 3D noise of Perlin-Worley and Worley octaves
 * (the shape) and eroded at its edges by a finer Worley noise (the
 * detail), after Schneider's "The Real-Time Volumetric Cloudscapes of
 * Horizon Zero Dawn". The noise is generated here, on the CPU and over
 * the job pool, and uploaded once; the cloud pass
 * (@c passes/volumetric_clouds_pass.hpp) marches the layer through it at a
 * quarter of the view's resolution, lit by the sun as it reaches the
 * clouds and by the sky around them, both computed here from the view's
 * atmosphere when one is drawn.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>

namespace core
{
    struct job_pool;
}

namespace rendering_engine
{
    struct atmosphere_view;
    struct view_lights;
    struct wind_field;

    /**
     * @brief The scene's cloud layer, set with @ref renderer::set_clouds.
     *
     * Distances are metres; the layer's heights are above the ground (the
     * atmosphere's @ref atmosphere_settings::ground_height while one is
     * drawn, world height 0 otherwise).
     */
    struct cloud_settings
    {
        /** @brief Whether the clouds are drawn. */
        bool enabled{false};

        /** @brief The layer's base above the ground. */
        float bottom{1500.0f};

        /** @brief The layer's thickness. */
        float thickness{2500.0f};

        /** @brief How much of the sky the clouds cover, from 0 (clear) to 1 (overcast). */
        float coverage{0.35f};

        /** @brief The clouds' extinction per metre at full density. */
        float density{0.008f};

        /** @brief The span, in metres, of one tile of the shape noise. */
        float shape_scale{9000.0f};

        /** @brief The span of one tile of the detail noise. */
        float detail_scale{1600.0f};

        /** @brief The span of one tile of the weather map. */
        float weather_scale{40000.0f};

        /** @brief How deep the detail noise erodes the clouds' edges, from 0 to 1. */
        float detail_strength{0.35f};

        /**
         * @brief The wind that carries the clouds, in metres per second
         *        along world X and Y, while the scene has none of its own
         *        (@ref cloud_drift).
         */
        core::math::vec2 wind{12.0f, 4.0f};

        /** @brief The anisotropy of the forward and the backward scattering lobes. */
        float forward_scattering{0.6f};
        float back_scattering{-0.3f};

        /** @brief The backward lobe's share of the phase function, from 0 to 1. */
        float back_weight{0.25f};

        /** @brief The sky light's strength on the clouds. */
        float ambient_strength{1.0f};

        /**
         * @brief The distance over which the clouds fade into the sky by e,
         *        which stands for the air in front of them.
         *
         * An atmosphere's @ref atmosphere_settings::aerial_perspective is
         * that air, so the clouds are seen through it instead and this has
         * no effect.
         */
        float fade_distance{40000.0f};

        /**
         * @brief How far along a view ray the layer is marched. Seen through
         *        an aerial perspective, the clouds thin out over the last
         *        quarter of it.
         */
        float max_distance{60000.0f};

        /** @brief The steps of a view ray's march, and of the march toward the sun from each. */
        uint32_t steps{48};
        uint32_t light_steps{6};
    };

    /** @brief Whether two settings describe the same clouds (every field equal). */
    ALPHA_API bool operator==(const cloud_settings& a, const cloud_settings& b) noexcept;

    /**
     * @brief The tileable Worley (cellular) noise of @p cells cells per side
     *        at @p p, a point of the unit cube that wraps: one minus the
     *        distance to the nearest of one feature point per cell, in cell
     *        units and clamped to [0, 1], so it is 1 at a feature point.
     */
    ALPHA_API float tileable_worley(const core::math::vec3& p, uint32_t cells, uint32_t seed) noexcept;

    /**
     * @brief Tileable gradient (Perlin) noise of period @p period at @p p, a
     *        point of the unit cube that wraps, in [0, 1].
     */
    ALPHA_API float tileable_perlin(const core::math::vec3& p, uint32_t period, uint32_t seed) noexcept;

    /** @brief A cube of RGBA8 texels, @ref size on each side, rows of x, then y, then z slices. */
    struct cloud_noise_volume
    {
        uint32_t size{0};
        std::vector<uint8_t> texels;
    };

    /**
     * @brief The shape noise: Perlin-Worley in red (low-frequency Perlin
     *        fBm remapped by Worley fBm, the billows) and Worley fBm at
     *        three rising frequencies in green, blue and alpha, which the
     *        march sums into the low-frequency fBm that carves the red.
     *        Tileable on every axis; its slices spread over @p jobs.
     */
    ALPHA_API cloud_noise_volume generate_cloud_shape_noise(uint32_t size, core::job_pool* jobs = nullptr);

    /**
     * @brief The detail noise: Worley fBm at three rising frequencies in
     *        red, green and blue (alpha 255), which erodes the clouds'
     *        edges. Tileable on every axis.
     */
    ALPHA_API cloud_noise_volume generate_cloud_detail_noise(uint32_t size, core::job_pool* jobs = nullptr);

    /**
     * @brief The weather map: a tileable 2D field, @p size squared RGBA8
     *        texels, whose red is where clouds may form (Perlin fBm, the
     *        march raises it by the coverage) and green the share of a
     *        cloud's height its column reaches.
     */
    ALPHA_API std::vector<uint8_t> generate_cloud_weather(uint32_t size, core::job_pool* jobs = nullptr);

    /** @brief The light the clouds are lit by, in the units of the sun's illuminance. */
    struct cloud_lighting
    {
        /** @brief Toward the sun. */
        core::math::vec3 sun_direction{0.0f, 0.0f, 1.0f};

        /** @brief The sun's light as it reaches the layer's middle. */
        core::math::vec3 sun_light{0.0f, 0.0f, 0.0f};

        /** @brief The sky's radiance around the layer, which lights it from every side. */
        core::math::vec3 ambient{0.0f, 0.0f, 0.0f};
    };

    /**
     * @brief The light that reaches the clouds of @p clouds in a view.
     *
     * With an atmosphere (@p atmosphere's model), the sun is the
     * atmosphere's, through the air between the top of the atmosphere and
     * the layer's middle, and the ambient the mean of the sky's radiance
     * there toward the zenith and four directions halfway down to the
     * horizon. Without one, the sun is the view's first directional light as
     * the view lights the scene and the ambient the view's ambient lights.
     */
    ALPHA_API cloud_lighting compute_cloud_lighting(const cloud_settings& clouds,
                                                    const atmosphere_view& atmosphere,
                                                    const view_lights& lights) noexcept;

    /**
     * @brief Where the wind has carried the clouds: the offset the march
     *        looks the layer's pattern up at, moved on once a frame.
     *
     * Without a wind of the scene's the offset is the settings' own wind
     * times the seconds since the start. A scene's wind (@ref wind_field)
     * carries the pattern along at its mean velocity in the middle of the
     * layer, so the clouds go the way the trees below them lean; a wind the
     * scene has from its first frame puts them where it would have by then
     * had it blown since time 0. When a wind starts, turns or stops the
     * clouds go on from where they are.
     */
    struct ALPHA_API cloud_drift
    {
        /**
         * @brief Moves the clouds of @p clouds on to @p seconds since the
         *        start or, by @p wind while it blows, to its time
         *        @p wind_time, and returns their offset.
         */
        core::math::vec2
        advance(const cloud_settings& clouds, float seconds, const wind_field& wind, double wind_time) noexcept;

    private:
        // The offset a scene's wind carried the pattern to, and what it
        // left beyond the settings' own wind once it stopped.
        double m_x{0.0};
        double m_y{0.0};
        double m_wind_time{0.0};
        bool m_started{false};
        bool m_by_wind{false};
        core::math::vec2 m_left{0.0f, 0.0f};
    };

    /** @brief The floats of the GPU block @ref pack_cloud_block writes: ten vec4s and a mat4. */
    inline constexpr std::size_t cloud_block_floats = 56;

    /**
     * @brief The std140 block @c shaders/passes/volumetric_clouds.hlsl reads:
     *        the planet's, the layer's and the camera's radii (metres), the
     *        coverage, density and detail strength, the noises' inverse
     *        scales and the fade distance, the pattern's offset with the march's
     *        reach and steps, the phase lobes with the light steps, the sun's
     *        direction with the noise frame, the sun's light with the
     *        ambient strength, the ambient, the camera's world position with
     *        the ground's height, @p inverse_view_projection, the
     *        camera's translation-free, unjittered view-projection inverted,
     *        which turns a pixel into its view ray, and @p aerial_perspective.
     *
     * @param planet_radius The planet's radius in metres.
     * @param ground_height The world height of the ground.
     * @param offset Where the wind has carried the clouds (@ref cloud_drift).
     * @param frame The frame's noise offset.
     * @param aerial_perspective Where the near (x) and the far (y) slices of
     *        the view's aerial perspective volume end, in kilometres; zeros
     *        without one, when the clouds fade by
     *        @ref cloud_settings::fade_distance.
     */
    ALPHA_API std::array<float, cloud_block_floats>
    pack_cloud_block(const cloud_settings& clouds,
                     const cloud_lighting& lighting,
                     float planet_radius,
                     float ground_height,
                     const core::math::vec3& camera_position,
                     const core::math::vec2& offset,
                     float frame,
                     const core::math::mat4& inverse_view_projection,
                     const core::math::vec4& aerial_perspective = core::math::vec4{0.0f, 0.0f, 0.0f, 0.0f}) noexcept;
} // namespace rendering_engine
