// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file atmosphere.hpp
 * @brief A physically based atmosphere: Rayleigh, Mie and ozone over a
 *        spherical planet, with the precomputed transmittance and
 *        multiple-scattering tables the sky is rendered from.
 *
 * The model follows Hillaire's "A Scalable and Production Ready Sky and
 * Atmosphere Rendering Technique" (EGSR 2020): the transmittance from any
 * point toward the top of the atmosphere is a 2D table over the point's
 * radius and the cosine of the ray's zenith angle (Bruneton's
 * parametrisation), the light scattered more than once is a second 2D table
 * over the point's height and the cosine of the sun's zenith angle, and the
 * sky toward any direction is a march along the view ray that adds, at each
 * step, the sun's light scattered once (through the transmittance table and
 * the Rayleigh and Mie phase functions) and the multiple scattering. The
 * functions here are the CPU twins of @c shaders/include/atmosphere.hlsli,
 * which the sky-view table and the sky pass evaluate on the GPU, so the sky
 * drawn, the sun colour and the ambient environment built on the CPU come
 * from one model.
 *
 * Distances inside the model are kilometres, scattering and absorption
 * coefficients are per kilometre, and directions are in the engine's world
 * frame (+Z up): the camera stands above the planet's north pole, so the
 * world's up axis is the local zenith everywhere the camera goes. The sun's
 * light arrives as the illuminance it has outside the atmosphere (a
 * directional light's colour times its intensity), and every radiance the
 * model returns is in the same units, so the sky, the light's colour at the
 * ground and the ambient all scale with the light.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>

namespace core
{
    struct job_pool;
}

namespace rendering_engine
{
    struct light_proxy;
    struct view_lights;

    /**
     * @brief The atmosphere a scene's sky is drawn through, set with
     *        @ref renderer::set_atmosphere.
     *
     * The defaults are the Earth's clear-sky atmosphere of Hillaire's paper.
     * While @ref enabled, the renderer draws the sky from it in place of the
     * environment's cube map, colours every view's directional lights by the
     * atmosphere's transmittance toward them, and lights the scene's ambient
     * and reflections from an environment it builds from the same sky.
     */
    struct atmosphere_settings
    {
        /** @brief Whether the atmosphere is drawn and lights the scene. */
        bool enabled{false};

        /** @brief The planet's radius, in kilometres. */
        float planet_radius{6360.0f};

        /** @brief How far above the ground the atmosphere ends, in kilometres. */
        float atmosphere_height{100.0f};

        /** @brief Rayleigh scattering at the ground, per kilometre (red, green, blue). */
        core::math::vec3 rayleigh_scattering{0.005802f, 0.013558f, 0.0331f};

        /** @brief The height over which Rayleigh scattering falls to 1/e, in kilometres. */
        float rayleigh_scale_height{8.0f};

        /** @brief Mie scattering at the ground, per kilometre. */
        float mie_scattering{0.003996f};

        /** @brief Mie absorption at the ground, per kilometre. */
        float mie_absorption{0.000444f};

        /** @brief The height over which Mie scattering falls to 1/e, in kilometres. */
        float mie_scale_height{1.2f};

        /** @brief The Mie phase function's anisotropy, from 0 (even) toward 1 (forward). */
        float mie_anisotropy{0.8f};

        /** @brief Ozone absorption at the layer's peak, per kilometre (red, green, blue). */
        core::math::vec3 ozone_absorption{0.000650f, 0.001881f, 0.000085f};

        /** @brief The height of the ozone layer's peak, in kilometres. */
        float ozone_center{25.0f};

        /** @brief How far above and below its peak the ozone layer falls to nothing, in kilometres. */
        float ozone_width{15.0f};

        /** @brief The ground's diffuse reflectance, which lights the sky from below. */
        core::math::vec3 ground_albedo{0.3f, 0.3f, 0.3f};

        /** @brief The world height (Z, in metres) of the planet's surface. */
        float ground_height{0.0f};

        /** @brief The sun disk's angular radius, in radians (the Sun's is about 0.27 degrees). */
        float sun_angular_radius{0.004675f};

        /**
         * @brief The sun disk's radiance as a share of the physical one.
         *
         * The physical disk is the light's illuminance over the disk's solid
         * angle, some hundred thousand times the sky's radiance: far past
         * what a game's exposure spans, so the disk is drawn dimmer.
         */
        float sun_disk_intensity{0.001f};

        /**
         * @brief The texels across each face of the environment the
         *        renderer builds from the sky for the ambient and the
         *        reflections, from 8 to 256.
         */
        uint32_t environment_size{32};

        /**
         * @brief How far, in radians, the sun moves before the renderer
         *        builds the environment again.
         */
        float environment_update_angle{0.035f};
    };

    /** @brief Whether two settings describe the same atmosphere (every field equal). */
    ALPHA_API bool operator==(const atmosphere_settings& a, const atmosphere_settings& b) noexcept;

    /**
     * @brief The scattering and extinction of the air at one height above the
     *        ground, per kilometre.
     */
    struct atmosphere_medium
    {
        core::math::vec3 rayleigh_scattering{};
        float mie_scattering{0.0f};
        /** @brief Rayleigh and Mie scattering together. */
        core::math::vec3 scattering{};
        /** @brief Scattering plus Mie and ozone absorption. */
        core::math::vec3 extinction{};
    };

    /** @brief The air of @p settings at @p height kilometres above the ground. */
    ALPHA_API atmosphere_medium sample_atmosphere_medium(const atmosphere_settings& settings, float height) noexcept;

    /** @brief Rayleigh's phase function at the cosine @p cos_theta between the light and the view. */
    ALPHA_API float rayleigh_phase(float cos_theta) noexcept;

    /**
     * @brief The Cornette-Shanks Mie phase function of anisotropy @p g at
     *        the cosine @p cos_theta between the light and the view.
     */
    ALPHA_API float mie_phase(float cos_theta, float g) noexcept;

    /**
     * @brief The distance along a ray from radius @p r at zenith cosine
     *        @p mu to the sphere of radius @p radius, or a negative value
     *        when the ray misses it; for a ray starting inside the sphere,
     *        the far crossing, and outside it, the near one.
     */
    ALPHA_API float distance_to_sphere(float r, float mu, float radius) noexcept;

    /**
     * @brief Whether a ray from radius @p r at zenith cosine @p mu meets the
     *        ground of radius @p bottom before it leaves the atmosphere.
     */
    ALPHA_API bool ray_meets_ground(float r, float mu, float bottom) noexcept;

    /**
     * @brief The radius and zenith cosine a transmittance-table coordinate
     *        @p uv (in [0, 1], at texel centres) stands for, between the
     *        ground at @p bottom and the top at @p top.
     */
    ALPHA_API core::math::vec2 transmittance_params_from_uv(core::math::vec2 uv, float bottom, float top) noexcept;

    /** @brief The transmittance-table coordinate of radius @p r and zenith cosine @p mu. */
    ALPHA_API core::math::vec2 transmittance_uv_from_params(float r, float mu, float bottom, float top) noexcept;

    /**
     * @brief The sky-view table's coordinate (in [0, 1], at texel centres)
     *        for a view at @p view_zenith_cos and @p light_view_cos, seen
     *        from radius @p r above the ground at @p bottom.
     *
     * The table spans every view direction from a fixed height, the sun in
     * the plane of its first column: across, the cosine of the angle between
     * the view's and the sun's horizontal directions, packed toward the sun;
     * up, the zenith angle, with the horizon at the middle row and rows
     * packed toward it, where the sky changes fastest. @p meets_ground says
     * whether the view ray reaches the ground, which picks the half.
     */
    ALPHA_API core::math::vec2 sky_view_uv_from_params(
        bool meets_ground, float view_zenith_cos, float light_view_cos, float r, float bottom) noexcept;

    /**
     * @brief The view zenith cosine (x) and the cosine to the sun's
     *        horizontal direction (y) of sky-view table coordinate @p uv,
     *        seen from radius @p r.
     */
    ALPHA_API core::math::vec2 sky_view_params_from_uv(core::math::vec2 uv, float r, float bottom) noexcept;

    /**
     * @brief The radius in the model, in kilometres from the planet's centre,
     *        of a camera at world height @p world_z (metres), held inside the
     *        atmosphere and a metre above the ground.
     */
    ALPHA_API float atmosphere_view_radius(const atmosphere_settings& settings, float world_z) noexcept;

    /**
     * @brief An atmosphere with its transmittance and multiple-scattering
     *        tables computed, and the sky, the sun's transmittance and the
     *        environment evaluated through them.
     *
     * The tables are the ones the renderer uploads as the atmosphere's
     * precomputed look-up tables (RGBA floats, alpha 1, rows from v = 0), so
     * the CPU and the GPU sample the same values. Building one takes a few
     * milliseconds; the renderer builds one when the settings change.
     */
    class ALPHA_API atmosphere_model
    {
    public:
        /** @brief The transmittance table's size: the zenith cosine across, the radius up. */
        static constexpr uint32_t transmittance_width = 256;
        static constexpr uint32_t transmittance_height = 64;

        /** @brief The multiple-scattering table's size: the sun's zenith cosine across, the height up. */
        static constexpr uint32_t multiple_scattering_size = 32;

        /** @brief The sky-view table's size the renderer renders each view's sky into. */
        static constexpr uint32_t sky_view_width = 192;
        static constexpr uint32_t sky_view_height = 108;

        /** @brief The steps of a sky march, and of the transmittance integral. */
        static constexpr uint32_t sky_steps = 32;
        static constexpr uint32_t transmittance_steps = 40;

        /**
         * @brief Builds both tables for @p settings, their rows spread over
         *        @p jobs when it is given.
         */
        explicit atmosphere_model(const atmosphere_settings& settings, core::job_pool* jobs = nullptr);

        /** @brief The settings the tables were built for. */
        const atmosphere_settings& settings() const noexcept
        {
            return m_settings;
        }

        /** @brief The ground's radius and the top of the atmosphere's, in kilometres. */
        float bottom() const noexcept
        {
            return m_settings.planet_radius;
        }
        float top() const noexcept
        {
            return m_settings.planet_radius + m_settings.atmosphere_height;
        }

        /**
         * @brief The transmittance from radius @p r along zenith cosine
         *        @p mu to the top of the atmosphere, read from the table
         *        (bilinear); the ground is not tested.
         */
        core::math::vec3 transmittance(float r, float mu) const noexcept;

        /**
         * @brief The transmittance from radius @p r toward a sun at zenith
         *        cosine @p mu, zero while the ground hides the sun's centre.
         */
        core::math::vec3 sun_transmittance(float r, float mu) const noexcept;

        /**
         * @brief The light scattered more than once, per unit of the sun's
         *        illuminance and of scattering, at radius @p r with the sun
         *        at zenith cosine @p mu_sun, read from the table (bilinear).
         */
        core::math::vec3 multiple_scattering(float r, float mu_sun) const noexcept;

        /**
         * @brief The sky's radiance toward the unit direction @p view_dir from
         *        radius @p r, the sun toward the unit @p sun_dir with
         *        illuminance @p sun_illuminance outside the atmosphere: the
         *        light scattered along the view ray, and the lit ground where
         *        the ray reaches it. The sun disk is not included.
         */
        core::math::vec3 sky_radiance(float r,
                                      const core::math::vec3& view_dir,
                                      const core::math::vec3& sun_dir,
                                      const core::math::vec3& sun_illuminance) const noexcept;

        /**
         * @brief The six faces, in @c gpu::cube_face order, of the sky seen
         *        from radius @p r, each @p face_size by @p face_size RGBA
         *        float texels holding the radiance toward their centres: the
         *        input of @ref environment_probe's HDR constructor. The
         *        rows are spread over @p jobs when it is given.
         */
        std::array<std::vector<float>, 6> environment_faces(float r,
                                                            const core::math::vec3& sun_dir,
                                                            const core::math::vec3& sun_illuminance,
                                                            uint32_t face_size,
                                                            core::job_pool* jobs = nullptr) const;

        /** @brief The transmittance table, @ref transmittance_width by @ref transmittance_height RGBA floats. */
        std::span<const float> transmittance_texels() const noexcept
        {
            return m_transmittance;
        }

        /** @brief The multiple-scattering table, @ref multiple_scattering_size squared RGBA floats. */
        std::span<const float> multiple_scattering_texels() const noexcept
        {
            return m_multiple_scattering;
        }

    private:
        // The transmittance along the ray to the top of the atmosphere,
        // integrated directly (what the table holds).
        core::math::vec3 integrate_transmittance(float r, float mu) const noexcept;

        void build_transmittance(core::job_pool* jobs);
        void build_multiple_scattering(core::job_pool* jobs);

        atmosphere_settings m_settings{};
        std::vector<float> m_transmittance;
        std::vector<float> m_multiple_scattering;
    };

    /**
     * @brief The sun's direction (toward the sun) and its illuminance
     *        outside the atmosphere, taken from a view's first directional
     *        light.
     */
    struct atmosphere_sun
    {
        core::math::vec3 direction{0.0f, 0.0f, 1.0f};
        core::math::vec3 illuminance{0.0f, 0.0f, 0.0f};
        /** @brief False when the view has no directional light: the sky is then dark. */
        bool present{false};
    };

    /**
     * @brief What a view draws its atmosphere with, which the renderer hands
     *        every pass in its @c frame_context.
     */
    struct atmosphere_view
    {
        /** @brief The atmosphere, or null when none is drawn. */
        const atmosphere_model* model{nullptr};

        /** @brief The sun outside the atmosphere: the view's first directional light. */
        atmosphere_sun sun{};

        /** @brief The camera's radius in the model (@ref atmosphere_view_radius). */
        float view_radius{0.0f};

        /** @brief Moves whenever the renderer builds a new @ref model. */
        uint64_t revision{0};
    };

    /** @brief The floats of the GPU block @ref pack_atmosphere_block writes: seven vec4s. */
    inline constexpr std::size_t atmosphere_block_floats = 28;

    /**
     * @brief The std140 block @c shaders/include/atmosphere.hlsli reads as
     *        @c atmosphere_params: the Rayleigh scattering and scale height,
     *        the Mie scattering, absorption, scale height and anisotropy,
     *        the ozone absorption and peak, the ground albedo and the ozone
     *        width, the ground's, the top's and the view's radii with the
     *        sun's angular radius, the direction toward the sun with the
     *        disk's intensity, and the sun's illuminance with whether there
     *        is a sun.
     */
    ALPHA_API std::array<float, atmosphere_block_floats>
    pack_atmosphere_block(const atmosphere_settings& settings, float view_radius, const atmosphere_sun& sun) noexcept;

    /**
     * @brief The sun @p lights give the atmosphere: the first directional
     *        light among them, in their order, if any.
     */
    ALPHA_API atmosphere_sun atmosphere_sun_of(std::span<const light_proxy* const> lights) noexcept;

    /**
     * @brief Colours every directional light of @p lights by the atmosphere's
     *        transmittance toward it from radius @p r.
     *
     * The light's colour and intensity are the light outside the
     * atmosphere; each light in @ref view_lights::directional is replaced by
     * a copy, held in @ref view_lights::attenuated, whose colour is
     * multiplied by @ref atmosphere_model::sun_transmittance, so the sun
     * reddens and dims toward the horizon and is gone below it.
     */
    ALPHA_API void attenuate_directional_lights(const atmosphere_model& model, float r, view_lights& lights);
} // namespace rendering_engine
