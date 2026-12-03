// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ktx2_layout.hpp
 * @brief Where each mip level of a KTX2 file lies, read from its header and
 *        level index alone, so a streamer reads the levels it needs by range.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <core/export.hpp>

namespace assets
{
    /** @brief One mip level's bytes in a KTX2 file. */
    struct ktx2_level
    {
        /** @brief From the start of the file. */
        std::uint64_t offset{0};
        std::uint64_t length{0};
    };

    /** @brief The header fields and level index of a KTX2 file. */
    struct ktx2_layout
    {
        std::uint32_t vk_format{0};
        std::uint32_t width{0};
        std::uint32_t height{0};
        std::uint32_t supercompression{0};
        /** @brief Whether the texture is one 2D image: no depth, array layers or faces. */
        bool plain_2d{false};
        /** @brief Level 0 (the base) first. */
        std::vector<ktx2_level> levels;
    };

    /** @brief The bytes of a KTX2 file's fixed header, which name its level count. */
    inline constexpr std::size_t ktx2_header_size = 80;

    /** @brief The bytes of the header and level index of a KTX2 file with @p level_count levels. */
    constexpr std::size_t ktx2_index_size(std::uint32_t level_count) noexcept
    {
        return ktx2_header_size + std::size_t{24} * level_count;
    }

    /**
     * @brief The level count of the KTX2 file whose first @p size bytes are
     *        @p bytes, or @c std::nullopt when they are not a KTX2 header.
     *        A count of 0 in the file (the device builds the chain) reads as 1.
     */
    ALPHA_API std::optional<std::uint32_t> ktx2_level_count(const std::byte* bytes, std::size_t size);

    /**
     * @brief The layout of the KTX2 file whose first @p size bytes are
     *        @p bytes (at least @ref ktx2_index_size of its level count), or
     *        @c std::nullopt when they are not a whole KTX2 header and index.
     */
    ALPHA_API std::optional<ktx2_layout> read_ktx2_layout(const std::byte* bytes, std::size_t size);

    /**
     * @brief Whether a texture of @p layout can stream level by level: a
     *        plain 2D RGBA8 texture (sRGB or UNORM, as the cook writes them)
     *        with no supercompression and more than one level, whose levels
     *        are stored smallest first, back to back, each the size its
     *        extent gives, so any run of the smallest levels is one range of
     *        the file.
     */
    ALPHA_API bool ktx2_streamable(const ktx2_layout& layout);

    /** @brief The bytes RGBA8 level @p level of a @p width by @p height texture holds. */
    constexpr std::uint64_t rgba8_level_bytes(std::uint32_t width, std::uint32_t height, std::uint32_t level) noexcept
    {
        const std::uint64_t w = (width >> level) > 0 ? (width >> level) : 1;
        const std::uint64_t h = (height >> level) > 0 ? (height >> level) : 1;
        return w * h * 4;
    }
} // namespace assets
