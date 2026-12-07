// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file virtual_texture.hpp
 * @brief Virtual textures on the GPU: the page atlas they share, each
 *        one's page table, and the pages streamed in as the feedback asks
 *        for them.
 *
 * A @ref virtual_texture is a texture of the tiled layout of
 * assets/virtual_texture.hpp whose pages are resident only where a view
 * needs them. Its pages come from a cooked @c .vtex file, read a page at a
 * time on the engine's I/O thread, or from a generator the caller hands
 * over (an image held in memory, pages composited on the fly), run on the
 * job pool when the system has one. The
 * @ref virtual_texture_system, which the asset cache owns, keeps every
 * resident page in one physical atlas (an RGBA8 texture
 * @ref virtual_texturing_settings::atlas_pages pages square, each page with
 * its border, sampled bilinearly), and each texture's page table (an RGBA8
 * texture with a level per level, one texel per page: see
 * virtual_texture_residency.hpp). Every frame the feedback pass
 * (passes/virtual_texture_feedback_pass.hpp) hands it the pages the frame's
 * pixels asked for; @ref virtual_texture_system::update decides with the
 * residency what to read, uploads what arrived into the atlas, at most
 * @ref virtual_texturing_settings::uploads_per_frame pages a frame, and
 * uploads the page table rows that changed.
 *
 * A material samples one through @c shaders/include/virtual_texture.hlsli
 * from four declarations: the page table and the atlas as texture slots,
 * and the layout and pages vectors as @c float4 parameters
 * (@ref virtual_texture::layout_vector, @ref virtual_texture::pages_vector).
 * The feedback pass finds the draws that sample one by the page table among
 * the textures their material binds. This is the software path every
 * backend runs; it needs neither sparse residency nor storage writes from a
 * fragment stage.
 *
 * Main-thread-only, apart from the page reads, which the I/O thread runs.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <assets/virtual_texture.hpp>
#include <core/export.hpp>
#include <core/math/vec4.hpp>
#include <core/vfs/async_io.hpp>
#include <rendering_engine/resources/virtual_texture_residency.hpp>
#include <rendering_engine/resources/virtual_texturing_settings.hpp>

namespace core
{
    struct job_pool;
}

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }
    struct material;
    struct texture_asset;
    class virtual_texture_system;

    /**
     * @brief Writes page @p page, with its border, as
     *        @c layout.page_bytes() bytes of RGBA8 texels into @p out; false
     *        when it cannot, which leaves the page unloaded. Called on a
     *        worker of the job pool, several pages at once, so it reads only
     *        what it holds itself and nothing that changes; a copy of it may
     *        outlive its texture until the pages in flight finish.
     */
    using virtual_page_generator = std::function<bool(const assets::virtual_page& page, std::span<std::byte> out)>;

    /** @brief One virtual texture; see the file comment. Made by @ref virtual_texture_system. */
    class ALPHA_API virtual_texture
    {
    public:
        virtual_texture(const virtual_texture&) = delete;
        virtual_texture& operator=(const virtual_texture&) = delete;
        ~virtual_texture();

        /** @brief The texture's shape. */
        const assets::virtual_texture_layout& layout() const noexcept
        {
            return m_layout;
        }

        /** @brief The name it was made with, for the log. */
        const std::string& label() const noexcept
        {
            return m_label;
        }

        /** @brief Its id in the feedback, while the system holds it. */
        std::optional<std::uint32_t> id() const noexcept
        {
            return m_id;
        }

        /** @brief The page table a material binds (see the file comment). */
        const std::shared_ptr<texture_asset>& page_table() const noexcept
        {
            return m_page_table;
        }

        /** @brief The physical page atlas a material binds. */
        const std::shared_ptr<texture_asset>& atlas() const noexcept
        {
            return m_atlas;
        }

        /**
         * @brief The layout vector the shader reads: the image's share of the
         *        virtual extent across and down, the pages across level 0 and
         *        the level count.
         */
        core::math::vec4 layout_vector() const noexcept;

        /**
         * @brief The pages vector the shader reads: the page size and the
         *        border in texels, one over the atlas's texels across, and 1
         *        for sRGB-encoded texels.
         */
        core::math::vec4 pages_vector() const noexcept;

        /**
         * @brief Binds the texture into @p mat's texture slots @p table_slot
         *        and @p atlas_slot and its float4 parameters @p layout_param
         *        and @p pages_param; false when the material lacks one or the
         *        texture is not held by a system.
         */
        bool bind(material& mat,
                  std::string_view table_slot,
                  std::string_view atlas_slot,
                  std::string_view layout_param,
                  std::string_view pages_param) const;

    private:
        friend class virtual_texture_system;
        virtual_texture() = default;

        virtual_texture_system* m_system{nullptr};
        std::optional<std::uint32_t> m_id;
        assets::virtual_texture_layout m_layout;
        std::string m_label;
        std::shared_ptr<texture_asset> m_page_table;
        std::shared_ptr<texture_asset> m_atlas;
    };

    /** @brief What the virtual texture system holds and did, for a tool and the frame statistics. */
    struct virtual_texturing_stats
    {
        /** @brief The residency's figures. */
        virtual_residency_stats residency{};
        /** @brief Pages uploaded into the atlas in the latest update. */
        std::size_t uploaded_pages{0};
        /** @brief Pages the latest feedback asked for, distinct. */
        std::size_t requested_pages{0};
        /** @brief Bytes of pages read since the system started. */
        std::uint64_t read_bytes_total{0};
    };

    /** @brief See the file comment. */
    class ALPHA_API virtual_texture_system
    {
    public:
        virtual_texture_system() = default;
        virtual_texture_system(const virtual_texture_system&) = delete;
        virtual_texture_system& operator=(const virtual_texture_system&) = delete;
        ~virtual_texture_system();

        /**
         * @brief Starts the system on @p device, reading pages on @p io
         *        (which must outlive @ref quit; null reads a file's pages on
         *        the calling thread), as @p settings say.
         */
        void init(gpu::device& device, core::async_io* io, const virtual_texturing_settings& settings);

        /**
         * @brief Runs the generators on @p jobs (which must outlive the
         *        pages in flight; null runs them on the main thread, in
         *        @ref update).
         */
        void set_jobs(core::job_pool* jobs) noexcept
        {
            m_jobs = jobs;
        }

        /** @brief Cancels the reads not started, waits for those running and lets every texture go. */
        void quit();

        /** @brief Whether virtual textures can be made. */
        bool enabled() const noexcept
        {
            return m_device != nullptr && m_settings.enabled;
        }

        /** @brief The settings the system runs with. */
        const virtual_texturing_settings& settings() const noexcept
        {
            return m_settings;
        }

        /**
         * @brief A virtual texture of the cooked file @p file (a @c .vtex
         *        file as the VFS names it), its pages read as they are
         *        needed; null, logged, when it is not one or the system cannot
         *        take it.
         */
        std::shared_ptr<virtual_texture> open_file(const std::filesystem::path& file, const std::string& label);

        /**
         * @brief A virtual texture of @p layout whose pages @p generator
         *        writes, on the main thread, as they are needed; null,
         *        logged, when the system cannot take it.
         */
        std::shared_ptr<virtual_texture> create(const assets::virtual_texture_layout& layout,
                                                virtual_page_generator generator,
                                                const std::string& label);

        /**
         * @brief A virtual texture of @p image held in memory, cut into pages
         *        of @p page_size texels with @p border texels around each, in
         *        @p space; null, logged, when it cannot be.
         */
        std::shared_ptr<virtual_texture> create_from_image(const assets::image& image,
                                                           assets::color_space space,
                                                           std::uint32_t page_size,
                                                           std::uint32_t border,
                                                           const std::string& label);

        /** @brief The texture whose page table @p table is, among those @p mat binds, if any. */
        const virtual_texture* find(const texture_asset* table) const noexcept;

        /** @brief The first virtual texture @p mat binds a page table of, if any. */
        const virtual_texture* find(const material& mat) const;

        /** @brief Whether any virtual texture is alive. */
        bool any() const noexcept;

        /**
         * @brief One frame of virtual texturing, numbered @p frame: the reads
         *        that finished and the pages generated become uploads into
         *        the atlas, at most the frame's allowance; @p feedback (the
         *        texels a feedback pass read back, possibly none) decides the
         *        pages to read next; and the page table rows that changed are
         *        uploaded.
         */
        void update(std::span<const std::uint32_t> feedback, std::uint64_t frame);

        /** @brief What the system holds and did. */
        virtual_texturing_stats stats() const noexcept;

    private:
        friend class virtual_texture;

        struct source
        {
            // A cooked file read a page at a time, or a generator.
            std::filesystem::path file;
            virtual_page_generator generator;
            virtual_texture* texture{nullptr};
        };

        struct pending_read
        {
            virtual_page_request page;
            core::io_ticket ticket;
        };

        struct arrived_page
        {
            virtual_page_request page;
            std::vector<std::byte> bytes;
        };

        // A page a generator writes on the job pool: the worker fills
        // bytes and sets ok, then done, which the main thread polls.
        struct generated_page
        {
            virtual_page_request page;
            std::vector<std::byte> bytes;
            bool ok{false};
            std::atomic<bool> done{false};
        };

        std::shared_ptr<virtual_texture>
        adopt(const assets::virtual_texture_layout& layout, source origin, const std::string& label);
        bool ensure_atlas(const assets::virtual_texture_layout& layout, const std::string& label);
        void release(virtual_texture& texture);
        void upload_page_tables();

        gpu::device* m_device{nullptr};
        core::async_io* m_io{nullptr};
        virtual_texturing_settings m_settings;
        virtual_texture_residency m_residency;
        // Indexed by texture id.
        std::vector<source> m_sources;
        std::shared_ptr<texture_asset> m_atlas;
        std::uint32_t m_atlas_stride{0};
        core::job_pool* m_jobs{nullptr};
        std::vector<pending_read> m_reads;
        std::vector<std::shared_ptr<generated_page>> m_generating;
        std::vector<arrived_page> m_arrived;
        std::vector<virtual_page_demand> m_demands;
        std::vector<virtual_page_request> m_loads;
        std::vector<std::uint32_t> m_rows;
        virtual_texturing_stats m_stats;
    };
} // namespace rendering_engine
