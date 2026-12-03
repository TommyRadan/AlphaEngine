// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene_index.hpp
 * @brief A dynamic bounding volume hierarchy over the world bounds of the
 *        mesh proxies, which the culling of every pass and gameplay's
 *        spatial queries walk instead of testing every proxy.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include <core/export.hpp>
#include <core/job_pool.hpp>
#include <core/math/aabb.hpp>

namespace rendering_engine
{
    /**
     * @brief Which items a @ref scene_index query considers at all, before
     *        their bounds are tested: those whose layer bits share one with
     *        @ref layer_mask, and, with @ref shadow_casters_only, only those
     *        that cast shadows.
     */
    struct scene_index_filter
    {
        uint32_t layer_mask{~0u};
        bool shadow_casters_only{false};
    };

    /**
     * @brief A dynamic bounding volume hierarchy of boxes, each item named
     *        by a caller-chosen id (the render world uses its mesh proxies'
     *        handle indices).
     *
     * A binary tree whose leaves hold one item each: the item's tight box,
     * its layer bits and whether it casts shadows, inside a "fat" box a
     * little larger than the tight one, so an item that moves a little stays
     * in its leaf. An internal node holds the union of its children's boxes
     * and of their layer bits, and whether any item below it casts shadows,
     * so a query skips a whole subtree that its filter or its shape rules
     * out. Items are inserted where they add the least surface area to the
     * tree, and the tree is kept balanced by rotations on the way up (after
     * Box2D's dynamic tree), so an insert, a removal and a move that leaves
     * the fat box are O(log n); the shape of the tree depends only on the
     * order of the calls, never on addresses or timing.
     *
     * A query takes an overlap test of a box (a frustum's plane test, a box
     * intersection, a light-space reach) and reports the items whose tight
     * box passes it and the filter. The test must be **monotone**: when it
     * fails for a box, it fails for every box inside that one. Every leaf
     * reports exactly what testing the item's tight box on its own would,
     * so a query returns exactly the items a walk over all of them would.
     * @ref query marks the result in an array indexed by id; it splits the
     * walk over the job pool's workers once the tree is large enough, each
     * worker walking its own subtrees and writing only its items' marks.
     *
     * Not thread-safe to modify; the queries only read and may run
     * concurrently with each other.
     */
    class ALPHA_API scene_index
    {
    public:
        /** @brief The value of a node link that names no node. */
        static constexpr uint32_t null_node = ~0u;

        /** @brief Below this many items a query never splits over the job pool. */
        static constexpr std::size_t parallel_threshold = 4096;

        /**
         * @brief Inserts item @p id with tight box @p bounds, or updates it
         *        when it is already in the index.
         *
         * An update that keeps the box inside the item's fat box only
         * rewrites the leaf (and, when the layer bits or the shadow flag
         * changed, the ancestors' unions); one that leaves it, or shrinks it
         * to far less than the fat box, moves the item to a new leaf.
         */
        void insert_or_update(uint32_t id, const core::math::aabb& bounds, uint32_t layer_mask, bool casts_shadow);

        /** @brief Removes item @p id. No-op when it is not in the index. */
        void remove(uint32_t id);

        /** @brief Removes every item. */
        void clear();

        /** @brief Whether item @p id is in the index. */
        bool contains(uint32_t id) const noexcept;

        /** @brief Number of items. */
        std::size_t size() const noexcept
        {
            return m_size;
        }

        /**
         * @brief One past the largest id ever inserted since the last
         *        @ref clear: the size a mark array handed to @ref query
         *        needs.
         */
        std::size_t id_capacity() const noexcept
        {
            return m_leaf_of_id.size();
        }

        /** @brief Height of the tree: 0 when empty, 1 for a single leaf. */
        int height() const noexcept;

        /**
         * @brief Whether every structural invariant holds: links agree both
         *        ways, every box, layer union, shadow flag and height
         *        matches its children, every leaf's fat box holds its tight
         *        box, and every subtree is balanced to within one level.
         *        For tests.
         */
        bool validate() const;

        /**
         * @brief Calls @p visit(id) for every item that passes @p filter and
         *        whose tight box passes the monotone test @p overlaps, on the
         *        calling thread, in tree order.
         */
        template<class Overlaps, class Visit>
        void visit(const Overlaps& overlaps, scene_index_filter filter, Visit&& visit) const
        {
            if (m_root != null_node)
            {
                walk(m_root, overlaps, filter, visit);
            }
        }

        /**
         * @brief Resizes @p marks to @ref id_capacity, clears it, and sets
         *        @p marks[id] to 1 for every item @ref visit would report.
         *
         * With @p jobs, and at least @ref parallel_threshold items, the tree
         * is cut into a few subtrees per thread and @c job_pool::parallel_for
         * walks them; otherwise the calling thread walks it alone. Either way
         * the marks are the same.
         */
        template<class Overlaps>
        void query(const Overlaps& overlaps,
                   scene_index_filter filter,
                   core::job_pool* jobs,
                   std::vector<uint8_t>& marks) const
        {
            marks.assign(id_capacity(), 0);
            if (m_root == null_node)
            {
                return;
            }
            const auto mark = [&marks](uint32_t id) { marks[id] = 1; };
            if (jobs == nullptr || jobs->worker_count() == 0 || m_size < parallel_threshold)
            {
                walk(m_root, overlaps, filter, mark);
                return;
            }
            const std::vector<uint32_t> roots =
                split(overlaps, filter, static_cast<std::size_t>(jobs->worker_count() + 1) * subtrees_per_thread);
            jobs->parallel_for(roots.size(), [&](std::size_t i) { walk(roots[i], overlaps, filter, mark); }, 1);
        }

    private:
        static constexpr std::size_t subtrees_per_thread = 4;

        struct node
        {
            // A leaf's fat box, or the union of an internal node's children.
            core::math::aabb box{};
            // A leaf's tight box: the one queries test.
            core::math::aabb tight{};
            uint32_t parent{null_node};
            uint32_t children[2]{null_node, null_node};
            // A leaf's item id.
            uint32_t id{0};
            // A leaf's layer bits, or the union of the items' below it.
            uint32_t layer_mask{0};
            // 1 for a leaf, one more than the taller child otherwise;
            // 0 for a node on the free list.
            int32_t height{0};
            // Whether the leaf's item, or any item below the node, casts.
            bool casts_shadow{false};

            bool is_leaf() const noexcept
            {
                return children[0] == null_node;
            }
        };

        // Whether a query with @p filter can find anything under @p n.
        static bool admits(const node& n, scene_index_filter filter) noexcept
        {
            return (n.layer_mask & filter.layer_mask) != 0 && (!filter.shadow_casters_only || n.casts_shadow);
        }

        template<class Overlaps, class Visit>
        void walk(uint32_t from, const Overlaps& overlaps, scene_index_filter filter, Visit&& visit) const
        {
            // Depth-first with an explicit stack, which holds at most one
            // pending sibling per level of the subtree.
            std::vector<uint32_t> stack;
            stack.reserve(stack_reserve);
            stack.push_back(from);
            while (!stack.empty())
            {
                const node& n = m_nodes[stack.back()];
                stack.pop_back();
                if (!admits(n, filter))
                {
                    continue;
                }
                if (n.is_leaf())
                {
                    if (overlaps(n.tight))
                    {
                        visit(n.id);
                    }
                    continue;
                }
                if (!overlaps(n.box))
                {
                    continue;
                }
                stack.push_back(n.children[1]);
                stack.push_back(n.children[0]);
            }
        }

        // Cuts the part of the tree a query can reach into at least
        // @p target subtrees (fewer when it has fewer leaves) by expanding
        // the internal nodes that pass, breadth first; each subtree is then
        // walked on its own, and every node is tested exactly once, either
        // here or in its subtree's walk.
        template<class Overlaps>
        std::vector<uint32_t> split(const Overlaps& overlaps, scene_index_filter filter, std::size_t target) const
        {
            std::vector<uint32_t> frontier{m_root};
            std::vector<uint32_t> next;
            while (frontier.size() < target)
            {
                next.clear();
                bool expanded = false;
                for (const uint32_t index : frontier)
                {
                    const node& n = m_nodes[index];
                    if (n.is_leaf())
                    {
                        next.push_back(index);
                        continue;
                    }
                    if (!admits(n, filter) || !overlaps(n.box))
                    {
                        continue;
                    }
                    next.push_back(n.children[0]);
                    next.push_back(n.children[1]);
                    expanded = true;
                }
                frontier.swap(next);
                if (!expanded)
                {
                    break;
                }
            }
            return frontier;
        }

        // Room a walk's stack reserves: more than a balanced tree of
        // 2^32 leaves is deep.
        static constexpr std::size_t stack_reserve = 64;

        uint32_t allocate_node();
        void free_node(uint32_t index);
        void insert_leaf(uint32_t leaf);
        void remove_leaf(uint32_t leaf);
        // Rebalances and refreshes every node from @p index up to the root.
        void fix_upwards(uint32_t index);
        // Recomputes an internal node's box, layers, shadow flag and height
        // from its children.
        void refresh(uint32_t index);
        // Rotates the taller grandchild of @p index above it when its
        // children's heights differ by more than one; returns the node now
        // at its place.
        uint32_t balance(uint32_t index);
        void replace_child(uint32_t parent, uint32_t old_child, uint32_t new_child);
        bool validate(uint32_t index, uint32_t parent, std::size_t& leaves) const;

        std::vector<node> m_nodes;
        uint32_t m_free{null_node};
        uint32_t m_root{null_node};
        std::size_t m_size{0};
        // The leaf holding each id, or null_node.
        std::vector<uint32_t> m_leaf_of_id;
    };

    /**
     * @brief Whether @p marks, as @ref scene_index::query fills it, marks
     *        item @p id; false for an id past its end.
     */
    inline bool is_marked(const std::vector<uint8_t>& marks, uint32_t id) noexcept
    {
        return id < marks.size() && marks[id] != 0;
    }

    /** @brief Whether boxes @p a and @p b overlap (touching counts). */
    ALPHA_API bool boxes_overlap(const core::math::aabb& a, const core::math::aabb& b) noexcept;
} // namespace rendering_engine
