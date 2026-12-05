// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file reflection_capture.hpp
 * @brief A baked capture of a local reflection probe: the probe's radiance
 *        in the octahedral layout, prefiltered per mip for a rising
 *        roughness, in a file a game ships so the probe needs no capture at
 *        run time.
 *
 * The levels are what the renderer's reflection probe atlas holds in a
 * probe's layer (rendering_engine/lighting/reflection_probe_atlas.hpp):
 * square, the first @ref reflection_capture::resolution texels across and
 * each further one half the one before, every texel four half floats
 * (RGBA16F) of linear HDR radiance. A tool reads them back from the atlas
 * once the probe is captured and writes them with
 * @ref encode_reflection_capture; the runtime reads them with
 * @ref decode_reflection_capture and uploads them into the probe's layer in
 * place of capturing it.
 *
 * **The file** (a @c .probe.ktx2 asset, which the cook checks and ships as
 * it is): a KTX2 container of one 2D texture of
 * @c VK_FORMAT_R16G16B16A16_SFLOAT with the capture's levels, no
 * supercompression and a basic data format descriptor naming four signed
 * float channels, the levels stored smallest first, as the format
 * recommends. The same capture writes the same bytes.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <core/export.hpp>

namespace assets
{
    /** @brief The bytes of one texel of a capture: four half floats. */
    inline constexpr std::uint32_t reflection_capture_texel_bytes = 8;

    /** @brief One level of a capture: @ref size texels square, RGBA16F, row by row. */
    struct reflection_capture_level
    {
        std::uint32_t size{0};
        /** @brief Four half floats per texel, @ref size squared texels. */
        std::vector<std::uint16_t> texels;
    };

    /** @brief A probe's baked capture: its prefiltered levels, the sharpest first. */
    struct reflection_capture
    {
        std::vector<reflection_capture_level> levels;

        /** @brief The texels across the first level, 0 for an empty capture. */
        std::uint32_t resolution() const noexcept
        {
            return levels.empty() ? 0 : levels.front().size;
        }

        /**
         * @brief The level an atlas of @p mips levels, the first
         *        @p resolution texels across, takes as its first: the one of
         *        that size with at least @p mips levels from it on, or none.
         */
        ALPHA_API std::optional<std::size_t> base_level_for(std::uint32_t resolution,
                                                            std::uint32_t mips) const noexcept;
    };

    /**
     * @brief Whether @p capture is whole: at least one level, the first
     *        wider than 0, each further one half the one before (rounding
     *        down, at least 1), and each holding its size squared texels;
     *        else false with the reason in @p error.
     */
    ALPHA_API bool valid_reflection_capture(const reflection_capture& capture, std::string& error);

    /** @brief @p capture as a @c .probe.ktx2 file; empty when it is not valid. */
    ALPHA_API std::vector<std::byte> encode_reflection_capture(const reflection_capture& capture);

    /**
     * @brief The capture a @c .probe.ktx2 file's @p bytes hold, or
     *        @c std::nullopt with the reason in @p error when they are not
     *        one: a KTX2 header, a plain square 2D RGBA16F texture with no
     *        supercompression, and levels that make a valid capture and lie
     *        inside the file.
     */
    ALPHA_API std::optional<reflection_capture> decode_reflection_capture(std::span<const std::byte> bytes,
                                                                          std::string& error);

    /** @brief Whether @p path names a baked capture, by its @c .probe.ktx2 extension (in any case). */
    ALPHA_API bool is_reflection_capture_path(const std::filesystem::path& path);
} // namespace assets
