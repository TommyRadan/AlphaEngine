// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file transient_pool.hpp
 * @brief The GPU side of the frame graph's transient textures: allocates
 *        them, placed in shared memory heaps, and publishes them to the
 *        passes.
 *
 * The renderer keeps one pool. Whenever the compiled graph's transients
 * or the view's size change, @ref transient_pool::update creates every
 * transient anew: it asks the device what memory each needs, places them
 * with @ref plan_aliasing so transients whose lifetimes do not overlap
 * share memory, creates one heap per placement heap and every texture in
 * its heap, and releases the previous set through the device's deferred
 * destruction. The pass that creates a transient finds it by name
 * (@ref transient_pool::texture, through @c frame_context::transients) and
 * keeps the render target it builds over it until the handle changes; it
 * publishes it in the frame's store when it hands it on.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_graph.hpp>

namespace rendering_engine
{
    /// The frame graph's transient textures on a device; see the file comment.
    class ALPHA_API transient_pool
    {
    public:
        /// One allocated transient: what the graph declared, and where it lives.
        struct entry
        {
            std::string name;
            transient_texture_desc desc{};
            size_t first{0};
            size_t last{0};
            uint32_t width{0};
            uint32_t height{0};
            gpu::texture texture{};
            /// Index into @ref heaps, and the offset of the texture in it.
            size_t heap{0};
            uint64_t offset{0};
            /// Bytes the texture needs.
            uint64_t size{0};
        };

        transient_pool() = default;
        ~transient_pool() = default;

        transient_pool(const transient_pool&) = delete;
        transient_pool& operator=(const transient_pool&) = delete;

        /**
         * @brief Allocates @p transients at a view rendered at
         *        @p render_width x @p render_height and output at
         *        @p output_width x @p output_height (see
         *        @ref transient_texture_desc::output), unless they and the
         *        sizes are what the pool holds; true when it allocated anew.
         */
        bool update(gpu::device& device,
                    std::span<const graph_transient> transients,
                    uint32_t render_width,
                    uint32_t render_height,
                    uint32_t output_width,
                    uint32_t output_height);

        /// The transient named @p name, or an invalid handle when the graph allocates none of that name.
        gpu::texture texture(std::string_view name) const noexcept;

        /// The entry of the transient named @p name, or null.
        const entry* find(std::string_view name) const noexcept;

        /// Releases every transient and heap.
        void release(gpu::device& device);

        const std::vector<entry>& entries() const noexcept
        {
            return m_entries;
        }

        /// Bytes of each heap, index for index with @ref entry::heap.
        const std::vector<uint64_t>& heaps() const noexcept
        {
            return m_heap_sizes;
        }

        /// Bytes the transients would take with memory of their own each.
        uint64_t unaliased_bytes() const noexcept;

        /// Bytes of the heaps they share.
        uint64_t allocated_bytes() const noexcept;

    private:
        std::vector<graph_transient> m_declared;
        uint32_t m_render_width{0};
        uint32_t m_render_height{0};
        uint32_t m_output_width{0};
        uint32_t m_output_height{0};
        std::vector<entry> m_entries;
        std::vector<gpu::memory_heap> m_heaps;
        std::vector<uint64_t> m_heap_sizes;
    };

    /**
     * @brief A render target over one transient texture, for the pass that
     *        creates the transient: rebuilt whenever the graph hands the
     *        pass a new texture (a resize, a change to the list).
     */
    class ALPHA_API transient_target
    {
    public:
        /**
         * @brief Follows the transient named @p name of @p pool: a target
         *        over its texture, colour only. True when the texture
         *        changed since the last call, so the pass rebuilds what
         *        samples it; the old target is released.
         */
        bool follow(gpu::device& device, const transient_pool& pool, std::string_view name);

        /// Releases the target.
        void release(gpu::device& device);

        gpu::render_target target() const noexcept
        {
            return m_target;
        }

        gpu::texture texture() const noexcept
        {
            return m_texture;
        }

        uint32_t width() const noexcept
        {
            return m_width;
        }

        uint32_t height() const noexcept
        {
            return m_height;
        }

    private:
        gpu::texture m_texture{};
        gpu::render_target m_target{};
        uint32_t m_width{0};
        uint32_t m_height{0};
    };
} // namespace rendering_engine
