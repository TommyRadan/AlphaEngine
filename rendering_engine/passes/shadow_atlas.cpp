// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/shadow_atlas.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace rendering_engine
{
    namespace
    {
        uint64_t pack(uint32_t x, uint32_t y) noexcept
        {
            return (static_cast<uint64_t>(y) << 32) | x;
        }

        uint32_t round_down_pow2(uint32_t value) noexcept
        {
            return value == 0 ? 0 : std::bit_floor(value);
        }
    } // namespace

    void shadow_atlas_allocator::reset(uint32_t atlas_size, uint32_t min_tile_size)
    {
        m_atlas_size = round_down_pow2(atlas_size);
        m_min_tile_size = std::min(std::max(round_down_pow2(min_tile_size), 1u), std::max(m_atlas_size, 1u));
        m_free.clear();
        if (m_atlas_size == 0)
        {
            return;
        }
        const uint32_t levels = static_cast<uint32_t>(std::countr_zero(m_atlas_size)) -
                                static_cast<uint32_t>(std::countr_zero(m_min_tile_size)) + 1;
        m_free.resize(levels);
        m_free[0].push_back(pack(0, 0));
    }

    uint32_t shadow_atlas_allocator::level_of(uint32_t size) const noexcept
    {
        return static_cast<uint32_t>(std::countr_zero(m_atlas_size)) - static_cast<uint32_t>(std::countr_zero(size));
    }

    void shadow_atlas_allocator::insert_free(uint32_t level, uint32_t x, uint32_t y)
    {
        std::vector<uint64_t>& list = m_free[level];
        const uint64_t value = pack(x, y);
        list.insert(std::lower_bound(list.begin(), list.end(), value), value);
    }

    bool shadow_atlas_allocator::remove_free(uint32_t level, uint32_t x, uint32_t y)
    {
        std::vector<uint64_t>& list = m_free[level];
        const uint64_t value = pack(x, y);
        const auto found = std::lower_bound(list.begin(), list.end(), value);
        if (found == list.end() || *found != value)
        {
            return false;
        }
        list.erase(found);
        return true;
    }

    bool shadow_atlas_allocator::allocate(uint32_t size, shadow_atlas_tile& out)
    {
        if (m_atlas_size == 0 || size > m_atlas_size)
        {
            return false;
        }
        const uint32_t edge = std::max(std::bit_ceil(std::max(size, 1u)), m_min_tile_size);
        const uint32_t level = level_of(edge);

        // The deepest level at or above the wanted one with a free tile.
        uint32_t source = level + 1;
        for (uint32_t l = level + 1; l-- > 0;)
        {
            if (!m_free[l].empty())
            {
                source = l;
                break;
            }
        }
        if (source > level)
        {
            return false;
        }

        // Split the first free tile of that level down to the wanted edge,
        // keeping the top-left quadrant each time and freeing the other three.
        const uint64_t first = m_free[source].front();
        m_free[source].erase(m_free[source].begin());
        auto x = static_cast<uint32_t>(first & 0xffffffffu);
        auto y = static_cast<uint32_t>(first >> 32);
        for (uint32_t l = source; l < level; ++l)
        {
            const uint32_t half = m_atlas_size >> (l + 1);
            insert_free(l + 1, x + half, y);
            insert_free(l + 1, x, y + half);
            insert_free(l + 1, x + half, y + half);
        }
        out = shadow_atlas_tile{x, y, edge};
        return true;
    }

    void shadow_atlas_allocator::release(const shadow_atlas_tile& tile)
    {
        if (tile.size == 0 || m_atlas_size == 0)
        {
            return;
        }
        uint32_t level = level_of(tile.size);
        uint32_t x = tile.x;
        uint32_t y = tile.y;

        // Merge with the three siblings while they are all free.
        while (level > 0)
        {
            const uint32_t size = m_atlas_size >> level;
            const uint32_t parent_x = x & ~(2 * size - 1);
            const uint32_t parent_y = y & ~(2 * size - 1);
            bool siblings_free = true;
            for (uint32_t corner = 0; corner < 4 && siblings_free; ++corner)
            {
                const uint32_t sx = parent_x + (corner & 1u) * size;
                const uint32_t sy = parent_y + (corner >> 1) * size;
                if (sx == x && sy == y)
                {
                    continue;
                }
                const std::vector<uint64_t>& list = m_free[level];
                siblings_free = std::binary_search(list.begin(), list.end(), pack(sx, sy));
            }
            if (!siblings_free)
            {
                break;
            }
            for (uint32_t corner = 0; corner < 4; ++corner)
            {
                const uint32_t sx = parent_x + (corner & 1u) * size;
                const uint32_t sy = parent_y + (corner >> 1) * size;
                if (sx != x || sy != y)
                {
                    remove_free(level, sx, sy);
                }
            }
            x = parent_x;
            y = parent_y;
            --level;
        }
        insert_free(level, x, y);
    }

    uint64_t shadow_atlas_allocator::free_area() const noexcept
    {
        uint64_t area = 0;
        for (std::size_t level = 0; level < m_free.size(); ++level)
        {
            const uint64_t size = m_atlas_size >> level;
            area += size * size * m_free[level].size();
        }
        return area;
    }

    void shadow_atlas_assignment::configure(uint32_t atlas_size, uint32_t min_tile_size)
    {
        const uint32_t atlas = round_down_pow2(atlas_size);
        const uint32_t minimum = std::min(std::max(round_down_pow2(min_tile_size), 1u), std::max(atlas, 1u));
        if (atlas == m_allocator.atlas_size() && minimum == m_allocator.min_tile_size())
        {
            return;
        }
        m_allocator.reset(atlas_size, min_tile_size);
        m_held.clear();
    }

    void shadow_atlas_assignment::release(const shadow_atlas_grant& grant)
    {
        for (uint32_t i = 0; i < grant.tile_count; ++i)
        {
            m_allocator.release(grant.tiles[i]);
        }
    }

    bool shadow_atlas_assignment::allocate(uint32_t count, uint32_t size, shadow_atlas_grant& out)
    {
        shadow_atlas_grant grant{};
        grant.tile_count = std::min(count, max_shadow_atlas_tiles_per_light);
        for (uint32_t i = 0; i < grant.tile_count; ++i)
        {
            if (!m_allocator.allocate(size, grant.tiles[i]))
            {
                for (uint32_t j = 0; j < i; ++j)
                {
                    m_allocator.release(grant.tiles[j]);
                }
                return false;
            }
        }
        grant.tile_size = grant.tiles[0].size;
        out = grant;
        return true;
    }

    void shadow_atlas_assignment::assign(std::span<const shadow_atlas_request> requests,
                                         std::vector<shadow_atlas_grant>& out)
    {
        out.assign(requests.size(), shadow_atlas_grant{});
        const uint32_t atlas = m_allocator.atlas_size();
        const uint32_t minimum = m_allocator.min_tile_size();

        // The edge each request asks for, as the allocator would round it.
        const auto wanted = [atlas, minimum](const shadow_atlas_request& request)
        { return std::min(std::max(std::bit_ceil(std::max(request.tile_size, 1u)), minimum), atlas); };

        // Keep the tiles of every light that asks again for as many tiles,
        // no larger than it holds; a light that asks for smaller tiles than
        // it holds, a different count or nothing gives its tiles back.
        std::vector<uint8_t> upgrade(requests.size(), 0);
        for (held& previous : m_held)
        {
            bool kept = false;
            for (std::size_t i = 0; i < requests.size(); ++i)
            {
                const shadow_atlas_request& request = requests[i];
                if (request.key != previous.key || out[i].valid())
                {
                    continue;
                }
                const uint32_t count = std::min(request.tile_count, max_shadow_atlas_tiles_per_light);
                if (count == previous.grant.tile_count && previous.grant.tile_size <= wanted(request))
                {
                    out[i] = previous.grant;
                    upgrade[i] = previous.grant.tile_size < wanted(request) ? 1 : 0;
                    kept = true;
                }
                break;
            }
            if (!kept)
            {
                release(previous.grant);
            }
        }

        // Grant the rest in order. A request that does not fit evicts the
        // least important light after it that kept its tiles, then halves
        // its edge, down to the minimum.
        if (atlas != 0)
        {
            for (std::size_t i = 0; i < requests.size(); ++i)
            {
                if (out[i].valid())
                {
                    continue;
                }
                const uint32_t count = std::min(std::max(requests[i].tile_count, 1u), max_shadow_atlas_tiles_per_light);
                uint32_t size = wanted(requests[i]);
                while (!allocate(count, size, out[i]))
                {
                    std::size_t evict = requests.size();
                    for (std::size_t j = requests.size(); j-- > i + 1;)
                    {
                        if (out[j].valid())
                        {
                            evict = j;
                            break;
                        }
                    }
                    if (evict != requests.size())
                    {
                        release(out[evict]);
                        out[evict] = shadow_atlas_grant{};
                        upgrade[evict] = 0;
                        continue;
                    }
                    if (size <= minimum)
                    {
                        break;
                    }
                    size /= 2;
                }
            }

            // A light holding smaller tiles than it asks for moves up to the
            // edge it asks for when that fits now, without evicting anyone.
            for (std::size_t i = 0; i < requests.size(); ++i)
            {
                if (upgrade[i] == 0)
                {
                    continue;
                }
                shadow_atlas_grant larger{};
                if (allocate(out[i].tile_count, wanted(requests[i]), larger))
                {
                    release(out[i]);
                    out[i] = larger;
                }
            }
        }

        m_held.clear();
        for (std::size_t i = 0; i < requests.size(); ++i)
        {
            if (out[i].valid())
            {
                m_held.push_back({requests[i].key, out[i]});
            }
        }
    }

    bool shadow_tile_cache::keep(const shadow_atlas_tile& tile,
                                 const core::math::mat4& view_projection,
                                 uint64_t casters,
                                 bool casters_changed)
    {
        for (entry& known : m_entries)
        {
            if (!(known.tile == tile))
            {
                continue;
            }
            const bool same =
                !known.seen && known.view_projection == view_projection && known.casters == casters && !casters_changed;
            known.view_projection = view_projection;
            known.casters = casters;
            known.seen = true;
            return same;
        }
        m_entries.push_back({tile, view_projection, casters, true});
        return false;
    }

    void shadow_tile_cache::end_frame()
    {
        std::erase_if(m_entries, [](const entry& known) { return !known.seen; });
        for (entry& known : m_entries)
        {
            known.seen = false;
        }
    }

    void shadow_tile_cache::invalidate() noexcept
    {
        m_entries.clear();
    }

    uint64_t shadow_caster_signature(uint64_t signature, std::span<const uint64_t> caster) noexcept
    {
        // FNV-1a over the words' bytes: order-dependent, so the same casters
        // in another order, which draw the same depth, sign differently and
        // only cost a redraw.
        constexpr uint64_t prime = 0x100000001b3ull;
        for (const uint64_t word : caster)
        {
            for (int byte = 0; byte < 8; ++byte)
            {
                signature ^= (word >> (byte * 8)) & 0xffu;
                signature *= prime;
            }
        }
        return signature;
    }

    uint32_t shadow_atlas_tile_size(uint32_t base_size, uint32_t rank, uint32_t min_size) noexcept
    {
        const auto level = static_cast<uint32_t>(std::bit_width(rank + 1u) - 1u);
        const uint32_t size = level >= 32 ? 0 : base_size >> level;
        return std::max(size, min_size);
    }

    std::array<shadow_cube_face, 6> point_shadow_faces() noexcept
    {
        return {{
            {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
            {{-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
            {{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
            {{0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
            {{0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
            {{0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f}},
        }};
    }

    std::array<shadow_cube_face, 6> area_shadow_faces(const light_proxy& light) noexcept
    {
        if (light.type == light_type::tube)
        {
            return point_shadow_faces();
        }
        const core::math::vec3 forward = core::math::normalize(light.direction);
        const core::math::vec3 tangent = core::math::normalize(light.tangent);
        const core::math::vec3 up = core::math::cross(forward, tangent);
        return {{
            {forward, up},
            {-forward, up},
            {tangent, up},
            {-tangent, up},
            {up, forward},
            {-up, forward},
        }};
    }

    int area_shadow_tile(const light_proxy& light, const core::math::vec3& to_receiver) noexcept
    {
        core::math::vec3 local = to_receiver;
        const bool tube = light.type == light_type::tube;
        if (!tube)
        {
            const core::math::vec3 forward = core::math::normalize(light.direction);
            const core::math::vec3 tangent = core::math::normalize(light.tangent);
            const core::math::vec3 up = core::math::cross(forward, tangent);
            local = core::math::vec3{core::math::dot(to_receiver, forward),
                                     core::math::dot(to_receiver, tangent),
                                     core::math::dot(to_receiver, up)};
        }
        const core::math::vec3 a{std::abs(local.x), std::abs(local.y), std::abs(local.z)};
        int face = 0;
        if (a.x >= a.y && a.x >= a.z)
        {
            face = local.x >= 0.0f ? 0 : 1;
        }
        else if (a.y >= a.z)
        {
            face = local.y >= 0.0f ? 2 : 3;
        }
        else
        {
            face = local.z >= 0.0f ? 4 : 5;
        }
        if (!tube && !light.two_sided)
        {
            if (face == 1)
            {
                return -1;
            }
            return face == 0 ? 0 : face - 1;
        }
        return face;
    }
} // namespace rendering_engine
