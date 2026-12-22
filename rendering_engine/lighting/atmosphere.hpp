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
 *
 * @section aerial_perspective Aerial perspective
 *
 * The air between the camera and a surface dims the surface's light and
 * scatters sunlight of its own into the ray, which is what turns a far
 * mountain blue and pale. A view with an atmosphere carries that in a
 * volume over its frustum (@ref aerial_perspective_pass): each of its
 * columns is a march of the sky's own medium along one direction, and its
 * slices hold the light scattered in and the transmittance up to their
 * distances. The slices lie densest near the camera out to
 * @ref atmosphere_settings::aerial_perspective_distance; past it the same
 * march carries on in slices that grow with the distance until it leaves the
 * atmosphere, where it equals the sky's, so a surface that recedes changes
 * smoothly into the sky and nothing marks where the near slices end.
 *
 * On a device whose lit surfaces have no room for the volume among their
 * textures (@ref render_feature::surface_aerial_perspective) they estimate
 * the same air from its density along the ray and the light at the camera
 * (@ref estimate_aerial_perspective).
 *
 * The media in front of a surface are applied from the surface toward the
 * camera, each dimming what the ones behind it add:
 *
 *  1. the air of the atmosphere, over the whole distance to the surface;
 *  2. the scene's own fog (@ref fog_settings), its height part from where
 *     the volumetric fog ends;
 *  3. the volumetric fog, which covers the stretch nearest the camera and is
 *     composited over the finished scene colour.
 *
 * The air is Rayleigh, Mie and ozone; the height fog and the volumetric fog
 * are one medium of their own, the water droplets of a mist, split between
 * the two by distance. No stretch is therefore counted twice. The distance
 * fog (@ref fog_mode) is the exception: it stands for the same air as the
 * aerial perspective, so a scene with an atmosphere leaves it at
 * @ref fog_mode::none, or turns
 * @ref atmosphere_settings::aerial_perspective off and keeps its own.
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

        /**
         * @brief Whether the air in front of the scene's surfaces dims them
         *        and adds the light it scatters (@ref aerial_perspective).
         *
         * On with the atmosphere, since the sky is the same air seen with
         * nothing in front of it. The order it combines with the scene's
         * fogs in, and why the distance fog should then stay off, is in the
         * file's documentation.
         */
        bool aerial_perspective{true};

        /**
         * @brief How far from the camera the finely sliced part of the
         *        aerial perspective reaches, in kilometres.
         *
         * Surfaces beyond it keep their aerial perspective, from coarser
         * slices that go on to the end of the atmosphere. A shorter distance
         * gives the near air more of the detail.
         */
        float aerial_perspective_distance{64.0f};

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
     * @brief What the air along a ray does to the light from its far end:
     *        the ray carries @c radiance * transmittance + in_scattering to
     *        the camera.
     */
    struct aerial_perspective_sample
    {
        /** @brief The sun's light the air scatters into the ray, in the units of the sun's illuminance. */
        core::math::vec3 in_scattering{0.0f, 0.0f, 0.0f};
        /** @brief The share of the far end's light that reaches the camera (red, green, blue). */
        core::math::vec3 transmittance{1.0f, 1.0f, 1.0f};

        /** @brief @p radiance seen through the air. */
        core::math::vec3 apply(const core::math::vec3& radiance) const noexcept
        {
            return radiance * transmittance + in_scattering;
        }
    };

    /** @brief The columns across and up a view the aerial perspective volume holds. */
    inline constexpr uint32_t aerial_perspective_size = 64;

    /**
     * @brief The slices of the volume from the camera out to its reach, the
     *        first at distance zero and the last at the reach.
     */
    inline constexpr uint32_t aerial_perspective_near_slices = 32;

    /** @brief The slices from the reach on, the last where the atmosphere ends. */
    inline constexpr uint32_t aerial_perspective_far_slices = 16;

    /** @brief The slices of a column. */
    inline constexpr uint32_t aerial_perspective_slices =
        aerial_perspective_near_slices + aerial_perspective_far_slices;

    /** @brief The steps the march takes from one slice to the next. */
    inline constexpr uint32_t aerial_perspective_slice_steps = 2;

    /** @brief The distances, in kilometres, a view's aerial perspective volume is sliced over. */
    struct aerial_perspective_range
    {
        /** @brief Where the near slices end: @ref atmosphere_settings::aerial_perspective_distance. */
        float reach{64.0f};
        /** @brief Where the far slices end: past the longest way out of the atmosphere from the camera. */
        float end{1200.0f};
    };

    /** @brief The slices' range in an atmosphere of @p settings for a camera at radius @p r. */
    ALPHA_API aerial_perspective_range aerial_perspective_range_of(const atmosphere_settings& settings,
                                                                   float r) noexcept;

    /**
     * @brief The distance from the camera of slice @p slice, in kilometres:
     *        growing with the square of the slice up to
     *        @ref aerial_perspective_range::reach, then by a constant factor
     *        up to @ref aerial_perspective_range::end.
     */
    ALPHA_API float aerial_perspective_slice_distance(uint32_t slice, const aerial_perspective_range& range) noexcept;

    /**
     * @brief Where @p distance (kilometres) falls among the slices: the
     *        slice before it plus the share of the way to the next, linear
     *        in the distance between the two, held inside the volume.
     */
    ALPHA_API float aerial_perspective_slice_coordinate(float distance, const aerial_perspective_range& range) noexcept;

    /** @brief One column of the volume: the air up to each slice's distance. */
    using aerial_perspective_column = std::array<aerial_perspective_sample, aerial_perspective_slices>;

    /** @brief The air up to @p distance (kilometres), interpolated between the slices of @p column. */
    ALPHA_API aerial_perspective_sample sample_aerial_perspective(const aerial_perspective_column& column,
                                                                  float distance,
                                                                  const aerial_perspective_range& range) noexcept;

    /**
     * @brief The rays a view's aerial perspective columns run along, as
     *        functions of the point of the view they pass through in
     *        normalised device coordinates.
     *
     * The ray through @c (x, y) runs along the direction
     * @c center.xyz + right.xyz * x + up.xyz * y, not normalised, and starts
     * @c center.w + right.w * x + up.w * y kilometres above the camera, which
     * is zero through a perspective projection. Neither holds the camera's
     * position, so the rays keep their precision wherever the camera is.
     */
    struct aerial_perspective_rays
    {
        core::math::vec4 center{0.0f, 0.0f, 0.0f, 0.0f};
        core::math::vec4 right{0.0f, 0.0f, 0.0f, 0.0f};
        core::math::vec4 up{0.0f, 0.0f, 0.0f, 0.0f};
    };

    /** @brief The rays of a camera with the given view and projection, perspective or orthographic. */
    ALPHA_API aerial_perspective_rays make_aerial_perspective_rays(const core::math::mat4& view,
                                                                   const core::math::mat4& projection) noexcept;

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
         * @brief The air between a camera at radius @p r and the point
         *        @p distance kilometres away along the unit @p view_dir: the
         *        march @ref sky_radiance makes, stopped at that distance or
         *        where the ray leaves the atmosphere.
         *
         * Zero distance gives no in-scattering and full transmittance. A ray
         * that hits nothing gives the sky's radiance. The air goes on below
         * the planet's surface as it is at the ground, for the scene's
         * surfaces that lie lower than
         * @ref atmosphere_settings::ground_height.
         */
        aerial_perspective_sample aerial_perspective(float r,
                                                     const core::math::vec3& view_dir,
                                                     const core::math::vec3& sun_dir,
                                                     const core::math::vec3& sun_illuminance,
                                                     float distance) const noexcept;

        /**
         * @brief The column of the aerial perspective volume along the unit
         *        @p view_dir, as @c shaders/passes/aerial_perspective.hlsl
         *        fills it: one march through every slice of @p range, each
         *        holding what the march gathered up to its distance.
         */
        aerial_perspective_column march_aerial_perspective(float r,
                                                           const core::math::vec3& view_dir,
                                                           const core::math::vec3& sun_dir,
                                                           const core::math::vec3& sun_illuminance,
                                                           const aerial_perspective_range& range) const noexcept;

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

        // A ray the sky's light is gathered along, with what does not change
        // on the way.
        struct view_ray
        {
            float r{0.0f};
            core::math::vec3 direction{};
            core::math::vec3 sun_direction{};
            core::math::vec3 sun_illuminance{};
            float rayleigh{0.0f};
            float mie{0.0f};
        };
        view_ray make_view_ray(float r,
                               const core::math::vec3& view_dir,
                               const core::math::vec3& sun_dir,
                               const core::math::vec3& sun_illuminance) const noexcept;

        // Adds to @p air the stretch of @p dt kilometres around distance
        // @p t of @p ray, lit and dimmed as the air is at @p t.
        void march_air(const view_ray& ray, float t, float dt, aerial_perspective_sample& air) const noexcept;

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

    /**
     * @brief What @ref estimate_aerial_perspective takes of the atmosphere, laid out as the shaders read it
     *        (@c AerialPerspectiveEstimate, shaders/include/per_frame.hlsli).
     */
    struct aerial_perspective_estimate
    {
        /** @brief xyz the Rayleigh scattering at the ground, per kilometre, w one over its scale height. */
        core::math::vec4 rayleigh{0.0f, 0.0f, 0.0f, 0.0f};
        /** @brief The Mie scattering and extinction at the ground, per kilometre, one over its scale height and its
         *         anisotropy. */
        core::math::vec4 mie{0.0f, 0.0f, 0.0f, 0.0f};
        /** @brief xyz toward the sun, w the camera's height above the ground, in kilometres. */
        core::math::vec4 sun{0.0f, 0.0f, 1.0f, 0.0f};
        /** @brief xyz the sun's light at the camera, w the planet's radius, in kilometres. */
        core::math::vec4 sun_light{0.0f, 0.0f, 0.0f, 0.0f};
        /** @brief xyz the light scattered more than once at the camera, per unit of scattering. */
        core::math::vec4 multiple_scattering{0.0f, 0.0f, 0.0f, 0.0f};
    };

    /** @brief The estimate's terms for a camera at radius @p r of @p model under @p sun. */
    ALPHA_API aerial_perspective_estimate make_aerial_perspective_estimate(const atmosphere_model& model,
                                                                           float r,
                                                                           const atmosphere_sun& sun) noexcept;

    /**
     * @brief The farthest an estimate looks, in kilometres: from there on the planet's curve has taken a level ray
     *        out of nearly all the air.
     */
    inline constexpr float aerial_perspective_estimate_reach = 300.0f;

    /**
     * @brief @ref atmosphere_model::aerial_perspective without a march or a table: the air over @p distance
     *        kilometres along the unit @p view_dir, from @p height kilometres above the ground.
     *
     * The densities of the Rayleigh and Mie air are averaged between the ray's two ends, whose heights follow the
     * planet's curve, and all of the air is lit as it is at the camera. It leaves out the ozone, which lies above the
     * scene's surfaces, and the change of the sun's light along the ray, so it strays most where a low sun lights a
     * steep and long ray. The GPU twin is in shaders/include/aerial_perspective.hlsli.
     */
    ALPHA_API aerial_perspective_sample estimate_aerial_perspective(const aerial_perspective_estimate& estimate,
                                                                    float height,
                                                                    const core::math::vec3& view_dir,
                                                                    float distance) noexcept;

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
