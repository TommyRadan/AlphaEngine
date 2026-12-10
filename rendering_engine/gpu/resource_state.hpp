// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file resource_state.hpp
 * @brief Resource states and the tracker that turns a command buffer's
 *        uses of textures and buffers into the minimal set of
 *        transitions (barriers) between them.
 *
 * A backend records every use of a resource through a
 * @ref resource_state_tracker: a render-pass attachment, a texture or
 * buffer bound to a compute pass, a copy source or destination, the
 * present of a swapchain image. The tracker knows the state each
 * subresource (one mip level of one array layer) is in, and when a use
 * asks for a different one it records a transition, which the backend
 * turns into its own barrier (a Vulkan @c VkImageMemoryBarrier2, a D3D12
 * resource barrier). The tracker itself knows nothing of a graphics API,
 * so its rules are the same on every backend and are unit-tested
 * without a device.
 *
 * @par Resting states
 * Between command buffers every resource is in its @em resting state:
 * @ref resource_state::shader_read for a sampled texture, the read
 * states of @ref buffer_read_states for a buffer, @ref
 * resource_state::present for a swapchain image. A tracker is local to
 * one command buffer: it starts every resource from the state the
 * resource was in before the command buffer (its resting state, or
 * @ref resource_state::undefined for one whose contents were never
 * written), and @ref resource_state_tracker::rest_all returns everything
 * it moved to its resting state before the command buffer ends.
 * Command buffers can therefore be recorded in one order and submitted
 * in another, and an upload batch can run ahead of a frame that was
 * recorded first, without either seeing a state the other left behind.
 *
 * @par Transitions
 * - A use in the state a subresource is already in records nothing when
 *   the state only reads, and a transition from the state to itself when
 *   it writes (a render target loaded by the pass after the one that
 *   wrote it, two dispatches writing one storage image): the backend
 *   issues that as a memory dependency with no layout change.
 * - Every use until the next @ref resource_state_tracker::take is
 *   coalesced per subresource into one transition from the state the
 *   subresource was in at the last take to the state of its last use,
 *   so returning an attachment to rest and opening it again as an
 *   attachment of the next pass costs one barrier, not two.
 * - A use that does not need the previous contents (an attachment that
 *   is cleared or discarded at load) marks its transition @c discard:
 *   the backend may then transition from an undefined layout.
 * - Transitions whose subresources are adjacent mips of one layer, then
 *   identical mip runs of adjacent layers, are merged into one range.
 *
 * @par Holds
 * A use can be held (@ref resource_state_tracker::hold_texture): until
 * the next @ref resource_state_tracker::take, @ref
 * resource_state_tracker::rest_all leaves it where it is. A frame graph
 * declares the state a pass enters each resource in and holds it, so the
 * rest that opens the pass's first render pass returns everything else
 * and keeps those, all in the one barrier the take issues.
 *
 * @par Queue ownership
 * Each subresource has an owning queue (@ref queue_kind). A resource
 * handed to another queue family (async compute, a transfer queue) is
 * released by the tracker of the queue that owns it
 * (@ref resource_state_tracker::release_texture) and acquired by the
 * tracker of the queue that takes it over
 * (@ref resource_state_tracker::acquire_texture), each recording an
 * ownership transfer in its own command buffer; the state does not
 * change across the transfer, so both halves name the same layout. A
 * use of a subresource the tracker's queue does not own is refused.
 */

#pragma once

#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

#include <core/export.hpp>

namespace rendering_engine::gpu
{
    /**
     * @brief How a resource is used, which decides the layout of an
     *        image and the stages and accesses a barrier waits for and
     *        makes visible. One bit each.
     *
     * A texture is in exactly one state at a time. A buffer may be in a
     * union of read states (@ref buffer_read_states), since reads of
     * different kinds need no barrier between them; a write state always
     * stands alone.
     */
    enum class resource_state : uint32_t
    {
        undefined = 0,              /**< Contents undefined: never written, or discarded. */
        render_target = 1u << 0,    /**< Colour attachment, read (blending, load) and written. */
        depth_write = 1u << 1,      /**< Depth-stencil attachment with depth writes. */
        depth_read = 1u << 2,       /**< Read-only depth-stencil attachment, also sampleable. */
        shader_read = 1u << 3,      /**< Sampled or read as a storage resource by any shader stage. */
        storage = 1u << 4,          /**< Storage image or buffer written (and read) by a shader. */
        copy_src = 1u << 5,         /**< Source of a copy or blit. */
        copy_dst = 1u << 6,         /**< Destination of a copy, blit or fill. */
        present = 1u << 7,          /**< A swapchain image handed to the presentation engine. */
        vertex_buffer = 1u << 8,    /**< Vertex input. */
        index_buffer = 1u << 9,     /**< Index input. */
        uniform_buffer = 1u << 10,  /**< Uniform reads by any shader stage. */
        indirect_buffer = 1u << 11, /**< Indirect draw or dispatch arguments. */
        host_read = 1u << 12,       /**< Read back by the host once the queue has finished. */
        shading_rate = 1u << 13,    /**< A render pass's shading rate image (gpu/shading_rate.hpp). */
    };

    constexpr resource_state operator|(resource_state a, resource_state b) noexcept
    {
        return static_cast<resource_state>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
    }

    constexpr resource_state operator&(resource_state a, resource_state b) noexcept
    {
        return static_cast<resource_state>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
    }

    /// The states that write: a use in one of them always orders against the previous use.
    constexpr resource_state resource_state_writes = resource_state::render_target | resource_state::depth_write |
                                                     resource_state::storage | resource_state::copy_dst;

    /// Every read state a buffer can combine; also a buffer's usual resting state.
    constexpr resource_state buffer_read_states = resource_state::vertex_buffer | resource_state::index_buffer |
                                                  resource_state::uniform_buffer | resource_state::indirect_buffer |
                                                  resource_state::shader_read | resource_state::copy_src |
                                                  resource_state::host_read;

    /// True when @p state includes a write.
    constexpr bool is_write_state(resource_state state) noexcept
    {
        return (state & resource_state_writes) != resource_state::undefined;
    }

    /// True when every bit of @p part is in @p whole.
    constexpr bool state_contains(resource_state whole, resource_state part) noexcept
    {
        return (whole & part) == part;
    }

    /// The queue a resource is owned by and a tracker records for.
    enum class queue_kind : uint8_t
    {
        graphics,
        compute,
        transfer,
    };

    /**
     * @brief A block of subresources: @ref mip_count levels from
     *        @ref base_mip of @ref layer_count layers from
     *        @ref base_layer. A count of @ref remaining reaches the end
     *        of the resource.
     */
    struct subresource_range
    {
        static constexpr uint32_t remaining = UINT32_MAX;

        uint32_t base_mip{0};
        uint32_t mip_count{remaining};
        uint32_t base_layer{0};
        uint32_t layer_count{remaining};

        bool operator==(const subresource_range&) const = default;
    };

    /// One level of one layer.
    constexpr subresource_range single_subresource(uint32_t mip, uint32_t layer) noexcept
    {
        return subresource_range{mip, 1, layer, 1};
    }

    /**
     * @brief What the tracker needs to know about a texture the first
     *        time a command buffer uses it.
     */
    struct texture_track_desc
    {
        uint32_t mip_levels{1};
        uint32_t array_layers{1};
        /// The state every subresource is in before the command buffer.
        resource_state initial{resource_state::undefined};
        /// The state @ref resource_state_tracker::rest_all returns it to.
        resource_state resting{resource_state::shader_read};
    };

    /**
     * @brief A state change of a block of a texture's subresources, for
     *        the backend to issue as one barrier.
     *
     * @c src_queue and @c dst_queue differ for one half of an ownership
     * transfer; @c before and @c after are then equal.
     */
    struct texture_transition
    {
        uint64_t key{0};
        subresource_range range{};
        resource_state before{resource_state::undefined};
        resource_state after{resource_state::undefined};
        /// The previous contents need not be kept.
        bool discard{false};
        queue_kind src_queue{queue_kind::graphics};
        queue_kind dst_queue{queue_kind::graphics};

        bool operator==(const texture_transition&) const = default;
    };

    /// A state change of a whole buffer.
    struct buffer_transition
    {
        uint64_t key{0};
        resource_state before{resource_state::undefined};
        resource_state after{resource_state::undefined};
        queue_kind src_queue{queue_kind::graphics};
        queue_kind dst_queue{queue_kind::graphics};

        bool operator==(const buffer_transition&) const = default;
    };

    /**
     * @brief The transitions of one barrier: every one of them may run
     *        at once, and no two touch the same subresource.
     */
    struct transition_batch
    {
        std::vector<texture_transition> textures;
        std::vector<buffer_transition> buffers;

        bool empty() const noexcept
        {
            return textures.empty() && buffers.empty();
        }
    };

    /**
     * @brief Per-command-buffer state of every texture and buffer it
     *        uses, and the transitions between those uses.
     *
     * Resources are named by a 64-bit key the backend chooses (a handle
     * id, or a tagged id for what has no handle, like a swapchain
     * image); a texture and a buffer never share a key. The tracker is
     * recorded on one thread. See the file comment for the rules.
     */
    class ALPHA_API resource_state_tracker
    {
    public:
        explicit resource_state_tracker(queue_kind queue = queue_kind::graphics) noexcept;

        /// The queue whose command buffer this tracker records.
        queue_kind queue() const noexcept
        {
            return m_queue;
        }

        /**
         * @brief Use @p range of texture @p key in @p state.
         *
         * @p desc is read the first time the texture is used and must
         * describe the same texture on every later call. @p discard
         * says the use does not need the previous contents. Returns
         * false, recording nothing, when the range is empty or outside
         * the texture or a subresource in it is owned by another queue.
         */
        bool use_texture(uint64_t key,
                         const texture_track_desc& desc,
                         subresource_range range,
                         resource_state state,
                         bool discard = false);

        /**
         * @brief Use buffer @p key in @p state.
         *
         * @p initial and @p resting are read the first time the buffer
         * is used. A read the buffer's current read states already
         * cover records nothing; a read after a write moves the buffer
         * to its resting state when that covers the read, so every later
         * read of the command buffer is free. Returns false when the
         * buffer is owned by another queue.
         */
        bool use_buffer(uint64_t key, resource_state initial, resource_state resting, resource_state state);

        /**
         * @brief Hand @p range of texture @p key to queue @p to, in the
         *        state it is in now: records the release half of the
         *        ownership transfer. Later uses of the range are refused
         *        until it is acquired back. Returns false when the range
         *        is invalid or not owned by this tracker's queue.
         */
        bool release_texture(uint64_t key, const texture_track_desc& desc, subresource_range range, queue_kind to);

        /**
         * @brief Take over @p range of texture @p key from queue
         *        @p from, which released it in @p state: records the
         *        acquire half of the transfer. Returns false when the
         *        range is invalid or already owned by this queue.
         */
        bool acquire_texture(uint64_t key,
                             const texture_track_desc& desc,
                             subresource_range range,
                             queue_kind from,
                             resource_state state);

        /// The buffer counterparts of @ref release_texture and @ref acquire_texture.
        bool release_buffer(uint64_t key, resource_state initial, resource_state resting, queue_kind to);
        bool acquire_buffer(
            uint64_t key, resource_state initial, resource_state resting, queue_kind from, resource_state state);

        /**
         * @brief Keep @p range of texture @p key in the state it is in
         *        through every @ref rest_all until the next @ref take or
         *        @ref release_holds. Returns false, holding nothing, when
         *        the range is empty or outside the texture.
         */
        bool hold_texture(uint64_t key, const texture_track_desc& desc, subresource_range range);

        /// Drop every hold before the next @ref take does.
        void release_holds() noexcept;

        /**
         * @brief Return every subresource and buffer the command buffer
         *        moved out of its resting state back to it, except what
         *        this queue has released and what is held.
         */
        void rest_all();

        /// True when @ref take would return at least one transition.
        bool has_pending() const noexcept;

        /**
         * @brief The transitions recorded since the last call, in the
         *        order they have to be issued: one barrier per batch.
         *        Transitions that order nothing (a read to the same read
         *        state) are dropped. Releases every hold.
         */
        std::vector<transition_batch> take();

        /// The current state of one subresource, @ref resource_state::undefined for an untracked one.
        resource_state texture_state(uint64_t key, uint32_t mip, uint32_t layer) const;
        /// The current state of a buffer, @ref resource_state::undefined for an untracked one.
        resource_state buffer_state(uint64_t key) const;

        /// Forget every resource and every pending transition.
        void reset();

    private:
        // One subresource (or a buffer): its state and owner, and the
        // pending record of the current batch it coalesces into.
        struct sub_state
        {
            resource_state state{resource_state::undefined};
            queue_kind owner{queue_kind::graphics};
            // Index into m_records of this subresource's record in batch
            // m_record_batch, valid while that batch is m_batch.
            uint32_t record{0};
            uint32_t record_batch{UINT32_MAX};
            // Kept out of rest_all until the next take (see hold_texture).
            bool held{false};
        };

        struct texture_entry
        {
            texture_track_desc desc;
            std::vector<sub_state> subs;
            bool dirty{false};
        };

        struct buffer_entry
        {
            resource_state resting{buffer_read_states};
            sub_state sub;
            bool dirty{false};
        };

        // A pending transition of one subresource (sub_index) or buffer
        // (is_buffer), in barrier batch @c batch.
        struct record
        {
            uint64_t key{0};
            uint32_t sub_index{0};
            uint32_t batch{0};
            resource_state before{resource_state::undefined};
            resource_state after{resource_state::undefined};
            bool discard{false};
            bool is_buffer{false};
            bool ownership{false};
            queue_kind src_queue{queue_kind::graphics};
            queue_kind dst_queue{queue_kind::graphics};
        };

        // Whether @p r has to be issued: it changes the state, the
        // owner or the contents, or orders a write after a use.
        static bool orders(const record& r) noexcept;
        texture_entry& texture_for(uint64_t key, const texture_track_desc& desc);
        buffer_entry& buffer_for(uint64_t key, resource_state initial, resource_state resting);
        // Resolve @p range against @p entry; false when it is empty or out of bounds.
        static bool resolve(const texture_entry& entry, subresource_range& range);
        // Coalesce a state change of @p sub into its record of the current batch.
        void
        change(uint64_t key, uint32_t sub_index, bool is_buffer, sub_state& sub, resource_state state, bool discard);
        // Record one half of an ownership transfer for @p sub in a batch of its own.
        void transfer(uint64_t key, uint32_t sub_index, bool is_buffer, sub_state& sub, queue_kind src, queue_kind dst);

        queue_kind m_queue;
        std::unordered_map<uint64_t, texture_entry> m_textures;
        std::unordered_map<uint64_t, buffer_entry> m_buffers;
        std::vector<record> m_records;
        // The texture subresources held, as (key, subresource index).
        std::vector<std::pair<uint64_t, uint32_t>> m_held;
        // The barrier batch new records go into; an ownership transfer
        // opens a new one so no batch holds two transitions of one
        // subresource.
        uint32_t m_batch{0};
    };
} // namespace rendering_engine::gpu
