// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file procedural_sky.hpp
 * @brief A clear-sky model about the engine's +Z up axis, rendered into the
 *        six HDR cube faces an @ref rendering_engine::environment_probe is
 *        built from.
 */

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <core/math/math.hpp>

namespace rendering_engine
{
    /**
     * @brief A horizon-to-zenith gradient over a dim ground hemisphere, with
     *        a sun disk and its glow, in linear radiance.
     *
     * Above the horizon the colour runs from @ref horizon to @ref zenith as
     * the direction's height (its z) raised to @ref zenith_exponent; below
     * it from @ref horizon to @ref ground as the depth raised to
     * @ref ground_exponent. The sun adds @ref sun_color times
     * <tt>s^sun_sharpness * sun_intensity + s^glow_sharpness *
     * glow_intensity</tt>, where @c s is the cosine between the direction and
     * @ref sun_direction (none behind it), so a sun core can exceed 1. The
     * defaults are a saturated blue sky with a sun low toward +X.
     */
    struct procedural_sky
    {
        core::math::vec3 horizon{0.50f, 0.62f, 0.78f};
        core::math::vec3 zenith{0.07f, 0.20f, 0.58f};
        core::math::vec3 ground{0.17f, 0.15f, 0.13f};
        float zenith_exponent{0.45f};
        float ground_exponent{0.35f};

        /** @brief Toward the sun; normalised where it is used. */
        core::math::vec3 sun_direction{1.0f, -0.35f, 0.5f};
        core::math::vec3 sun_color{1.0f, 0.95f, 0.85f};
        /** @brief How tight the disk is: larger is smaller. */
        float sun_sharpness{250.0f};
        float sun_intensity{6.0f};
        /** @brief How tight the glow around the disk is. */
        float glow_sharpness{16.0f};
        float glow_intensity{0.4f};
    };

    /** @brief The linear radiance @p sky shows toward the unit direction @p direction. */
    core::math::vec3 sky_radiance(const procedural_sky& sky, const core::math::vec3& direction);

    /**
     * @brief The six cube faces of @p sky in @c gpu::cube_face order, each
     *        @p face_size by @p face_size RGBA float texels (alpha 1), the
     *        input of @ref environment_probe's HDR constructor. Each texel
     *        holds the radiance toward its centre.
     */
    std::array<std::vector<float>, 6> generate_sky_faces(const procedural_sky& sky, uint32_t face_size);
} // namespace rendering_engine
