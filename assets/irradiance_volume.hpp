// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file irradiance_volume.hpp
 * @brief A baked irradiance volume: a grid of probes through a box of the
 *        level, each holding the light arriving at it from every direction
 *        and how far the surfaces around it lie, which lights what moves
 *        through the box without light leaking through its walls.
 *
 * The probes stand on a grid of @ref irradiance_volume::counts points
 * spanning the box @ref irradiance_volume::size across, centred on its
 * node, the first and last of each axis on the box's faces
 * (@ref irradiance_probe_position). Each probe keeps two square tiles of
 * @ref irradiance_probe_texels texels in the octahedral layout
 * (@ref octahedral_direction), each with a border of one texel that repeats
 * the texels across the octahedron's edges (@ref irradiance_probe_tile
 * texels in all), so a bilinear sample anywhere inside the tile reads the
 * directions around it:
 *  - its irradiance: the light arriving about each direction,
 *    cosine-weighted, as irradiance over pi (rgb; a is 1), the units of a
 *    lightmap (assets/lightmap.hpp) and of an environment's irradiance map;
 *  - its visibility: the mean distance (r) and the mean squared distance (g)
 *    to the surfaces in a narrow lobe about each direction.
 *
 * A point is lit by the eight probes around it (@ref sample_irradiance_volume):
 * each weighted by how near it is, by whether it lies in front of the
 * surface, and by a Chebyshev test of the point's distance against the
 * probe's distances towards it, which drops a probe the surfaces hide from
 * the point. include/baked_lighting.hlsli samples a volume the same way on
 * the GPU.
 *
 * **The file** (a @c .irradiance.ktx2 asset, which the cook checks and ships
 * as it is, as @c cooked/<guid>.irradiance.ktx2) is a half float texture
 * (assets/half_float_texture.hpp) of one level, the tiles laid out row by
 * row in a square @ref irradiance_volume::tiles_across tiles across, probe
 * p's irradiance tile at @c 2p and its visibility tile at @c 2p+1, with the
 * grid in its key/value data under @ref irradiance_volume_key.
 */

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <assets/half_float_texture.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    /** @brief The texels across a probe tile's octahedron, without its border. */
    inline constexpr std::uint32_t irradiance_probe_texels = 8;

    /** @brief The texels across a probe tile with its border. */
    inline constexpr std::uint32_t irradiance_probe_tile = irradiance_probe_texels + 2;

    /** @brief The key of a volume file's grid in its KTX2 key/value data. */
    inline constexpr const char* irradiance_volume_key = "AlphaEngineIrradianceVolume";

    /** @brief A baked irradiance volume: its grid and the tiles of its probes. */
    struct irradiance_volume
    {
        /** @brief The probes along x, y and z, at least 2 each. */
        std::array<std::uint32_t, 3> counts{2, 2, 2};
        /** @brief The box the probes span, centred on the volume's node, in its local units. */
        core::math::vec3 size{1.0f, 1.0f, 1.0f};
        /** @brief The probes' tiles, one level, @ref tiles_across tiles square. */
        half_float_texture atlas;

        /** @brief The probes in all. */
        std::uint32_t probe_count() const noexcept
        {
            return counts[0] * counts[1] * counts[2];
        }

        /** @brief The tiles across the atlas. */
        std::uint32_t tiles_across() const noexcept
        {
            return atlas.resolution() / irradiance_probe_tile;
        }
    };

    /** @brief The tiles across the square atlas of @p probes probes: two tiles each. */
    ALPHA_API std::uint32_t irradiance_atlas_tiles_across(std::uint32_t probes) noexcept;

    /**
     * @brief The probes along each axis of a box @p size across with probes
     *        about @p spacing apart: one more than the spacings that fit, at
     *        least 2.
     */
    ALPHA_API std::array<std::uint32_t, 3> irradiance_probe_counts(const core::math::vec3& size,
                                                                   float spacing) noexcept;

    /** @brief The index of the probe at grid point (@p x, @p y, @p z): x fastest, then y, then z. */
    ALPHA_API std::uint32_t irradiance_probe_index(const std::array<std::uint32_t, 3>& counts,
                                                   std::uint32_t x,
                                                   std::uint32_t y,
                                                   std::uint32_t z) noexcept;

    /** @brief Where probe @p index stands, in the volume's local space (the box centred on the origin). */
    ALPHA_API core::math::vec3 irradiance_probe_position(const std::array<std::uint32_t, 3>& counts,
                                                         const core::math::vec3& size,
                                                         std::uint32_t index) noexcept;

    /**
     * @brief The direction at @p uv, from 0 to 1 across a probe's octahedron
     *        (its tile without the border): the octahedral map, the +z
     *        hemisphere in the inner square and the -z one folded into the
     *        corners.
     */
    ALPHA_API core::math::vec3 octahedral_direction(const core::math::vec2& uv) noexcept;

    /** @brief Where @p direction lies on a probe's octahedron, from 0 to 1: the inverse of @ref octahedral_direction.
     */
    ALPHA_API core::math::vec2 octahedral_uv(const core::math::vec3& direction) noexcept;

    /** @brief The direction through the centre of texel (@p x, @p y) of a probe's octahedron. */
    ALPHA_API core::math::vec3 irradiance_probe_texel_direction(std::uint32_t x, std::uint32_t y) noexcept;

    /**
     * @brief A volume of @p counts probes over a box @p size across from each
     *        probe's texels: @p irradiance and @p moments (mean and mean
     *        squared distance) each hold @ref irradiance_probe_texels squared
     *        values per probe, row by row, probe by probe; the tiles are laid
     *        out and their borders filled. An empty atlas when the spans do
     *        not hold that many.
     */
    ALPHA_API irradiance_volume make_irradiance_volume(const std::array<std::uint32_t, 3>& counts,
                                                       const core::math::vec3& size,
                                                       std::span<const core::math::vec3> irradiance,
                                                       std::span<const core::math::vec2> moments);

    /**
     * @brief Whether @p volume is whole: at least 2 probes on each axis, a
     *        positive size, and an atlas of one level exactly as many tiles
     *        across as its probes need; else false with the reason in
     *        @p error.
     */
    ALPHA_API bool valid_irradiance_volume(const irradiance_volume& volume, std::string& error);

    /** @brief @p volume as its KTX2 file; empty when it is not valid. */
    ALPHA_API std::vector<std::byte> encode_irradiance_volume(const irradiance_volume& volume);

    /**
     * @brief The volume a KTX2 file's @p bytes hold, or @c std::nullopt with
     *        the reason in @p error when they are not one.
     */
    ALPHA_API std::optional<irradiance_volume> decode_irradiance_volume(std::span<const std::byte> bytes,
                                                                        std::string& error);

    /** @brief Whether @p path names a baked irradiance volume, by its @c .irradiance.ktx2 extension (in any case). */
    ALPHA_API bool is_irradiance_volume_path(const std::filesystem::path& path);

    /**
     * @brief How much a probe @p distance from a point counts for it, by the
     *        probe's visibility moments towards the point (@p mean, @p
     *        mean_squared): 1 when the point is no further than the surfaces
     *        the probe sees that way, else Chebyshev's bound on the chance it
     *        is visible, cubed to cut the light that leaks through thin
     *        walls.
     */
    ALPHA_API float irradiance_probe_visibility(float distance, float mean, float mean_squared) noexcept;

    /**
     * @brief The light @p volume gives a surface at @p position (in the
     *        volume's local space) facing @p normal: its eight nearest
     *        probes' irradiance about the normal, weighted as the file's
     *        description says, the point first moved off the surface by
     *        @p normal_bias along its normal. The CPU twin of
     *        include/baked_lighting.hlsli's volume sampling.
     */
    ALPHA_API core::math::vec3 sample_irradiance_volume(const irradiance_volume& volume,
                                                        const core::math::vec3& position,
                                                        const core::math::vec3& normal,
                                                        float normal_bias) noexcept;
} // namespace assets
