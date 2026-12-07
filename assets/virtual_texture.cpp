// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/virtual_texture.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>

#include <assets/ktx2_writer.hpp>

namespace assets
{
    namespace
    {
        constexpr std::array<char, 4> k_magic{'A', 'E', 'V', 'T'};

        void put_u32(std::vector<std::byte>& out, std::size_t offset, std::uint32_t value)
        {
            for (std::size_t i = 0; i < 4; ++i)
            {
                out[offset + i] = static_cast<std::byte>((value >> (8 * i)) & 0xFFu);
            }
        }

        std::uint32_t get_u32(const std::byte* bytes, std::size_t offset)
        {
            std::uint32_t value = 0;
            for (std::size_t i = 0; i < 4; ++i)
            {
                value |= std::uint32_t{std::to_integer<std::uint8_t>(bytes[offset + i])} << (8 * i);
            }
            return value;
        }
    } // namespace

    std::uint64_t virtual_texture_layout::page_count() const noexcept
    {
        std::uint64_t count = 0;
        for (std::uint32_t level = 0; level < level_count; ++level)
        {
            const std::uint64_t across = pages_across(level);
            count += across * across;
        }
        return count;
    }

    std::uint64_t virtual_texture_layout::page_index(const virtual_page& page) const noexcept
    {
        std::uint64_t index = 0;
        for (std::uint32_t level = 0; level < page.level && level < level_count; ++level)
        {
            const std::uint64_t across = pages_across(level);
            index += across * across;
        }
        return index + std::uint64_t{page.y} * pages_across(page.level) + page.x;
    }

    std::optional<virtual_texture_layout> plan_virtual_texture(
        std::uint32_t width, std::uint32_t height, std::uint32_t page_size, std::uint32_t border, color_space space)
    {
        if (width == 0 || height == 0 || page_size == 0 || border > page_size)
        {
            return std::nullopt;
        }
        const std::uint32_t largest = std::max(width, height);
        std::uint32_t levels = 1;
        while (std::uint64_t{page_size} << (levels - 1) < largest)
        {
            ++levels;
            if (levels > max_virtual_levels)
            {
                return std::nullopt;
            }
        }
        virtual_texture_layout layout;
        layout.width = width;
        layout.height = height;
        layout.page_size = page_size;
        layout.border = border;
        layout.level_count = levels;
        layout.space = space;
        return layout;
    }

    std::vector<std::byte> encode_virtual_texture_header(const virtual_texture_layout& layout)
    {
        std::vector<std::byte> out(virtual_texture_header_size, std::byte{0});
        std::memcpy(out.data(), k_magic.data(), k_magic.size());
        put_u32(out, 4, virtual_texture_version);
        put_u32(out, 8, layout.width);
        put_u32(out, 12, layout.height);
        put_u32(out, 16, layout.page_size);
        put_u32(out, 20, layout.border);
        put_u32(out, 24, layout.level_count);
        put_u32(out, 28, layout.space == color_space::linear ? 1u : 0u);
        return out;
    }

    std::optional<virtual_texture_layout> read_virtual_texture_layout(const std::byte* bytes, std::size_t size)
    {
        if (bytes == nullptr || size < virtual_texture_header_size ||
            std::memcmp(bytes, k_magic.data(), k_magic.size()) != 0 || get_u32(bytes, 4) != virtual_texture_version)
        {
            return std::nullopt;
        }
        const std::uint32_t space = get_u32(bytes, 28);
        if (space > 1)
        {
            return std::nullopt;
        }
        std::optional<virtual_texture_layout> planned =
            plan_virtual_texture(get_u32(bytes, 8),
                                 get_u32(bytes, 12),
                                 get_u32(bytes, 16),
                                 get_u32(bytes, 20),
                                 space == 1 ? color_space::linear : color_space::srgb);
        if (!planned || planned->level_count != get_u32(bytes, 24))
        {
            return std::nullopt;
        }
        return planned;
    }

    std::vector<image> virtual_texture_levels(const image& base, const virtual_texture_layout& layout)
    {
        std::vector<image> levels;
        const std::uint32_t extent = layout.virtual_size();
        if (base.get_width() == 0 || base.get_height() == 0 || extent == 0)
        {
            return levels;
        }
        auto texels = std::make_unique<color[]>(static_cast<std::size_t>(extent) * extent);
        for (std::uint32_t y = 0; y < extent; ++y)
        {
            const std::uint32_t sy = std::min(y, base.get_height() - 1);
            const color* row = base.get_pixels() + static_cast<std::size_t>(sy) * base.get_width();
            color* out = texels.get() + static_cast<std::size_t>(y) * extent;
            const std::uint32_t copied = std::min(extent, base.get_width());
            std::copy(row, row + copied, out);
            std::fill(out + copied, out + extent, row[base.get_width() - 1]);
        }
        std::vector<image> chain = build_mip_chain(image{extent, extent, texels.release()});
        chain.resize(std::min<std::size_t>(chain.size(), layout.level_count));
        return chain;
    }

    bool extract_virtual_page(const image& level_image,
                              const virtual_texture_layout& layout,
                              const virtual_page& page,
                              std::span<std::byte> out)
    {
        if (!layout.contains(page) || out.size() < layout.page_bytes() || level_image.get_width() == 0 ||
            level_image.get_height() == 0)
        {
            return false;
        }
        const std::int64_t stride = layout.page_stride();
        const std::int64_t origin_x = std::int64_t{page.x} * layout.page_size - layout.border;
        const std::int64_t origin_y = std::int64_t{page.y} * layout.page_size - layout.border;
        const std::int64_t last_x = std::int64_t{level_image.get_width()} - 1;
        const std::int64_t last_y = std::int64_t{level_image.get_height()} - 1;
        auto* texels = reinterpret_cast<color*>(out.data());
        for (std::int64_t y = 0; y < stride; ++y)
        {
            const auto sy = static_cast<std::uint32_t>(std::clamp<std::int64_t>(origin_y + y, 0, last_y));
            const color* row = level_image.get_pixels() + static_cast<std::size_t>(sy) * level_image.get_width();
            for (std::int64_t x = 0; x < stride; ++x)
            {
                const auto sx = static_cast<std::size_t>(std::clamp<std::int64_t>(origin_x + x, 0, last_x));
                texels[y * stride + x] = row[sx];
            }
        }
        return true;
    }

    std::vector<std::byte>
    encode_virtual_texture(const image& base, color_space space, std::uint32_t page_size, std::uint32_t border)
    {
        const std::optional<virtual_texture_layout> layout =
            plan_virtual_texture(base.get_width(), base.get_height(), page_size, border, space);
        if (!layout)
        {
            return {};
        }
        const std::vector<image> levels = virtual_texture_levels(base, *layout);
        std::vector<std::byte> out = encode_virtual_texture_header(*layout);
        out.resize(layout->file_size());
        for (std::uint32_t level = 0; level < layout->level_count; ++level)
        {
            const std::uint32_t across = layout->pages_across(level);
            for (std::uint32_t y = 0; y < across; ++y)
            {
                for (std::uint32_t x = 0; x < across; ++x)
                {
                    const virtual_page page{level, x, y};
                    extract_virtual_page(
                        levels[level],
                        *layout,
                        page,
                        std::span<std::byte>{out}.subspan(layout->page_offset(page), layout->page_bytes()));
                }
            }
        }
        return out;
    }
} // namespace assets
