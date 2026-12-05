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
 * it is) is a @ref half_float_texture's KTX2 file
 * (assets/half_float_texture.hpp), whose codec a capture shares.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <assets/half_float_texture.hpp>
#include <core/export.hpp>

namespace assets
{
    /** @brief The bytes of one texel of a capture: four half floats. */
    inline constexpr std::uint32_t reflection_capture_texel_bytes = half_float_texel_bytes;

    /** @brief One level of a capture: @ref half_float_level::size texels square, RGBA16F, row by row. */
    using reflection_capture_level = half_float_level;

    /** @brief A probe's baked capture: its prefiltered levels, the sharpest first. */
    using reflection_capture = half_float_texture;

    /** @brief Whether @p capture is whole; see @ref valid_half_float_texture. */
    inline bool valid_reflection_capture(const reflection_capture& capture, std::string& error)
    {
        return valid_half_float_texture(capture, error);
    }

    /** @brief @p capture as a @c .probe.ktx2 file; empty when it is not valid. */
    inline std::vector<std::byte> encode_reflection_capture(const reflection_capture& capture)
    {
        return encode_half_float_texture(capture);
    }

    /**
     * @brief The capture a @c .probe.ktx2 file's @p bytes hold, or
     *        @c std::nullopt with the reason in @p error; see
     *        @ref decode_half_float_texture.
     */
    inline std::optional<reflection_capture> decode_reflection_capture(std::span<const std::byte> bytes,
                                                                       std::string& error)
    {
        return decode_half_float_texture(bytes, error);
    }

    /** @brief Whether @p path names a baked capture, by its @c .probe.ktx2 extension (in any case). */
    ALPHA_API bool is_reflection_capture_path(const std::filesystem::path& path);
} // namespace assets
