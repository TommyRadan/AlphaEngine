// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file virtual_texturing_settings.hpp
 * @brief The virtual texturing settings section (@c virtual_texturing in settings.json).
 */

#pragma once

namespace rendering_engine
{
    /**
     * @brief How virtual textures stream their pages (see
     *        @ref virtual_texture_system).
     *
     * Registered as the @c virtual_texturing section by
     * @ref register_virtual_texturing_settings.
     */
    struct virtual_texturing_settings
    {
        /** @brief Draw virtual textures and stream their pages; off, a virtual texture loads none. */
        bool enabled{true};

        /** @brief Upper bound of @ref atlas_pages (the page table entry's slot fields). */
        static constexpr unsigned int max_atlas_pages = 256;

        /**
         * @brief The pages across (and down) the physical page atlas every
         *        virtual texture's resident pages share: the page budget is
         *        its square. At the default page of 128 texels and a border
         *        of 4, 16 pages across is an atlas of 2176 texels square,
         *        18 MiB.
         */
        unsigned int atlas_pages{16};

        /** @brief Upper bound of @ref feedback_divisor. */
        static constexpr unsigned int max_feedback_divisor = 32;

        /** @brief How many times smaller than the view, across and down, the feedback pass renders. */
        unsigned int feedback_divisor{8};

        /** @brief Upper bound of @ref uploads_per_frame. */
        static constexpr unsigned int max_uploads_per_frame = 256;

        /** @brief The most pages uploaded into the atlas in one frame; the rest wait for the next. */
        unsigned int uploads_per_frame{16};

        /** @brief Upper bound of @ref max_pending_reads. */
        static constexpr unsigned int max_max_pending_reads = 256;

        /** @brief The most page reads queued on the I/O thread at once. */
        unsigned int max_pending_reads{32};
    };
} // namespace rendering_engine
