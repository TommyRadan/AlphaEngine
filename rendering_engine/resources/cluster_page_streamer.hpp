// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file cluster_page_streamer.hpp
 * @brief Streams virtualized geometry's cluster pages: carries out the
 *        plan of a @ref cluster_page_residency, reading each page as a range
 *        of its cooked model through the I/O thread and handing its payload
 *        to the renderer to upload, and releasing the pages it evicts.
 *
 * A mesh's pages come from its cooked model's page section
 * (@c assets::cooked_model_page_section), or from memory for geometry
 * whose hierarchy was built at load (@c assets::cluster_page::bytes). The
 * streamer has no device: the renderer gives it an upload step, which
 * copies a payload into its page pool and answers where the page's
 * geometry words start there, and a release step, which frees a page's
 * place.
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <assets/mesh_data.hpp>
#include <core/export.hpp>
#include <core/vfs/async_io.hpp>
#include <rendering_engine/resources/cluster_page_residency.hpp>

namespace rendering_engine
{
    /** @brief Where a mesh's page payloads are read from. */
    struct cluster_page_source
    {
        /** @brief The cooked model, as the VFS names it; empty when the payloads are in memory. */
        std::filesystem::path file;
        /** @brief Where its page section starts. */
        std::uint64_t section{0};
    };

    /** @brief What the streamer did, for the frame statistics. */
    struct cluster_streaming_stats
    {
        cluster_page_stats residency;
        /** @brief Reads queued or running on the I/O thread. */
        std::uint32_t pending_reads{0};
        /** @brief Pages uploaded and released in the latest update. */
        std::uint32_t uploaded_pages{0};
        std::uint32_t released_pages{0};
        /** @brief Bytes of payload read since the streamer started. */
        std::uint64_t read_bytes_total{0};
    };

    /** @brief See the file comment. */
    class ALPHA_API cluster_page_streamer
    {
    public:
        /**
         * @brief Copies @p payload, the payload of @p page of @p ref's mesh,
         *        where the renderer draws from; returns where the page's
         *        geometry words start there, or @c std::nullopt when it
         *        could not (the load fails and the page is asked for again).
         */
        using upload_step = std::function<std::optional<std::uint32_t>(
            cluster_page_ref ref, const assets::cluster_page& page, std::span<const std::byte> payload)>;
        /** @brief Frees the place of a page the residency evicted. */
        using release_step = std::function<void(cluster_page_ref ref)>;

        cluster_page_streamer() = default;
        cluster_page_streamer(const cluster_page_streamer&) = delete;
        cluster_page_streamer& operator=(const cluster_page_streamer&) = delete;
        ~cluster_page_streamer();

        /**
         * @brief Starts streaming within @p budget_bytes, reading on @p io
         *        (which must outlive @ref quit; without one only in-memory
         *        payloads load), at most @p max_loading pages at once.
         */
        void init(core::async_io* io,
                  std::uint64_t budget_bytes,
                  std::uint32_t max_loading,
                  upload_step upload,
                  release_step release);

        /** @brief Cancels the reads not started, waits for those running and forgets every mesh. */
        void quit();

        /** @brief Sets the budget (see @ref cluster_page_residency::set_budget). */
        void set_budget(std::uint64_t budget_bytes) noexcept
        {
            m_residency.set_budget(budget_bytes);
        }

        /**
         * @brief Streams the pages of @p paging (which the caller keeps alive
         *        until @ref remove_mesh) from @p source; its root pages load
         *        at the next @ref update.
         */
        cluster_mesh_id add_mesh(std::shared_ptr<const assets::cluster_paging> paging, cluster_page_source source);

        /**
         * @brief Takes @p page of @p mesh as resident at @p base without a
         *        read, its payload placed already (a root page placed with its
         *        mesh); see @ref cluster_page_residency::adopt.
         */
        bool adopt(cluster_mesh_id mesh, std::uint32_t page, std::uint32_t base);

        /** @brief Stops streaming a mesh: cancels its reads and releases its resident pages. */
        void remove_mesh(cluster_mesh_id mesh);

        /** @brief Asks for a page this frame (see @ref cluster_page_residency::request). */
        void request(cluster_mesh_id mesh, std::uint32_t page, float priority)
        {
            m_residency.request(mesh, page, priority);
        }

        /**
         * @brief One frame: uploads the pages whose reads finished, plans
         *        the frame's loads and evictions, releases the evicted pages
         *        and queues the reads (an in-memory page uploads at once).
         */
        void update();

        /** @brief The residency the streamer carries out. */
        const cluster_page_residency& residency() const noexcept
        {
            return m_residency;
        }

        /**
         * @brief Where each page of @p mesh starts in the renderer's pool,
         *        as the upload step answered; meaningful for resident pages.
         */
        std::span<const std::uint32_t> page_bases(cluster_mesh_id mesh) const noexcept;

        /** @brief The group table of @p mesh (see @ref write_cluster_group_table). */
        void write_group_table(cluster_mesh_id mesh, std::vector<std::uint32_t>& out) const;

        /** @brief What it did in the latest @ref update. */
        const cluster_streaming_stats& stats() const noexcept
        {
            return m_stats;
        }

    private:
        struct mesh_entry
        {
            std::shared_ptr<const assets::cluster_paging> paging;
            cluster_page_source source;
            std::vector<std::uint32_t> bases;
            // The read in flight of each page that has one.
            std::vector<core::io_ticket> reads;
        };

        // Hands @p payload to the upload step and settles the page.
        void finish(cluster_page_ref ref, std::span<const std::byte> payload);

        core::async_io* m_io{nullptr};
        upload_step m_upload;
        release_step m_release;
        cluster_page_residency m_residency;
        std::vector<mesh_entry> m_meshes;
        cluster_streaming_stats m_stats;
    };
} // namespace rendering_engine
