// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file streaming_settings.hpp
 * @brief The texture streaming settings section (@c streaming in settings.json).
 */

#pragma once

namespace rendering_engine
{
    /**
     * @brief How cooked textures stream (see @ref texture_streamer).
     *
     * Registered as the @c streaming section by @ref register_streaming_settings.
     */
    struct streaming_settings
    {
        /** @brief Stream the mips of cooked textures by screen size instead of loading them whole. */
        bool enabled{true};

        /** @brief Upper bound of @ref texture_budget_mb. */
        static constexpr unsigned int max_texture_budget_mb = 65536;

        /**
         * @brief The texture memory, in MiB, the streamed textures may hold
         *        together. Mips beyond it are not read, and resident ones
         *        are evicted, the least needed first; the floors (see
         *        @ref floor_size) are kept whatever the budget.
         */
        unsigned int texture_budget_mb{512};

        /** @brief Upper bound of @ref floor_size. */
        static constexpr unsigned int max_floor_size = 4096;

        /**
         * @brief The largest dimension, in texels, of the finest level a
         *        streamed texture always keeps resident and loads with.
         */
        unsigned int floor_size{64};

        /** @brief Upper bound of @ref upload_kb_per_frame. */
        static constexpr unsigned int max_upload_kb_per_frame = 1048576;

        /**
         * @brief The most texture data, in KiB, the streamer uploads in one
         *        frame; a read that would go over waits for the next frame
         *        (one larger than the whole allowance goes alone), so a burst
         *        of mips arriving does not stall a frame.
         */
        unsigned int upload_kb_per_frame{8192};

        /** @brief Upper bound of @ref max_pending_reads. */
        static constexpr unsigned int max_max_pending_reads = 256;

        /** @brief The most reads the streamer keeps queued on the I/O thread at once. */
        unsigned int max_pending_reads{8};

        /**
         * @brief Stream the cluster pages of virtualized geometry
         *        (resources/cluster_streaming.hpp): a mesh whose cluster
         *        hierarchy the cook cut into pages holds only the pages a view
         *        needs; off, every mesh holds its whole hierarchy.
         */
        bool clusters{true};

        /** @brief Upper bound of @ref cluster_budget_mb. */
        static constexpr unsigned int max_cluster_budget_mb = 65536;

        /**
         * @brief The memory, in MiB, the streamed meshes' cluster pages may
         *        hold together; their root pages are kept whatever it is.
         */
        unsigned int cluster_budget_mb{256};
    };
} // namespace rendering_engine
