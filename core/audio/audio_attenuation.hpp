// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_attenuation.hpp
 * @brief How a spatial voice's gain falls with its distance from the
 *        listener: a curve between a minimum and a maximum distance.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include <core/export.hpp>

namespace core
{
    /** @brief The shape of a spatial voice's fall-off with distance (@ref audio_attenuation). */
    enum class audio_distance_curve : std::uint8_t
    {
        linear,  ///< (1 - t)^rolloff, t the distance's share of the way from the minimum to the maximum; 0 beyond it
        inverse, ///< min / (min + rolloff * (d - min)), the distance held at the maximum beyond it
        exponential, ///< (d / min)^-rolloff, the distance held at the maximum beyond it
        custom,      ///< the points' gains, linearly between them, the first's before it and the last's after it
    };

    /** @brief The name of @p curve as a script or a scene file writes it ("linear", ...). */
    ALPHA_API std::string_view to_string(audio_distance_curve curve) noexcept;

    /** @brief The curve named @p name, or none for a name no curve has. */
    ALPHA_API std::optional<audio_distance_curve> audio_distance_curve_from_string(std::string_view name) noexcept;

    /** @brief One point of a custom distance curve: the gain at a distance. */
    struct audio_curve_point
    {
        float distance{0.0f};
        float gain{1.0f};
    };

    /** @brief The most points a custom distance curve holds. */
    inline constexpr std::size_t k_max_audio_curve_points = 8;

    /**
     * @brief A spatial voice's distance attenuation: its curve, the
     *        distances it runs between and, for a custom curve, its points.
     *
     * Every curve gives full gain at or inside @ref min_distance. The
     * linear curve falls to silence at @ref max_distance; the inverse and
     * exponential ones, as a sound in the open does, never reach silence and
     * hold the gain they have at @ref max_distance beyond it. A custom curve
     * is its points alone, in order of distance; with none it is full gain
     * everywhere.
     */
    struct audio_attenuation
    {
        audio_distance_curve curve{audio_distance_curve::linear};
        float min_distance{1.0f};  ///< full gain at or inside this distance
        float max_distance{50.0f}; ///< where the linear curve reaches silence and the others stop falling
        float rolloff{1.0f};       ///< how fast the linear, inverse and exponential curves fall; 1 by default
        std::array<audio_curve_point, k_max_audio_curve_points> points{}; ///< a custom curve's, the first point_count
        std::uint32_t point_count{0};
    };

    /**
     * @brief @p attenuation with its distances and rolloff made usable (no
     *        negative minimum, a maximum past the minimum, no negative
     *        rolloff, no non-finite value) and its points sorted by distance,
     *        with non-finite ones dropped and gains below zero raised to it.
     */
    ALPHA_API audio_attenuation sanitize(const audio_attenuation& attenuation) noexcept;

    /** @brief The gain, 0 to 1 (or the custom points' gains), @p attenuation gives at @p distance. */
    ALPHA_API float attenuation_gain(const audio_attenuation& attenuation, float distance) noexcept;
} // namespace core
