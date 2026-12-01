// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/ktx2_layout.hpp>

#include <array>

namespace assets
{
    namespace
    {
        constexpr std::array<unsigned char, 12> k_identifier{
            0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n'};
        constexpr std::uint32_t k_vk_format_r8g8b8a8_unorm = 37;
        constexpr std::uint32_t k_vk_format_r8g8b8a8_srgb = 43;

        std::uint64_t read_le(const std::byte* data, std::size_t bytes)
        {
            std::uint64_t value = 0;
            for (std::size_t i = bytes; i-- > 0;)
            {
                value = (value << 8) | static_cast<std::uint64_t>(data[i]);
            }
            return value;
        }

        std::uint32_t u32(const std::byte* data, std::size_t at)
        {
            return static_cast<std::uint32_t>(read_le(data + at, 4));
        }
    } // namespace

    std::optional<std::uint32_t> ktx2_level_count(const std::byte* bytes, std::size_t size)
    {
        if (bytes == nullptr || size < ktx2_header_size)
        {
            return std::nullopt;
        }
        for (std::size_t i = 0; i < k_identifier.size(); ++i)
        {
            if (bytes[i] != static_cast<std::byte>(k_identifier[i]))
            {
                return std::nullopt;
            }
        }
        const std::uint32_t count = u32(bytes, 40);
        return count == 0 ? 1u : count;
    }

    std::optional<ktx2_layout> read_ktx2_layout(const std::byte* bytes, std::size_t size)
    {
        const std::optional<std::uint32_t> count = ktx2_level_count(bytes, size);
        // A level count past what a 2^32 texel extent can have is no KTX2 file.
        if (!count.has_value() || *count > 32 || size < ktx2_index_size(*count))
        {
            return std::nullopt;
        }
        ktx2_layout layout;
        layout.vk_format = u32(bytes, 12);
        layout.width = u32(bytes, 20);
        layout.height = u32(bytes, 24);
        const std::uint32_t depth = u32(bytes, 28);
        const std::uint32_t layers = u32(bytes, 32);
        const std::uint32_t faces = u32(bytes, 36);
        layout.supercompression = u32(bytes, 44);
        layout.plain_2d = layout.height > 0 && depth == 0 && layers == 0 && faces == 1;
        layout.levels.resize(*count);
        for (std::uint32_t level = 0; level < *count; ++level)
        {
            const std::size_t at = ktx2_header_size + std::size_t{24} * level;
            layout.levels[level].offset = read_le(bytes + at, 8);
            layout.levels[level].length = read_le(bytes + at + 8, 8);
        }
        return layout;
    }

    bool ktx2_streamable(const ktx2_layout& layout)
    {
        if (!layout.plain_2d || layout.supercompression != 0 || layout.levels.size() < 2 || layout.width == 0 ||
            (layout.vk_format != k_vk_format_r8g8b8a8_unorm && layout.vk_format != k_vk_format_r8g8b8a8_srgb))
        {
            return false;
        }
        const auto count = static_cast<std::uint32_t>(layout.levels.size());
        for (std::uint32_t level = 0; level < count; ++level)
        {
            if (layout.levels[level].length != rgba8_level_bytes(layout.width, layout.height, level))
            {
                return false;
            }
            // Each level lies right after the next smaller one (KTX2 aligns
            // RGBA8 levels to 4 bytes, which their sizes already are).
            if (level + 1 < count &&
                layout.levels[level].offset != layout.levels[level + 1].offset + layout.levels[level + 1].length)
            {
                return false;
            }
        }
        return true;
    }
} // namespace assets
