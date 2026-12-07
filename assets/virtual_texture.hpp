// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file virtual_texture.hpp
 * @brief The tiled layout of a virtual texture: every mip level cut into
 *        square pages, each read and uploaded on its own, and the file the
 *        cook writes them in (a @c .vtex file).
 *
 * A virtual texture of a @c width by @c height image is laid over a square
 * of @c page_size << (level_count - 1) texels, its **virtual extent**: the
 * image fills its top-left corner and its last row and column repeat to the
 * extent's edges, so a texture coordinate @c uv of the image is
 * @c uv * (width, height) / virtual extent of the square
 * (@ref virtual_texture_layout::uv_scale). Level @c L of the square is
 * @c 2^(level_count - 1 - L) pages across, so the last level is one page,
 * each texel of a level the average of the four it covers in the level
 * above (on the stored values, as the device's own mip generation does).
 *
 * A page holds @c page_size texels square of its level, surrounded by a
 * border of @c border texels copied from the pages around it (clamped at
 * the extent's edges), so a filter that reaches up to @c border texels past
 * a page's edge, such as bilinear or anisotropic filtering, reads what the
 * whole level would give: a page is @ref virtual_texture_layout::page_stride
 * texels square, RGBA8, rows top first.
 *
 * The file is a fixed header (@ref virtual_texture_header_size bytes, every
 * field a little-endian @c uint32_t: the magic @c "AEVT", the version, the
 * width and height, the page size, the border, the level count and the
 * colour space, 0 for sRGB and 1 for linear, then zeros), followed by every
 * page of level 0 row by row, then every page of level 1, and so on, back to
 * back, so where a page lies is a function of the header alone
 * (@ref virtual_texture_layout::page_offset) and one range read fetches it.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <assets/color.hpp>
#include <assets/image.hpp>
#include <core/export.hpp>

namespace assets
{
    /** @brief The bytes of a virtual texture file's header. */
    inline constexpr std::size_t virtual_texture_header_size = 64;

    /** @brief The version of the virtual texture file this engine writes and reads. */
    inline constexpr std::uint32_t virtual_texture_version = 1;

    /** @brief The page size the cook cuts a virtual texture into unless its meta names another. */
    inline constexpr std::uint32_t default_virtual_page_size = 128;

    /** @brief The border around every page unless the meta names another. */
    inline constexpr std::uint32_t default_virtual_page_border = 4;

    /** @brief The most pages across a level of a virtual texture: the page id's field (see @ref virtual_page). */
    inline constexpr std::uint32_t max_virtual_pages_across = 4096;

    /** @brief The most levels of a virtual texture (@c log2 of @ref max_virtual_pages_across, plus one). */
    inline constexpr std::uint32_t max_virtual_levels = 13;

    /** @brief One page of a virtual texture: its level and its column and row there. */
    struct virtual_page
    {
        std::uint32_t level{0};
        std::uint32_t x{0};
        std::uint32_t y{0};

        friend bool operator==(const virtual_page&, const virtual_page&) = default;
    };

    /** @brief The page of @p page's level above it (one coarser) that covers it. */
    constexpr virtual_page parent_page(const virtual_page& page) noexcept
    {
        return {page.level + 1, page.x / 2, page.y / 2};
    }

    /** @brief The shape of a virtual texture: what its header holds. See the file comment. */
    struct virtual_texture_layout
    {
        std::uint32_t width{0};
        std::uint32_t height{0};
        std::uint32_t page_size{default_virtual_page_size};
        std::uint32_t border{default_virtual_page_border};
        std::uint32_t level_count{1};
        color_space space{color_space::srgb};

        /** @brief The texels across one side of a stored page, its border included. */
        constexpr std::uint32_t page_stride() const noexcept
        {
            return page_size + 2 * border;
        }

        /** @brief The bytes of one stored page. */
        constexpr std::uint64_t page_bytes() const noexcept
        {
            return std::uint64_t{page_stride()} * page_stride() * 4;
        }

        /** @brief The pages across (and down) level @p level; 0 past the last level. */
        constexpr std::uint32_t pages_across(std::uint32_t level) const noexcept
        {
            return level < level_count ? 1u << (level_count - 1 - level) : 0u;
        }

        /** @brief The texels across level 0 of the virtual extent. */
        constexpr std::uint32_t virtual_size() const noexcept
        {
            return page_size * pages_across(0);
        }

        /** @brief The pages of every level. */
        std::uint64_t page_count() const noexcept;

        /** @brief The index of @p page among the file's pages, levels in order, rows in order. */
        std::uint64_t page_index(const virtual_page& page) const noexcept;

        /** @brief Where @p page's bytes start in the file. */
        std::uint64_t page_offset(const virtual_page& page) const noexcept
        {
            return virtual_texture_header_size + page_index(page) * page_bytes();
        }

        /** @brief The bytes of the whole file. */
        std::uint64_t file_size() const noexcept
        {
            return virtual_texture_header_size + page_count() * page_bytes();
        }

        /** @brief Whether @p page names a page of the texture. */
        bool contains(const virtual_page& page) const noexcept
        {
            return page.level < level_count && page.x < pages_across(page.level) && page.y < pages_across(page.level);
        }

        /** @brief The share of the virtual extent the image covers across (@c u) and down. */
        float uv_scale_u() const noexcept
        {
            return virtual_size() == 0 ? 0.0f : static_cast<float>(width) / static_cast<float>(virtual_size());
        }

        float uv_scale_v() const noexcept
        {
            return virtual_size() == 0 ? 0.0f : static_cast<float>(height) / static_cast<float>(virtual_size());
        }
    };

    /**
     * @brief The layout of a virtual texture of a @p width by @p height
     *        image cut into pages of @p page_size texels with @p border
     *        texels around each, as few levels as cover the image down to
     *        one page; @c std::nullopt when the image is empty, the page
     *        size is 0, or the image needs more than
     *        @ref max_virtual_pages_across pages across.
     */
    ALPHA_API std::optional<virtual_texture_layout> plan_virtual_texture(
        std::uint32_t width, std::uint32_t height, std::uint32_t page_size, std::uint32_t border, color_space space);

    /** @brief The header of a file of @p layout. */
    ALPHA_API std::vector<std::byte> encode_virtual_texture_header(const virtual_texture_layout& layout);

    /**
     * @brief The layout in the first @p size bytes of a virtual texture
     *        file, or @c std::nullopt when they are not a whole header of
     *        this version describing a layout @ref plan_virtual_texture could
     *        give.
     */
    ALPHA_API std::optional<virtual_texture_layout> read_virtual_texture_layout(const std::byte* bytes,
                                                                                std::size_t size);

    /**
     * @brief The levels of @p base over @p layout's virtual extent: level 0
     *        @p base with its last row and column repeated to the extent, and
     *        each level after it halved (see the file comment).
     */
    ALPHA_API std::vector<image> virtual_texture_levels(const image& base, const virtual_texture_layout& layout);

    /**
     * @brief Writes @p page, with its border, from @p level_image (its level
     *        of @ref virtual_texture_levels) into @p out, which holds
     *        @ref virtual_texture_layout::page_bytes bytes; false, writing
     *        nothing, when it does not or @p page is not the texture's.
     */
    ALPHA_API bool extract_virtual_page(const image& level_image,
                                        const virtual_texture_layout& layout,
                                        const virtual_page& page,
                                        std::span<std::byte> out);

    /**
     * @brief @p base as a virtual texture file of pages of @p page_size
     *        texels with @p border texels around each, in @p space; empty
     *        when @ref plan_virtual_texture refuses the shape.
     */
    ALPHA_API std::vector<std::byte>
    encode_virtual_texture(const image& base, color_space space, std::uint32_t page_size, std::uint32_t border);
} // namespace assets
