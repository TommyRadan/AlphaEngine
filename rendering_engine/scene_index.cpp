// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/scene_index.hpp>

#include <algorithm>
#include <cassert>
#include <cstdlib>

namespace
{
    namespace math = core::math;

    // Half the surface area of @p box: the cost the insertion heuristic
    // weighs, proportional to the chance that a random ray or view meets it.
    float area(const math::aabb& box) noexcept
    {
        const float x = box.max.x - box.min.x;
        const float y = box.max.y - box.min.y;
        const float z = box.max.z - box.min.z;
        return x * y + y * z + z * x;
    }

    bool encloses(const math::aabb& outer, const math::aabb& inner) noexcept
    {
        return outer.min.x <= inner.min.x && outer.min.y <= inner.min.y && outer.min.z <= inner.min.z &&
               outer.max.x >= inner.max.x && outer.max.y >= inner.max.y && outer.max.z >= inner.max.z;
    }

    // The fat box a leaf keeps around @p tight: a tenth of its largest
    // extent on every side, and a few centimetres for a flat or point-like
    // box, so an item that moves a little stays in its leaf.
    math::aabb fatten(const math::aabb& tight) noexcept
    {
        const float largest =
            std::max({tight.max.x - tight.min.x, tight.max.y - tight.min.y, tight.max.z - tight.min.z});
        const float margin = 0.1f * largest + 0.05f;
        const math::vec3 grow{margin, margin, margin};
        return math::aabb{tight.min - grow, tight.max + grow};
    }

    // How much larger than a fresh fat box a leaf's fat box may grow, as an
    // area ratio, before an update refits it around a shrunken item.
    constexpr float max_fat_ratio = 4.0f;
} // namespace

namespace rendering_engine
{
    bool boxes_overlap(const core::math::aabb& a, const core::math::aabb& b) noexcept
    {
        return a.min.x <= b.max.x && a.max.x >= b.min.x && a.min.y <= b.max.y && a.max.y >= b.min.y &&
               a.min.z <= b.max.z && a.max.z >= b.min.z;
    }

    void
    scene_index::insert_or_update(uint32_t id, const core::math::aabb& bounds, uint32_t layer_mask, bool casts_shadow)
    {
        if (id >= m_leaf_of_id.size())
        {
            m_leaf_of_id.resize(static_cast<std::size_t>(id) + 1, null_node);
        }
        uint32_t leaf = m_leaf_of_id[id];
        if (leaf != null_node)
        {
            node& n = m_nodes[leaf];
            const bool fits = encloses(n.box, bounds) && area(n.box) <= max_fat_ratio * area(fatten(bounds));
            if (fits)
            {
                const bool flags_changed = n.layer_mask != layer_mask || n.casts_shadow != casts_shadow;
                n.tight = bounds;
                n.layer_mask = layer_mask;
                n.casts_shadow = casts_shadow;
                if (flags_changed)
                {
                    for (uint32_t index = n.parent; index != null_node; index = m_nodes[index].parent)
                    {
                        refresh(index);
                    }
                }
                return;
            }
            remove_leaf(leaf);
        }
        else
        {
            leaf = allocate_node();
            m_leaf_of_id[id] = leaf;
            ++m_size;
        }

        node& n = m_nodes[leaf];
        n.box = fatten(bounds);
        n.tight = bounds;
        n.id = id;
        n.layer_mask = layer_mask;
        n.casts_shadow = casts_shadow;
        n.height = 1;
        n.children[0] = null_node;
        n.children[1] = null_node;
        insert_leaf(leaf);
    }

    void scene_index::remove(uint32_t id)
    {
        if (!contains(id))
        {
            return;
        }
        const uint32_t leaf = m_leaf_of_id[id];
        remove_leaf(leaf);
        free_node(leaf);
        m_leaf_of_id[id] = null_node;
        --m_size;
    }

    void scene_index::clear()
    {
        m_nodes.clear();
        m_leaf_of_id.clear();
        m_free = null_node;
        m_root = null_node;
        m_size = 0;
    }

    bool scene_index::contains(uint32_t id) const noexcept
    {
        return id < m_leaf_of_id.size() && m_leaf_of_id[id] != null_node;
    }

    int scene_index::height() const noexcept
    {
        return m_root == null_node ? 0 : m_nodes[m_root].height;
    }

    uint32_t scene_index::allocate_node()
    {
        if (m_free == null_node)
        {
            m_nodes.emplace_back();
            return static_cast<uint32_t>(m_nodes.size() - 1);
        }
        // A free node's parent link chains the free list.
        const uint32_t index = m_free;
        m_free = m_nodes[index].parent;
        m_nodes[index] = node{};
        return index;
    }

    void scene_index::free_node(uint32_t index)
    {
        node& n = m_nodes[index];
        n = node{};
        n.parent = m_free;
        m_free = index;
    }

    void scene_index::insert_leaf(uint32_t leaf)
    {
        if (m_root == null_node)
        {
            m_root = leaf;
            m_nodes[leaf].parent = null_node;
            return;
        }

        // Descend toward the sibling that grows the tree's area least: at
        // each node, compare making the leaf its sibling here against the
        // cheapest way of pushing it into either child, counting the area
        // every ancestor gains on the way down.
        const core::math::aabb leaf_box = m_nodes[leaf].box;
        uint32_t index = m_root;
        while (!m_nodes[index].is_leaf())
        {
            const node& n = m_nodes[index];
            const float node_area = area(n.box);
            const float combined_area = area(core::math::merge(n.box, leaf_box));
            const float here = 2.0f * combined_area;
            const float inherited = 2.0f * (combined_area - node_area);

            float descend[2]{};
            for (int c = 0; c < 2; ++c)
            {
                const node& child = m_nodes[n.children[c]];
                const float merged = area(core::math::merge(child.box, leaf_box));
                descend[c] = (child.is_leaf() ? merged : merged - area(child.box)) + inherited;
            }
            if (here < descend[0] && here < descend[1])
            {
                break;
            }
            index = descend[0] <= descend[1] ? n.children[0] : n.children[1];
        }

        // A new parent takes the sibling's place, with the sibling and the
        // leaf as its children.
        const uint32_t sibling = index;
        const uint32_t old_parent = m_nodes[sibling].parent;
        const uint32_t new_parent = allocate_node();
        m_nodes[new_parent].parent = old_parent;
        m_nodes[new_parent].children[0] = sibling;
        m_nodes[new_parent].children[1] = leaf;
        m_nodes[sibling].parent = new_parent;
        m_nodes[leaf].parent = new_parent;
        if (old_parent == null_node)
        {
            m_root = new_parent;
        }
        else
        {
            replace_child(old_parent, sibling, new_parent);
        }
        fix_upwards(new_parent);
    }

    void scene_index::remove_leaf(uint32_t leaf)
    {
        if (leaf == m_root)
        {
            m_root = null_node;
            return;
        }
        const uint32_t parent = m_nodes[leaf].parent;
        const uint32_t grandparent = m_nodes[parent].parent;
        const uint32_t sibling =
            m_nodes[parent].children[0] == leaf ? m_nodes[parent].children[1] : m_nodes[parent].children[0];

        // The sibling takes the parent's place.
        m_nodes[sibling].parent = grandparent;
        free_node(parent);
        m_nodes[leaf].parent = null_node;
        if (grandparent == null_node)
        {
            m_root = sibling;
            return;
        }
        replace_child(grandparent, parent, sibling);
        fix_upwards(grandparent);
    }

    void scene_index::fix_upwards(uint32_t index)
    {
        while (index != null_node)
        {
            index = balance(index);
            refresh(index);
            index = m_nodes[index].parent;
        }
    }

    void scene_index::refresh(uint32_t index)
    {
        node& n = m_nodes[index];
        const node& a = m_nodes[n.children[0]];
        const node& b = m_nodes[n.children[1]];
        n.box = core::math::merge(a.box, b.box);
        n.layer_mask = a.layer_mask | b.layer_mask;
        n.casts_shadow = a.casts_shadow || b.casts_shadow;
        n.height = 1 + std::max(a.height, b.height);
    }

    void scene_index::replace_child(uint32_t parent, uint32_t old_child, uint32_t new_child)
    {
        node& p = m_nodes[parent];
        if (p.children[0] == old_child)
        {
            p.children[0] = new_child;
        }
        else
        {
            assert(p.children[1] == old_child && "a node's parent lists it as a child");
            p.children[1] = new_child;
        }
    }

    uint32_t scene_index::balance(uint32_t index)
    {
        // Refresh first so the heights compared below are current.
        refresh(index);
        const node& a = m_nodes[index];
        if (a.height < 3)
        {
            return index;
        }
        const int32_t difference = m_nodes[a.children[1]].height - m_nodes[a.children[0]].height;
        if (std::abs(difference) <= 1)
        {
            return index;
        }

        // The taller child (`up`) rises into a's place; a keeps the shorter
        // child and takes the shorter of up's children, and up keeps its
        // taller child next to a.
        const int tall_side = difference > 0 ? 1 : 0;
        const uint32_t up = a.children[tall_side];
        const uint32_t parent = a.parent;
        const uint32_t up_first = m_nodes[up].children[0];
        const uint32_t up_second = m_nodes[up].children[1];
        const bool first_taller = m_nodes[up_first].height > m_nodes[up_second].height;
        const uint32_t kept = first_taller ? up_first : up_second;
        const uint32_t given = first_taller ? up_second : up_first;

        m_nodes[up].parent = parent;
        if (parent == null_node)
        {
            m_root = up;
        }
        else
        {
            replace_child(parent, index, up);
        }
        m_nodes[up].children[0] = index;
        m_nodes[up].children[1] = kept;
        m_nodes[index].parent = up;
        m_nodes[index].children[tall_side] = given;
        m_nodes[given].parent = index;

        refresh(index);
        refresh(up);
        return up;
    }

    bool scene_index::validate() const
    {
        if (m_root == null_node)
        {
            return m_size == 0;
        }
        if (m_nodes[m_root].parent != null_node)
        {
            return false;
        }
        std::size_t leaves = 0;
        if (!validate(m_root, null_node, leaves) || leaves != m_size)
        {
            return false;
        }
        std::size_t mapped = 0;
        for (std::size_t id = 0; id < m_leaf_of_id.size(); ++id)
        {
            const uint32_t leaf = m_leaf_of_id[id];
            if (leaf == null_node)
            {
                continue;
            }
            ++mapped;
            if (leaf >= m_nodes.size() || !m_nodes[leaf].is_leaf() || m_nodes[leaf].id != id)
            {
                return false;
            }
        }
        return mapped == m_size;
    }

    bool scene_index::validate(uint32_t index, uint32_t parent, std::size_t& leaves) const
    {
        if (index >= m_nodes.size())
        {
            return false;
        }
        const node& n = m_nodes[index];
        if (n.parent != parent)
        {
            return false;
        }
        if (n.is_leaf())
        {
            ++leaves;
            return n.children[1] == null_node && n.height == 1 && encloses(n.box, n.tight);
        }
        const uint32_t first = n.children[0];
        const uint32_t second = n.children[1];
        if (second == null_node || !validate(first, index, leaves) || !validate(second, index, leaves))
        {
            return false;
        }
        const node& a = m_nodes[first];
        const node& b = m_nodes[second];
        const core::math::aabb merged = core::math::merge(a.box, b.box);
        return n.height == 1 + std::max(a.height, b.height) && std::abs(a.height - b.height) <= 1 &&
               merged.min == n.box.min && merged.max == n.box.max && n.layer_mask == (a.layer_mask | b.layer_mask) &&
               n.casts_shadow == (a.casts_shadow || b.casts_shadow);
    }
} // namespace rendering_engine
