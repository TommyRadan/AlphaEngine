// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file node_handle.hpp
 * @brief A generational weak reference to a scene-graph node.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

#include <core/export.hpp>

namespace runtime
{
    struct node;

    /**
     * @brief A weak reference to a @ref node that reads as empty once the node
     *        is gone, for code that keeps a node across frames without owning
     *        it — an animator's bones, a pending spawn's parent, the editor's
     *        selection, a script's node.
     *
     * Every node, scene-owned or constructed directly, takes a slot in one
     * process-wide table when it is constructed and gives it back when it is
     * destroyed. A handle names that slot and the slot's generation at the
     * time; destroying the node bumps the generation, so @ref get returns
     * @c nullptr from then on, even after the slot (or the node's address) has
     * been reused by a later node. A raw @c node* cannot tell those apart.
     *
     * A node is released from the table once its components have been freed,
     * so their @c on_destroy hooks still resolve it. A default-constructed
     * handle refers to nothing. Two handles compare equal exactly when they
     * refer to the same node (or are both empty from the start); a handle to
     * a destroyed node never compares equal to one to a live node.
     *
     * Main-thread-only, like nodes themselves: nodes are created, destroyed
     * and resolved on the thread that runs the scenes.
     */
    struct ALPHA_API node_handle
    {
        /** @brief The slot of a handle that refers to nothing. */
        static constexpr std::uint32_t invalid_slot = std::numeric_limits<std::uint32_t>::max();

        std::uint32_t slot{invalid_slot};
        std::uint32_t generation{0};

        /** @brief The node, or @c nullptr when it has been destroyed (or the handle is empty). */
        node* get() const noexcept;

        /** @brief True while the node this handle refers to is alive. */
        bool is_valid() const noexcept
        {
            return get() != nullptr;
        }

        /** @brief Makes this handle refer to nothing. */
        void reset() noexcept
        {
            *this = node_handle{};
        }

        friend bool operator==(const node_handle&, const node_handle&) = default;
    };

    namespace node_registry
    {
        /**
         * @brief Takes a slot for @p target and returns its handle; called by
         *        the node's constructor.
         */
        ALPHA_API node_handle acquire(node& target);

        /**
         * @brief Gives @p handle's slot back and bumps its generation, so
         *        every copy of @p handle reads as empty; called by the node's
         *        destructor.
         */
        ALPHA_API void release(const node_handle& handle) noexcept;

        /** @brief The number of nodes alive in the process. */
        ALPHA_API std::size_t live_count() noexcept;
    } // namespace node_registry
} // namespace runtime
