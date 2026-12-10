// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/global_distance_field.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace rendering_engine
{
    namespace
    {
        namespace math = core::math;

        int32_t wrap(int32_t value, int32_t modulus) noexcept
        {
            const int32_t remainder = value % modulus;
            return remainder < 0 ? remainder + modulus : remainder;
        }

        math::aabb grown(const math::aabb& box, float by) noexcept
        {
            const math::vec3 margin{by, by, by};
            return math::aabb{box.min - margin, box.max + margin};
        }

        bool overlaps(const math::aabb& a, const math::aabb& b) noexcept
        {
            return a.min.x <= b.max.x && b.min.x <= a.max.x && a.min.y <= b.max.y && b.min.y <= a.max.y &&
                   a.min.z <= b.max.z && b.min.z <= a.max.z;
        }
    } // namespace

    float level_voxel(uint32_t level) noexcept
    {
        return global_distance_field_voxel * static_cast<float>(1u << level);
    }

    float level_reach(uint32_t level) noexcept
    {
        return global_distance_field_reach_cells * level_voxel(level);
    }

    float level_chunk_size(uint32_t level) noexcept
    {
        return static_cast<float>(global_distance_field_chunk) * level_voxel(level);
    }

    distance_field_chunk level_window(const core::math::vec3& camera, uint32_t level) noexcept
    {
        const float size = level_chunk_size(level);
        const auto half = static_cast<int32_t>(global_distance_field_chunks / 2);
        const auto chunk_of = [&](float coordinate)
        { return static_cast<int32_t>(std::floor(coordinate / size)) - half + 1; };
        return distance_field_chunk{chunk_of(camera.x), chunk_of(camera.y), chunk_of(camera.z)};
    }

    core::math::aabb chunk_bounds(const distance_field_chunk& chunk, uint32_t level) noexcept
    {
        const float size = level_chunk_size(level);
        const math::vec3 min{
            static_cast<float>(chunk.x) * size, static_cast<float>(chunk.y) * size, static_cast<float>(chunk.z) * size};
        return math::aabb{min, min + math::vec3{size, size, size}};
    }

    bool in_window(const distance_field_chunk& chunk, const distance_field_chunk& window) noexcept
    {
        const auto count = static_cast<int32_t>(global_distance_field_chunks);
        return chunk.x >= window.x && chunk.x < window.x + count && chunk.y >= window.y && chunk.y < window.y + count &&
               chunk.z >= window.z && chunk.z < window.z + count;
    }

    uint32_t chunk_slot(const distance_field_chunk& chunk) noexcept
    {
        const auto count = static_cast<int32_t>(global_distance_field_chunks);
        const auto x = static_cast<uint32_t>(wrap(chunk.x, count));
        const auto y = static_cast<uint32_t>(wrap(chunk.y, count));
        const auto z = static_cast<uint32_t>(wrap(chunk.z, count));
        return (z * global_distance_field_chunks + y) * global_distance_field_chunks + x;
    }

    std::array<uint32_t, 3> cell_texel(const std::array<int32_t, 3>& cell) noexcept
    {
        const auto resolution = static_cast<int32_t>(global_distance_field_resolution);
        return {static_cast<uint32_t>(wrap(cell[0], resolution)),
                static_cast<uint32_t>(wrap(cell[1], resolution)),
                static_cast<uint32_t>(wrap(cell[2], resolution))};
    }

    std::vector<distance_field_chunk> exposed_chunks(const distance_field_chunk& from, const distance_field_chunk& to)
    {
        std::vector<distance_field_chunk> exposed;
        const auto count = static_cast<int32_t>(global_distance_field_chunks);
        for (int32_t z = to.z; z < to.z + count; ++z)
        {
            for (int32_t y = to.y; y < to.y + count; ++y)
            {
                for (int32_t x = to.x; x < to.x + count; ++x)
                {
                    const distance_field_chunk chunk{x, y, z};
                    if (!in_window(chunk, from))
                    {
                        exposed.push_back(chunk);
                    }
                }
            }
        }
        return exposed;
    }

    std::vector<distance_field_chunk>
    chunks_reached(const core::math::aabb& box, uint32_t level, const distance_field_chunk& window)
    {
        std::vector<distance_field_chunk> reached;
        const math::aabb reach = grown(box, level_reach(level));
        const float size = level_chunk_size(level);
        const auto count = static_cast<int32_t>(global_distance_field_chunks);
        const auto first = [&](float coordinate, int32_t start)
        { return std::max(start, static_cast<int32_t>(std::floor(coordinate / size))); };
        const auto last = [&](float coordinate, int32_t start)
        { return std::min(start + count - 1, static_cast<int32_t>(std::floor(coordinate / size))); };
        if (!std::isfinite(reach.min.x + reach.min.y + reach.min.z + reach.max.x + reach.max.y + reach.max.z))
        {
            return reached;
        }
        for (int32_t z = first(reach.min.z, window.z); z <= last(reach.max.z, window.z); ++z)
        {
            for (int32_t y = first(reach.min.y, window.y); y <= last(reach.max.y, window.y); ++y)
            {
                for (int32_t x = first(reach.min.x, window.x); x <= last(reach.max.x, window.x); ++x)
                {
                    reached.push_back(distance_field_chunk{x, y, z});
                }
            }
        }
        return reached;
    }

    bool instance_reaches(const core::math::aabb& bounds, const distance_field_chunk& chunk, uint32_t level) noexcept
    {
        return overlaps(grown(bounds, level_reach(level)), chunk_bounds(chunk, level));
    }

    void global_distance_field_plan::reset() noexcept
    {
        m_levels = {};
        m_seen.clear();
        m_updates.clear();
        m_instance_list.clear();
    }

    bool global_distance_field_plan::ready(uint32_t level) const noexcept
    {
        const level_state& state = m_levels[level];
        return state.placed && std::none_of(state.chunks.begin(),
                                            state.chunks.end(),
                                            [](chunk_state chunk) { return chunk == chunk_state::missing; });
    }

    uint32_t global_distance_field_plan::pending_chunks() const noexcept
    {
        uint32_t pending = 0;
        for (const level_state& state : m_levels)
        {
            pending +=
                static_cast<uint32_t>(std::count_if(state.chunks.begin(),
                                                    state.chunks.end(),
                                                    [](chunk_state chunk) { return chunk != chunk_state::current; }));
        }
        return pending;
    }

    uint32_t global_distance_field_plan::missing_chunks() const noexcept
    {
        uint32_t missing = 0;
        for (const level_state& state : m_levels)
        {
            missing +=
                static_cast<uint32_t>(std::count(state.chunks.begin(), state.chunks.end(), chunk_state::missing));
        }
        return missing;
    }

    void global_distance_field_plan::invalidate(const core::math::aabb& bounds)
    {
        for (uint32_t level = 0; level < global_distance_field_levels; ++level)
        {
            level_state& state = m_levels[level];
            if (!state.placed)
            {
                continue;
            }
            for (const distance_field_chunk& chunk : chunks_reached(bounds, level, state.window))
            {
                chunk_state& slot = state.chunks[chunk_slot(chunk)];
                if (slot == chunk_state::current)
                {
                    slot = chunk_state::stale;
                }
            }
        }
    }

    void global_distance_field_plan::update(const core::math::vec3& camera,
                                            std::span<const distance_field_instance> instances,
                                            uint32_t budget)
    {
        m_updates.clear();
        m_instance_list.clear();

        // The windows follow the camera; what a moved window newly covers
        // takes slots that hold another chunk's distances.
        for (uint32_t level = 0; level < global_distance_field_levels; ++level)
        {
            level_state& state = m_levels[level];
            const distance_field_chunk window = level_window(camera, level);
            if (!state.placed)
            {
                state.placed = true;
                state.window = window;
                state.chunks.fill(chunk_state::missing);
                continue;
            }
            if (window == state.window)
            {
                continue;
            }
            for (const distance_field_chunk& chunk : exposed_chunks(state.window, window))
            {
                state.chunks[chunk_slot(chunk)] = chunk_state::missing;
            }
            state.window = window;
        }

        // A new, moved, changed or removed instance leaves the chunks its
        // bounds reach, before and after, to compose again.
        for (auto& [key, seen] : m_seen)
        {
            seen.present = false;
        }
        for (const distance_field_instance& instance : instances)
        {
            auto [found, inserted] = m_seen.try_emplace(instance.key);
            seen_instance& seen = found->second;
            if (inserted)
            {
                invalidate(instance.bounds);
            }
            else if (seen.revision != instance.revision || !(seen.bounds.min == instance.bounds.min) ||
                     !(seen.bounds.max == instance.bounds.max))
            {
                invalidate(seen.bounds);
                invalidate(instance.bounds);
            }
            seen.revision = instance.revision;
            seen.bounds = instance.bounds;
            seen.present = true;
        }
        for (auto it = m_seen.begin(); it != m_seen.end();)
        {
            if (!it->second.present)
            {
                invalidate(it->second.bounds);
                it = m_seen.erase(it);
            }
            else
            {
                ++it;
            }
        }

        // The chunks to compose: each level an equal share of the budget
        // first, so what changes near the camera cannot starve the coarser
        // levels, then what is left the finest level first; the nearest the
        // camera first within a level. The picked chunks are listed level by
        // level, each with the instances that reach it.
        struct candidate
        {
            bool stale{false};
            float distance{0.0f};
            distance_field_chunk chunk{};
        };
        std::array<std::vector<candidate>, global_distance_field_levels> pending;
        const auto count = static_cast<int32_t>(global_distance_field_chunks);
        for (uint32_t level = 0; level < global_distance_field_levels; ++level)
        {
            const level_state& state = m_levels[level];
            for (int32_t z = state.window.z; z < state.window.z + count; ++z)
            {
                for (int32_t y = state.window.y; y < state.window.y + count; ++y)
                {
                    for (int32_t x = state.window.x; x < state.window.x + count; ++x)
                    {
                        const distance_field_chunk chunk{x, y, z};
                        const chunk_state slot = state.chunks[chunk_slot(chunk)];
                        if (slot == chunk_state::current)
                        {
                            continue;
                        }
                        const math::vec3 offset = chunk_bounds(chunk, level).center() - camera;
                        pending[level].push_back({slot == chunk_state::stale, math::dot(offset, offset), chunk});
                    }
                }
            }
            // The missing chunks before the stale ones, the nearest first.
            std::stable_sort(pending[level].begin(),
                             pending[level].end(),
                             [](const candidate& a, const candidate& b)
                             { return a.stale != b.stale ? !a.stale : a.distance < b.distance; });
        }
        std::array<std::size_t, global_distance_field_levels> taken{};
        std::size_t left = budget;
        const std::size_t share = budget / global_distance_field_levels;
        for (uint32_t level = 0; level < global_distance_field_levels; ++level)
        {
            taken[level] = std::min(share, pending[level].size());
            left -= taken[level];
        }
        for (uint32_t level = 0; level < global_distance_field_levels && left != 0; ++level)
        {
            const std::size_t more = std::min(left, pending[level].size() - taken[level]);
            taken[level] += more;
            left -= more;
        }
        for (uint32_t level = 0; level < global_distance_field_levels; ++level)
        {
            level_state& state = m_levels[level];
            for (std::size_t i = 0; i < taken[level]; ++i)
            {
                const distance_field_chunk chunk = pending[level][i].chunk;
                distance_field_chunk_update update{};
                update.level = level;
                update.chunk = chunk;
                update.first_instance = static_cast<uint32_t>(m_instance_list.size());
                for (uint32_t index = 0; index < instances.size(); ++index)
                {
                    if (instance_reaches(instances[index].bounds, chunk, level))
                    {
                        m_instance_list.push_back(index);
                    }
                }
                update.instance_count = static_cast<uint32_t>(m_instance_list.size()) - update.first_instance;
                m_updates.push_back(update);
                state.chunks[chunk_slot(chunk)] = chunk_state::current;
            }
        }
    }
} // namespace rendering_engine
