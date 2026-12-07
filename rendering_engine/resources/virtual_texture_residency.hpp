// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file virtual_texture_residency.hpp
 * @brief Which pages of the virtual textures (assets/virtual_texture.hpp)
 *        are resident, where, and which to load next: the device-free half
 *        of virtual texturing.
 *
 * Every resident page has a **slot** of the physical page atlas, a square of
 * @c slots_across by @c slots_across pages. Each frame the feedback says
 * which page of which texture the frame's pixels wanted
 * (@ref decode_virtual_feedback, @ref collect_virtual_requests);
 * @ref virtual_texture_residency::request marks the resident ones, and the
 * resident pages above them, used in that frame and answers the pages to
 * load, each missing page's coarsest missing ancestor in its place, so a
 * page always arrives after the pages that cover it; a page read in takes a
 * free slot or the one used least recently (a finer page before a coarser
 * one used in the same frame), never one used in the current frame and never
 * a texture's last level, which stays resident while the texture lives.
 *
 * The **page table** of a texture holds, for every page of every level, the
 * slot of that page when it is resident, else of its nearest resident
 * ancestor, and the level that slot holds, so a shader always samples the
 * finest data there is (@ref virtual_page_table_entry). The residency keeps
 * it on the CPU, updates only the pages under one that came or went, and
 * marks the rectangle of each level that changed for the upload.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_set>
#include <vector>

#include <assets/virtual_texture.hpp>
#include <core/export.hpp>

namespace rendering_engine
{
    /** @brief The most virtual textures the feedback can tell apart: its texture field's values. */
    inline constexpr std::uint32_t max_virtual_textures = 15;

    /** @brief The most slots across the physical atlas: the page table entry's slot fields. */
    inline constexpr std::uint32_t max_virtual_slots_across = 256;

    /** @brief One page of one virtual texture, as the residency names it. */
    struct virtual_page_request
    {
        std::uint32_t texture{0};
        assets::virtual_page page{};

        friend bool operator==(const virtual_page_request&, const virtual_page_request&) = default;
    };

    /**
     * @brief A feedback texel naming @p page of texture @p texture, as the
     *        feedback shader writes it to an RGBA8 target and a readback
     *        gives it as a little-endian @c uint32_t: the column's low eight
     *        bits in R, the row's in G, their high four bits in B (the
     *        column's low, the row's high), and the level in A's low four
     *        bits under the texture plus one in its high four, so 0 is no
     *        page at all. The column and the row are below 4096, the level
     *        below 16 and the texture below @ref max_virtual_textures.
     */
    constexpr std::uint32_t encode_virtual_feedback(std::uint32_t texture, const assets::virtual_page& page) noexcept
    {
        const std::uint32_t r = page.x & 0xFFu;
        const std::uint32_t g = page.y & 0xFFu;
        const std::uint32_t b = ((page.x >> 8) & 0xFu) | (((page.y >> 8) & 0xFu) << 4);
        const std::uint32_t a = (page.level & 0xFu) | (((texture + 1) & 0xFu) << 4);
        return r | (g << 8) | (b << 16) | (a << 24);
    }

    /** @brief The page a feedback texel names, or @c std::nullopt for a texel that names none. */
    constexpr std::optional<virtual_page_request> decode_virtual_feedback(std::uint32_t texel) noexcept
    {
        const std::uint32_t a = texel >> 24;
        if ((a >> 4) == 0)
        {
            return std::nullopt;
        }
        const std::uint32_t b = (texel >> 16) & 0xFFu;
        virtual_page_request request;
        request.texture = (a >> 4) - 1;
        request.page.level = a & 0xFu;
        request.page.x = (texel & 0xFFu) | ((b & 0xFu) << 8);
        request.page.y = ((texel >> 8) & 0xFFu) | ((b >> 4) << 8);
        return request;
    }

    /** @brief A page the feedback asked for, and by how many of its texels. */
    struct virtual_page_demand
    {
        virtual_page_request request{};
        std::uint32_t texels{0};
    };

    /**
     * @brief The distinct pages @p texels name (@ref decode_virtual_feedback),
     *        each with the number of texels naming it, most named first
     *        (then by texture, level, row and column, so the order does not
     *        depend on the texels' order), into @p out, cleared first.
     */
    ALPHA_API void collect_virtual_requests(std::span<const std::uint32_t> texels,
                                            std::vector<virtual_page_demand>& out);

    /**
     * @brief A page table entry as the shader reads it from an RGBA8 texel:
     *        the slot's column (R) and row (G) in the atlas, the level the
     *        slot holds (B), and 255 in A when there is a slot at all.
     */
    constexpr std::uint32_t
    virtual_page_table_entry(std::uint32_t slot_x, std::uint32_t slot_y, std::uint32_t level) noexcept
    {
        return (slot_x & 0xFFu) | ((slot_y & 0xFFu) << 8) | ((level & 0xFFu) << 16) | (0xFFu << 24);
    }

    /** @brief A rectangle of pages of one level, @c x1 and @c y1 past its end. */
    struct virtual_page_rect
    {
        std::uint32_t x0{0};
        std::uint32_t y0{0};
        std::uint32_t x1{0};
        std::uint32_t y1{0};

        bool empty() const noexcept
        {
            return x1 <= x0 || y1 <= y0;
        }
    };

    /** @brief What the residency holds. */
    struct virtual_residency_stats
    {
        /** @brief Textures registered. */
        std::size_t textures{0};
        /** @brief Slots of the atlas. */
        std::size_t slots{0};
        /** @brief Slots holding a page. */
        std::size_t resident_pages{0};
        /** @brief Pages being read in. */
        std::size_t pending_pages{0};
        /** @brief Pages evicted since the residency started. */
        std::uint64_t evictions{0};
    };

    /** @brief See the file comment. */
    class ALPHA_API virtual_texture_residency
    {
    public:
        /** @brief A page placed in a slot by @ref place, and the page it evicted from there. */
        struct placement
        {
            std::uint32_t slot{0};
            std::optional<virtual_page_request> evicted;
        };

        /** @brief Starts over with an atlas of @p slots_across slots square (clamped to 1 .. 256), no texture. */
        void init(std::uint32_t slots_across);

        /** @brief The atlas's slots across. */
        std::uint32_t slots_across() const noexcept
        {
            return m_slots_across;
        }

        /**
         * @brief Registers a texture of @p layout; its id, or @c std::nullopt
         *        when @ref max_virtual_textures are registered already.
         */
        std::optional<std::uint32_t> add_texture(const assets::virtual_texture_layout& layout);

        /** @brief Forgets texture @p texture, freeing its slots and its pending pages. */
        void remove_texture(std::uint32_t texture);

        /** @brief Whether @p texture is registered. */
        bool has_texture(std::uint32_t texture) const noexcept;

        /** @brief The layout texture @p texture was registered with. */
        const assets::virtual_texture_layout& layout(std::uint32_t texture) const;

        /**
         * @brief One frame's feedback: every resident page of @p demands and
         *        each resident page above it is marked used in @p frame, and
         *        @p loads (cleared first) receives at most @p max_loads pages
         *        to read in, none pending already: every registered texture's
         *        last level first, then for each page of @p demands in order
         *        that is not resident its coarsest missing ancestor-or-self,
         *        each once, coarser before finer among them; and never more
         *        than the slots that could take them, free or unused in
         *        @p frame, less the pages pending, so a page that does not
         *        fit is drawn from its ancestor instead of evicting a page
         *        the frame uses.
         */
        void request(std::span<const virtual_page_demand> demands,
                     std::uint64_t frame,
                     std::size_t max_loads,
                     std::vector<virtual_page_request>& loads);

        /** @brief Notes that @p page is being read in, so @ref request does not ask for it again. */
        void mark_pending(const virtual_page_request& page);

        /** @brief Notes that the read of @p page will not arrive (it failed or was dropped). */
        void cancel_pending(const virtual_page_request& page);

        /**
         * @brief Gives the page @p page, read in, a slot: a free one, else
         *        the one used least recently before @p frame, holding no
         *        texture's last level, finer pages before coarser among
         *        equals; @c std::nullopt when every slot is in use in
         *        @p frame (the page stays unplaced and not pending). The page
         *        table entries under the page, and under the one evicted,
         *        are brought up to date.
         */
        std::optional<placement> place(const virtual_page_request& page, std::uint64_t frame);

        /** @brief The slot @p page is resident in, if it is. */
        std::optional<std::uint32_t> slot_of(const virtual_page_request& page) const;

        /**
         * @brief Texture @p texture's page table level @p level: its
         *        entries row by row, @c pages_across(level) square
         *        (@ref virtual_page_table_entry, 0 where no ancestor is
         *        resident).
         */
        std::span<const std::uint32_t> page_table(std::uint32_t texture, std::uint32_t level) const;

        /**
         * @brief The rectangle of texture @p texture's page table level
         *        @p level changed since the last @ref clear_dirty (empty
         *        when none).
         */
        virtual_page_rect dirty_rect(std::uint32_t texture, std::uint32_t level) const;

        /** @brief Marks every level of texture @p texture's page table uploaded. */
        void clear_dirty(std::uint32_t texture);

        /** @brief What the residency holds. */
        virtual_residency_stats stats() const noexcept;

    private:
        struct texture_state
        {
            bool live{false};
            assets::virtual_texture_layout layout;
            // Per level, row by row: the slot of each resident page, or -1.
            std::vector<std::vector<std::int32_t>> slots;
            // Per level: the page table, row by row.
            std::vector<std::vector<std::uint32_t>> table;
            std::vector<virtual_page_rect> dirty;
        };

        struct slot_state
        {
            bool used{false};
            virtual_page_request page{};
            std::uint64_t last_used{0};
        };

        static std::uint64_t key_of(const virtual_page_request& page) noexcept;
        std::int32_t& slot_entry(const virtual_page_request& page);
        std::int32_t slot_entry(const virtual_page_request& page) const;
        bool pinned(const virtual_page_request& page) const;
        void touch(const virtual_page_request& page, std::uint64_t frame);
        // Rewrites the page table entries of the pages under @p page, itself
        // included, from the slots, marking them dirty.
        void refresh_table(const virtual_page_request& page);

        std::uint32_t m_slots_across{0};
        std::vector<texture_state> m_textures;
        std::vector<slot_state> m_slots;
        std::unordered_set<std::uint64_t> m_pending;
        std::uint64_t m_evictions{0};
    };
} // namespace rendering_engine
