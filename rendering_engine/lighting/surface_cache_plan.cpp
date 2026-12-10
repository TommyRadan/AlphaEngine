// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/surface_cache_plan.hpp>

#include <algorithm>
#include <numeric>

namespace rendering_engine
{
    namespace
    {
        float component(const core::math::vec3& v, uint32_t axis) noexcept
        {
            return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
        }
    } // namespace

    core::math::mat4 surface_card_projection(const assets::surface_card& card) noexcept
    {
        const uint32_t axis = assets::surface_card_axis(card.face);
        const std::array<uint32_t, 2> tangents = assets::surface_card_tangents(card.face);
        const core::math::vec3 extent = card.max - card.min;
        const float largest = std::max({extent.x, extent.y, extent.z, 1e-6f});
        const float margin = largest * 1e-3f;
        const float width = std::max(component(extent, tangents[0]), 1e-6f);
        const float height = std::max(component(extent, tangents[1]), 1e-6f);
        const float depth = component(extent, axis) + 2.0f * margin;

        // Column-major: element (row, column) at m[column * 4 + row].
        core::math::mat4 projection{};
        projection.m[0] = projection.m[5] = projection.m[10] = projection.m[15] = 0.0f;
        projection.m[tangents[0] * 4 + 0] = 2.0f / width;
        projection.m[12] = -1.0f - 2.0f * component(card.min, tangents[0]) / width;
        projection.m[tangents[1] * 4 + 1] = 2.0f / height;
        projection.m[13] = -1.0f - 2.0f * component(card.min, tangents[1]) / height;
        if (assets::surface_card_side(card.face) > 0.0f)
        {
            projection.m[axis * 4 + 2] = -1.0f / depth;
            projection.m[14] = (component(card.max, axis) + margin) / depth;
        }
        else
        {
            projection.m[axis * 4 + 2] = 1.0f / depth;
            projection.m[14] = -(component(card.min, axis) - margin) / depth;
        }
        projection.m[15] = 1.0f;
        return projection;
    }

    void surface_cache_plan::configure(uint32_t atlas_size, uint32_t min_tile_size, uint32_t capture_budget)
    {
        m_allocator.reset(atlas_size, min_tile_size);
        m_budget = capture_budget;
        m_entries.clear();
        m_captures.clear();
        m_without_room = 0;
    }

    void surface_cache_plan::release(entry& held)
    {
        for (const shadow_atlas_tile& tile : held.tiles)
        {
            m_allocator.release(tile);
        }
        held.tiles.clear();
    }

    void surface_cache_plan::update(std::span<const surface_cache_instance> instances)
    {
        ++m_frame;
        m_captures.clear();
        m_without_room = 0;

        // What is listed again keeps its tiles unless its revision moved;
        // what is not listed gives them back.
        for (const surface_cache_instance& instance : instances)
        {
            const auto it = m_entries.find(instance.key);
            if (it == m_entries.end())
            {
                continue;
            }
            if (it->second.revision != instance.revision || it->second.tiles.size() != instance.cards.size())
            {
                release(it->second);
                m_entries.erase(it);
                continue;
            }
            it->second.seen = m_frame;
        }
        for (auto it = m_entries.begin(); it != m_entries.end();)
        {
            if (it->second.seen != m_frame)
            {
                release(it->second);
                it = m_entries.erase(it);
            }
            else
            {
                ++it;
            }
        }

        // The nearest first, then by key, so equal distances place alike.
        std::vector<std::size_t> order(instances.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::sort(order.begin(),
                  order.end(),
                  [&](std::size_t a, std::size_t b)
                  {
                      if (instances[a].distance != instances[b].distance)
                      {
                          return instances[a].distance < instances[b].distance;
                      }
                      return instances[a].key < instances[b].key;
                  });

        for (const std::size_t index : order)
        {
            const surface_cache_instance& instance = instances[index];
            if (instance.cards.empty())
            {
                continue;
            }
            auto it = m_entries.find(instance.key);
            if (it == m_entries.end())
            {
                entry placed{};
                placed.revision = instance.revision;
                placed.seen = m_frame;
                bool fits = true;
                for (const assets::surface_card& card : instance.cards)
                {
                    shadow_atlas_tile tile{};
                    if (!m_allocator.allocate(std::max(card.width, card.height), tile))
                    {
                        fits = false;
                        break;
                    }
                    placed.tiles.push_back(tile);
                }
                if (!fits)
                {
                    release(placed);
                    ++m_without_room;
                    continue;
                }
                it = m_entries.emplace(instance.key, std::move(placed)).first;
            }
            entry& held = it->second;
            while (held.captured < held.tiles.size() && m_captures.size() < m_budget)
            {
                m_captures.push_back({instance.key, held.captured, held.tiles[held.captured]});
                ++held.captured;
            }
        }
    }

    std::span<const shadow_atlas_tile> surface_cache_plan::tiles(uint64_t key) const noexcept
    {
        const auto it = m_entries.find(key);
        if (it == m_entries.end())
        {
            return {};
        }
        return it->second.tiles;
    }

    uint32_t surface_cache_plan::captured(uint64_t key) const noexcept
    {
        const auto it = m_entries.find(key);
        return it != m_entries.end() ? it->second.captured : 0u;
    }

    surface_cache_counts surface_cache_plan::counts() const noexcept
    {
        surface_cache_counts counts{};
        counts.instances = static_cast<uint32_t>(m_entries.size());
        counts.without_room = m_without_room;
        for (const auto& [key, held] : m_entries)
        {
            counts.cards += static_cast<uint32_t>(held.tiles.size());
            counts.pending += static_cast<uint32_t>(held.tiles.size()) - held.captured;
            for (const shadow_atlas_tile& tile : held.tiles)
            {
                counts.texels += static_cast<uint64_t>(tile.size) * tile.size;
            }
        }
        return counts;
    }
} // namespace rendering_engine
