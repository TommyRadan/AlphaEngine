// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file half_float_texture.hpp
 * @brief A square texture of linear HDR texels with its mip chain, each
 *        texel four half floats (RGBA16F), and the KTX2 file it is kept in:
 *        the form of a reflection probe's baked capture
 *        (assets/reflection_capture.hpp) and of a baked lightmap
 *        (assets/lightmap.hpp).
 *
 * **The file**: a KTX2 container of one 2D texture of
 * @c VK_FORMAT_R16G16B16A16_SFLOAT with the texture's levels, no
 * supercompression and a basic data format descriptor naming four signed
 * float channels, any key/value data its kind of asset adds, and the
 * levels stored smallest first, as the format recommends. The same texture
 * writes the same bytes.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace assets
{
    /** @brief The bytes of one texel: four half floats. */
    inline constexpr std::uint32_t half_float_texel_bytes = 8;

    /** @brief One level: @ref size texels square, RGBA16F, row by row. */
    struct half_float_level
    {
        std::uint32_t size{0};
        /** @brief Four half floats per texel, @ref size squared texels. */
        std::vector<std::uint16_t> texels;
    };

    /** @brief A texture's levels, the sharpest first. */
    struct half_float_texture
    {
        std::vector<half_float_level> levels;

        /** @brief The texels across the first level, 0 for an empty texture. */
        std::uint32_t resolution() const noexcept
        {
            return levels.empty() ? 0 : levels.front().size;
        }

        /**
         * @brief The level a texture of @p mips levels, the first
         *        @p resolution texels across, takes as its first: the one of
         *        that size with at least @p mips levels from it on, or none.
         */
        ALPHA_API std::optional<std::size_t> base_level_for(std::uint32_t resolution,
                                                            std::uint32_t mips) const noexcept;
    };

    /**
     * @brief Whether @p texture is whole: at least one level, the first
     *        wider than 0, each further one half the one before (rounding
     *        down, at least 1), and each holding its size squared texels;
     *        else false with the reason in @p error.
     */
    ALPHA_API bool valid_half_float_texture(const half_float_texture& texture, std::string& error);

    /** @brief One entry of a KTX2 file's key/value data: a key and its text. */
    struct ktx2_key_value
    {
        std::string key;
        std::string value;
    };

    /**
     * @brief @p texture as a KTX2 file, with @p key_values in its key/value
     *        data (each value written with a terminating NUL, sorted by key as
     *        the format asks); empty when it is not valid.
     */
    ALPHA_API std::vector<std::byte> encode_half_float_texture(const half_float_texture& texture,
                                                               std::span<const ktx2_key_value> key_values = {});

    /**
     * @brief The text of @p key in the key/value data of the KTX2 file
     *        @p bytes, without its terminating NUL, or @c std::nullopt when the
     *        file has no such key or its key/value data does not lie whole
     *        inside it.
     */
    ALPHA_API std::optional<std::string> read_ktx2_value(std::span<const std::byte> bytes, std::string_view key);

    /**
     * @brief The texture a KTX2 file's @p bytes hold, or @c std::nullopt with
     *        the reason in @p error when they are not one: a KTX2 header, a
     *        plain square 2D RGBA16F texture with no supercompression, and
     *        levels that make a valid texture and lie inside the file.
     */
    ALPHA_API std::optional<half_float_texture> decode_half_float_texture(std::span<const std::byte> bytes,
                                                                          std::string& error);

    /**
     * @brief Whether the file name of @p path ends in @p suffix, a compound
     *        extension such as @c ".probe.ktx2" given in lower case, in any
     *        case, with a name before it.
     */
    ALPHA_API bool has_compound_extension(const std::filesystem::path& path, std::string_view suffix);
} // namespace assets
