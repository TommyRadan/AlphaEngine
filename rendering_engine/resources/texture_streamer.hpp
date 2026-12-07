// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file texture_streamer.hpp
 * @brief Streams the mip levels of cooked textures in and out by how large
 *        they appear on screen, within a texture memory budget.
 *
 * A cooked texture (a plain RGBA8 KTX2 file with its mip chain, stored
 * smallest level first; see assets/ktx2_layout.hpp) loads with its levels
 * up to the floor alone (@c streaming_settings::floor_size), read as one
 * range of the file. Every frame the engine reports, per texture, the most
 * screen pixels any visible draw sampling it covers (@ref
 * collect_texture_demand); @ref plan_residency turns that into the finest
 * level each texture should hold, cut back to the budget the least needed
 * first; and the streamer reads the levels from there down, again as one
 * range, on the I/O thread, highest demand first. A finished read becomes
 * a new GPU texture holding exactly those levels, which replaces the
 * asset's texture: the @ref texture_asset is the stable handle, and its
 * @c generation tells the materials that bound the previous texture to
 * rebuild their bind groups, as a hot reload does. Evicting levels is the
 * same with a shorter range. The asset keeps its source width and height
 * whatever is resident.
 *
 * Main-thread-only, apart from the reads, which the I/O thread runs.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <assets/color.hpp>
#include <assets/ktx2_layout.hpp>
#include <core/export.hpp>
#include <core/vfs/async_io.hpp>
#include <rendering_engine/resources/streaming_settings.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }
    struct render_world;
    struct texture_asset;

    /** @brief How many screen pixels across a texture is drawn this frame. */
    struct texture_demand
    {
        const texture_asset* texture{nullptr};
        float pixels{0.0f};
    };

    /** @brief What the streamer holds and did, for the editor and the frame statistics. */
    struct streaming_stats
    {
        /** @brief Textures streaming. */
        std::size_t textures{0};
        /** @brief Bytes of their resident levels. */
        std::uint64_t resident_bytes{0};
        /** @brief Bytes the levels their demand asks for would take, before the budget. */
        std::uint64_t wanted_bytes{0};
        /** @brief The budget, @c streaming_settings::texture_budget_mb in bytes. */
        std::uint64_t budget_bytes{0};
        /** @brief Reads queued or running on the I/O thread. */
        std::size_t pending_reads{0};
        /** @brief Bytes of texture data uploaded this frame. */
        std::uint64_t uploaded_bytes{0};
        /** @brief Textures whose resident levels changed this frame. */
        std::size_t transitions{0};
        /** @brief Bytes read since the streamer started. */
        std::uint64_t read_bytes_total{0};

        /** @brief Meshes whose cluster pages stream (resources/cluster_streaming.hpp). */
        std::size_t cluster_meshes{0};
        /** @brief Bytes of their resident pages, and the budget they keep to. */
        std::uint64_t cluster_resident_bytes{0};
        std::uint64_t cluster_budget_bytes{0};
        /** @brief Their resident pages, the pages being read, and the pages asked for and not held. */
        std::uint32_t cluster_resident_pages{0};
        std::uint32_t cluster_loading_pages{0};
        std::uint32_t cluster_missing_pages{0};
        /** @brief Pages uploaded and evicted in the latest update. */
        std::uint32_t cluster_uploaded_pages{0};
        std::uint32_t cluster_released_pages{0};
    };

    /**
     * @brief The demand of every texture the draws in @p world sample: for
     *        each visible scene mesh proxy with bounds inside the active
     *        camera's frustum, the diameter of its bounding sphere projected
     *        to a viewport @p viewport_height pixels high, given to every
     *        texture its material samples (the largest such diameter, when
     *        several draws share one). Clears @p out first; leaves it empty
     *        without an active camera.
     */
    ALPHA_API void
    collect_texture_demand(const render_world& world, float viewport_height, std::vector<texture_demand>& out);

    /** @brief See the file comment. */
    class ALPHA_API texture_streamer
    {
    public:
        texture_streamer() = default;
        texture_streamer(const texture_streamer&) = delete;
        texture_streamer& operator=(const texture_streamer&) = delete;
        ~texture_streamer();

        /**
         * @brief Starts streaming onto @p device, reading on @p io (which
         *        must outlive @ref quit), as @p settings say. Without an I/O
         *        thread, or with streaming off, @ref try_load loads nothing.
         */
        void init(gpu::device& device, core::async_io* io, const streaming_settings& settings);

        /** @brief Cancels the reads not started, waits for those running and forgets every texture. */
        void quit();

        /** @brief Whether textures stream. */
        bool enabled() const noexcept
        {
            return m_device != nullptr && m_io != nullptr && m_settings.enabled;
        }

        /**
         * @brief Loads the texture file @p file (as the VFS names it) as a
         *        streamed texture in @p space, with its levels up to the
         *        floor resident, when it is a KTX2 file that can stream;
         *        null otherwise, or when the read or the upload fails
         *        (logged), for the caller to load it whole. @p label names it
         *        in the log.
         */
        std::shared_ptr<texture_asset>
        try_load(const std::filesystem::path& file, assets::color_space space, const std::string& label);

        /**
         * @brief One frame of streaming: uploads the reads that finished,
         *        within the frame's upload allowance, plans the resident
         *        levels from @p demands and the budget, and queues the reads
         *        the plan needs.
         */
        void update(std::span<const texture_demand> demands);

        /** @brief What the streamer holds and did in the latest @ref update. */
        const streaming_stats& stats() const noexcept
        {
            return m_stats;
        }

    private:
        struct entry
        {
            std::weak_ptr<texture_asset> asset;
            std::filesystem::path file;
            std::string label;
            assets::color_space space{assets::color_space::srgb};
            assets::ktx2_layout layout;
            std::uint32_t floor_level{0};
            std::uint32_t resident_first{0};
            // The read in flight, and the first level it holds.
            core::io_ticket ticket;
            std::uint32_t reading_first{0};
            // A read failed: the texture keeps what it holds.
            bool failed{false};
        };

        // Queues the read of levels @p first to the last of @p item.
        void request(entry& item, std::uint32_t first, int priority);
        // Uploads a finished read of @p item; false when it did not fit the
        // frame's allowance and waits for the next frame.
        bool complete(entry& item, std::uint64_t& uploaded);

        gpu::device* m_device{nullptr};
        core::async_io* m_io{nullptr};
        streaming_settings m_settings;
        std::vector<std::unique_ptr<entry>> m_entries;
        streaming_stats m_stats;
    };
} // namespace rendering_engine
