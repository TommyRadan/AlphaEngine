// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ies_profile.hpp
 * @brief IES light profiles: the measured distribution of a light fixture,
 *        read from an IESNA LM-63 file and baked into a table the renderer
 *        shapes a point or spot light by.
 *
 * **The file** (@ref parse_ies_profile) is an LM-63 photometric data file
 * of the 1986, 1991, 1995, 2002 or 2019 form: an optional @c IESNA: line,
 * keyword lines, a @c TILT= line (@c NONE, or @c INCLUDE followed by the
 * tilt table, which is read and left out: a tilt shapes a lamp's output by
 * its mounting angle, which the engine does not model), then the numbers,
 * separated by white space or commas over any number of lines: the lamp
 * count, the lumens per lamp, the candela multiplier, the counts of
 * vertical and horizontal angles, the photometric type, the units, the
 * luminous opening's width, length and height, the ballast factor, a
 * reserved value, the input watts, the vertical angles, the horizontal
 * angles and the candela values, a run of vertical values per horizontal
 * angle. Only type C photometry (1), the one luminaires are measured in,
 * is read.
 *
 * **Type C angles.** The vertical angle runs from 0 at the nadir, the
 * direction the fixture points along, to 180 at the zenith; the
 * horizontal angle turns around that axis from 0 to 360. A file measures
 * only the part its symmetry needs, which @ref ies_profile::candela_at
 * expands: one horizontal angle (0) for a fixture symmetric about its
 * axis, 0 to 90 for one symmetric in each quadrant, 0 to 180 for one
 * symmetric about the 0-180 plane, 90 to 270 for one symmetric about the
 * 90-270 plane, and up to 360 for none. The vertical angles cover 0 to 90
 * (light below the fixture), 90 to 180 (above it) or 0 to 180; no light
 * leaves at a vertical angle outside them. Between measured angles the
 * candela value is interpolated linearly in each angle.
 *
 * **The table** (@ref bake_ies_table) samples that distribution on a
 * regular grid, @ref ies_table_width horizontal angles (column @c i at
 * @c 360 * i / width degrees, wrapping) by @ref ies_table_height vertical
 * angles (row @c j at @c 180 * j / (height - 1) degrees, both ends
 * included), each value the candela over the profile's peak, so the
 * brightest direction is 1. The renderer keeps each table in a layer of a
 * texture array and multiplies a light's colour by it: the light's
 * intensity is its intensity in its brightest direction. @ref
 * sample_ies_table is the CPU twin of the shader's bilinear lookup
 * (@c light_profile in @c shaders/include/lights.hlsli), and @ref
 * ies_angles maps a direction in the world to the table's angles in the
 * light's frame: its axis the nadir, its tangent the horizontal angle 0
 * and @c cross(axis, tangent) the horizontal angle 90.
 *
 * **The cooked form** (@ref write_cooked_ies_table): the cook step writes
 * a profile's table as @c cooked/<guid>.aies (assets/cook.hpp), which the
 * asset database's manifest names in place of the source and @ref
 * read_cooked_ies_table reads back; loose content is parsed and baked as
 * it loads, with the same result.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    /** @brief The horizontal angles of a baked table, every 360 / width degrees. */
    inline constexpr std::uint32_t ies_table_width = 64;

    /** @brief The vertical angles of a baked table, from 0 to 180 degrees inclusive. */
    inline constexpr std::uint32_t ies_table_height = 128;

    /** @brief The version of the cooked form @ref write_cooked_ies_table writes. */
    inline constexpr std::uint32_t cooked_ies_table_version = 1;

    /** @brief A type C photometric profile as an LM-63 file states it, its symmetry not yet expanded. */
    struct ALPHA_API ies_profile
    {
        /** @brief The vertical angles, in degrees, ascending. */
        std::vector<float> vertical_angles;
        /** @brief The horizontal angles, in degrees, ascending. */
        std::vector<float> horizontal_angles;
        /**
         * @brief The candela values, the file's multiplier applied: the run
         *        of @ref vertical_angles values for each horizontal angle in
         *        turn.
         */
        std::vector<float> candela;
        /** @brief The lumens of each lamp, -1 for absolute photometry. */
        float lumens_per_lamp{0.0f};
        /** @brief The highest of @ref candela. */
        float peak_candela{0.0f};

        /**
         * @brief The candela the fixture emits at @p vertical_degrees from its
         *        nadir and @p horizontal_degrees around it, the file's
         *        symmetry expanded and its values interpolated linearly in
         *        each angle; 0 at a vertical angle the file does not measure.
         */
        float candela_at(float vertical_degrees, float horizontal_degrees) const;
    };

    /** @brief A profile baked for the renderer: see the file comment. */
    struct ALPHA_API ies_table
    {
        std::uint32_t width{ies_table_width};
        std::uint32_t height{ies_table_height};
        /** @brief The source's peak, in candela, which the values are a fraction of. */
        float peak_candela{0.0f};
        /** @brief @ref width values per row, @ref height rows, row 0 the nadir. */
        std::vector<float> values;
    };

    /**
     * @brief Reads an LM-63 file's text. @c std::nullopt, with the reason
     *        (and @p label, the file's name for the message) in @p error, for
     *        a file that is not one, or is not of type C photometry.
     */
    ALPHA_API std::optional<ies_profile>
    parse_ies_profile(std::string_view text, std::string_view label, std::string* error = nullptr);

    /** @brief Samples @p profile into its table: see the file comment. */
    ALPHA_API ies_table bake_ies_table(const ies_profile& profile);

    /**
     * @brief The value of @p table at @p vertical_radians from the nadir and
     *        @p horizontal_radians around it, filtered bilinearly between its
     *        four nearest entries, wrapping horizontally and clamped
     *        vertically: the CPU twin of the shader's lookup.
     */
    ALPHA_API float sample_ies_table(const ies_table& table, float vertical_radians, float horizontal_radians);

    /** @brief A direction's angles in a profile's frame, in radians. */
    struct ies_direction
    {
        /** @brief From the axis, 0 to pi. */
        float vertical{0.0f};
        /** @brief Around the axis from the tangent, 0 to 2 pi. */
        float horizontal{0.0f};
    };

    /**
     * @brief The angles of @p direction (the way the light leaves, toward
     *        the lit point) in the frame of a light whose nadir is @p axis
     *        and whose horizontal angle 0 lies along @p tangent; none of the
     *        three need be normalised, and @p tangent is made square to
     *        @p axis.
     */
    ALPHA_API ies_direction ies_angles(const core::math::vec3& direction,
                                       const core::math::vec3& axis,
                                       const core::math::vec3& tangent);

    /** @brief @p table in its cooked form. */
    ALPHA_API std::vector<std::byte> write_cooked_ies_table(const ies_table& table);

    /**
     * @brief Reads a table @ref write_cooked_ies_table wrote. @c std::nullopt,
     *        with the reason in @p error, for bytes of anything else or of
     *        another version.
     */
    ALPHA_API std::optional<ies_table> read_cooked_ies_table(std::span<const std::byte> bytes,
                                                             std::string* error = nullptr);
} // namespace assets
