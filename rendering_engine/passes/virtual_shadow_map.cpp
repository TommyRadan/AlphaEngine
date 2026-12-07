// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/virtual_shadow_map.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace
{
    namespace math = core::math;

    using rendering_engine::virtual_shadow_level_pages;
    using rendering_engine::virtual_shadow_max_levels;

    // The first page index along one axis at or below clipmap coordinate
    // @p c of pages @p size across.
    int32_t page_floor(float c, float size)
    {
        return static_cast<int32_t>(std::floor(c / size));
    }

    // The rectangle of clipmap coordinates the eight corners of @p box
    // cover: min in xy, max in zw.
    math::vec4 clipmap_rect(const rendering_engine::virtual_shadow_clipmap& clipmap, const math::aabb& box)
    {
        math::vec4 rect{INFINITY, INFINITY, -INFINITY, -INFINITY};
        for (int i = 0; i < 8; ++i)
        {
            const math::vec3 corner{(i & 1) != 0 ? box.max.x : box.min.x,
                                    (i & 2) != 0 ? box.max.y : box.min.y,
                                    (i & 4) != 0 ? box.max.z : box.min.z};
            const math::vec2 c = clipmap.clipmap_coordinates(corner);
            rect.x = std::min(rect.x, c.x);
            rect.y = std::min(rect.y, c.y);
            rect.z = std::max(rect.z, c.x);
            rect.w = std::max(rect.w, c.y);
        }
        return rect;
    }

    // The distance from @p point to the nearest point of @p box.
    float distance_to_box(const math::vec3& point, const math::aabb& box)
    {
        const math::vec3 nearest{std::clamp(point.x, box.min.x, box.max.x),
                                 std::clamp(point.y, box.min.y, box.max.y),
                                 std::clamp(point.z, box.min.z, box.max.z)};
        return math::length(point - nearest);
    }

    // The row @p row of @p m as four floats.
    std::array<float, 4> matrix_row(const math::mat4& m, int row)
    {
        return {m.m[row], m.m[4 + row], m.m[8 + row], m.m[12 + row]};
    }

    // Whether two clipmaps place every page where the other does with the
    // same depth: the same light rotation, depth box and level layout.
    bool same_pages(const rendering_engine::virtual_shadow_clipmap& a,
                    const rendering_engine::virtual_shadow_clipmap& b)
    {
        return a.level_count == b.level_count && a.first_extent == b.first_extent &&
               a.light_rotation == b.light_rotation && a.depth_center == b.depth_center &&
               a.depth_range == b.depth_range;
    }
} // namespace

namespace rendering_engine
{
    float virtual_shadow_clipmap::page_size(uint32_t level) const noexcept
    {
        return std::ldexp(first_extent, static_cast<int>(level)) / static_cast<float>(virtual_shadow_level_pages);
    }

    float virtual_shadow_clipmap::texel_size(uint32_t level) const noexcept
    {
        return page_size(level) / static_cast<float>(virtual_shadow_page_texels);
    }

    float virtual_shadow_clipmap::coverage_radius(uint32_t level) const noexcept
    {
        return virtual_shadow_coverage_pages * page_size(level);
    }

    int32_t virtual_shadow_clipmap::level_for_distance(float distance) const noexcept
    {
        const float first = coverage_radius(0);
        if (!(distance > first))
        {
            return level_count > 0 ? 0 : -1;
        }
        auto level = static_cast<int32_t>(std::ceil(std::log2(distance / first)));
        // log2 rounds near a power of two; settle on the first level that
        // reaches the distance.
        while (level > 0 && coverage_radius(static_cast<uint32_t>(level - 1)) >= distance)
        {
            --level;
        }
        while (static_cast<uint32_t>(level) < level_count && coverage_radius(static_cast<uint32_t>(level)) < distance)
        {
            ++level;
        }
        return static_cast<uint32_t>(level) < level_count ? level : -1;
    }

    math::vec2 virtual_shadow_clipmap::clipmap_coordinates(const math::vec3& world) const noexcept
    {
        const math::vec4 light = light_rotation * math::vec4{world, 1.0f};
        return {light.x, -light.y};
    }

    float virtual_shadow_clipmap::depth(const math::vec3& world) const noexcept
    {
        const math::vec4 light = light_rotation * math::vec4{world, 1.0f};
        return (depth_center + 0.5f * depth_range - light.z) / depth_range;
    }

    math::mat4 virtual_shadow_clipmap::page_view_projection(uint32_t level, int32_t x, int32_t y) const noexcept
    {
        // Clipmap y is light-space -y, so the page's top edge (texture row
        // 0) is its smallest clipmap y.
        const float size = page_size(level);
        const float left = static_cast<float>(x) * size;
        const float top = -static_cast<float>(y) * size;
        const math::mat4 projection = math::ortho(left,
                                                  left + size,
                                                  top - size,
                                                  top,
                                                  -(depth_center + 0.5f * depth_range),
                                                  -(depth_center - 0.5f * depth_range));
        return projection * light_rotation;
    }

    virtual_shadow_clipmap fit_virtual_shadow_clipmap(const math::vec3& light_direction,
                                                      const math::vec3& camera_world,
                                                      const math::mat4& view,
                                                      const math::mat4& projection,
                                                      uint32_t level_count,
                                                      float first_extent,
                                                      float depth_range)
    {
        virtual_shadow_clipmap clipmap{};
        clipmap.level_count = std::clamp(level_count, 1u, virtual_shadow_max_levels);
        clipmap.first_extent = std::max(first_extent, 1.0e-3f);
        clipmap.depth_range = std::max(depth_range, 1.0e-3f);
        clipmap.camera = camera_world;

        const math::vec3 dir = math::normalize(light_direction);
        clipmap.light_rotation = math::look_at(math::vec3{0.0f, 0.0f, 0.0f}, dir, math::reference_up(dir));

        // The depth box follows the camera in steps of a quarter of its
        // range, so the camera stays at least a quarter range from each end.
        const math::vec4 camera_light = clipmap.light_rotation * math::vec4{camera_world, 1.0f};
        const float step = 0.25f * clipmap.depth_range;
        clipmap.depth_center = std::round(camera_light.z / step) * step;

        // The frustum's side edges, from the near plane to the far plane,
        // and the view depth of each end.
        const math::mat4 inverse_view_proj = math::inverse(projection * view);
        std::array<math::vec3, 4> near_points{};
        std::array<math::vec3, 4> far_points{};
        float near_depth = INFINITY;
        float far_depth = 0.0f;
        for (int i = 0; i < 4; ++i)
        {
            const float x = (i & 1) != 0 ? 1.0f : -1.0f;
            const float y = (i & 2) != 0 ? 1.0f : -1.0f;
            const math::vec4 n = inverse_view_proj * math::vec4{x, y, 0.0f, 1.0f};
            const math::vec4 f = inverse_view_proj * math::vec4{x, y, 1.0f, 1.0f};
            near_points[i] = math::vec3{n.x, n.y, n.z} / n.w;
            far_points[i] = math::vec3{f.x, f.y, f.z} / f.w;
            near_depth = std::min(near_depth, -(view * math::vec4{near_points[i], 1.0f}).z);
            far_depth = std::max(far_depth, -(view * math::vec4{far_points[i], 1.0f}).z);
        }

        const math::vec2 camera_c = clipmap.clipmap_coordinates(camera_world);
        for (uint32_t level = 0; level < clipmap.level_count; ++level)
        {
            const float size = clipmap.page_size(level);
            const auto half = static_cast<int32_t>(virtual_shadow_level_pages / 2);
            clipmap.origin_x[level] = page_floor(camera_c.x, size) - half;
            clipmap.origin_y[level] = page_floor(camera_c.y, size) - half;

            // The frustum's points within the level's radius lie at view
            // depths up to the radius: the frustum cut there.
            const float radius = clipmap.coverage_radius(level);
            float t = 1.0f;
            if (far_depth > near_depth)
            {
                t = std::clamp((radius - near_depth) / (far_depth - near_depth), 0.0f, 1.0f);
            }
            math::vec4 rect{INFINITY, INFINITY, -INFINITY, -INFINITY};
            for (int i = 0; i < 4; ++i)
            {
                for (const math::vec3& p : {near_points[i], math::lerp(near_points[i], far_points[i], t)})
                {
                    const math::vec2 c = clipmap.clipmap_coordinates(p);
                    rect.x = std::min(rect.x, c.x);
                    rect.y = std::min(rect.y, c.y);
                    rect.z = std::max(rect.z, c.x);
                    rect.w = std::max(rect.w, c.y);
                }
            }
            clipmap.footprint[level] = rect;
        }
        return clipmap;
    }

    void virtual_shadow_requests::clear() noexcept
    {
        for (auto& level : pages)
        {
            level.reset();
        }
    }

    std::size_t virtual_shadow_requests::count() const noexcept
    {
        std::size_t total = 0;
        for (const auto& level : pages)
        {
            total += level.count();
        }
        return total;
    }

    void virtual_shadow_requests::request_rect(
        const virtual_shadow_clipmap& clipmap, uint32_t level, float min_x, float min_y, float max_x, float max_y)
    {
        // Cut to the level's frustum footprint and to the square the
        // level's radius spans around the camera.
        const math::vec4& footprint = clipmap.footprint[level];
        const math::vec2 camera = clipmap.clipmap_coordinates(clipmap.camera);
        const float radius = clipmap.coverage_radius(level);
        min_x = std::max({min_x, footprint.x, camera.x - radius});
        min_y = std::max({min_y, footprint.y, camera.y - radius});
        max_x = std::min({max_x, footprint.z, camera.x + radius});
        max_y = std::min({max_y, footprint.w, camera.y + radius});
        if (min_x > max_x || min_y > max_y)
        {
            return;
        }

        const float size = clipmap.page_size(level);
        const auto last = static_cast<int32_t>(virtual_shadow_level_pages) - 1;
        const int32_t x0 = std::clamp(page_floor(min_x, size) - clipmap.origin_x[level], 0, last);
        const int32_t x1 = std::clamp(page_floor(max_x, size) - clipmap.origin_x[level], 0, last);
        const int32_t y0 = std::clamp(page_floor(min_y, size) - clipmap.origin_y[level], 0, last);
        const int32_t y1 = std::clamp(page_floor(max_y, size) - clipmap.origin_y[level], 0, last);
        auto& bits = pages[level];
        for (int32_t y = y0; y <= y1; ++y)
        {
            for (int32_t x = x0; x <= x1; ++x)
            {
                bits.set(static_cast<std::size_t>(y) * virtual_shadow_level_pages + static_cast<std::size_t>(x));
            }
        }
    }

    void virtual_shadow_requests::request_receiver(const virtual_shadow_clipmap& clipmap, const math::aabb& receiver)
    {
        const float distance = distance_to_box(clipmap.camera, receiver);
        const math::vec4 rect = clipmap_rect(clipmap, receiver);
        for (uint32_t level = 0; level < clipmap.level_count; ++level)
        {
            if (distance > clipmap.coverage_radius(level))
            {
                continue;
            }
            request_rect(clipmap, level, rect.x, rect.y, rect.z, rect.w);
        }
    }

    void virtual_shadow_requests::request_footprint(const virtual_shadow_clipmap& clipmap)
    {
        for (uint32_t level = 0; level < clipmap.level_count; ++level)
        {
            request_rect(clipmap, level, -INFINITY, -INFINITY, INFINITY, INFINITY);
        }
    }

    virtual_shadow_page_cache::virtual_shadow_page_cache(uint32_t slot_count)
    {
        reset(slot_count);
    }

    void virtual_shadow_page_cache::reset(uint32_t slot_count)
    {
        m_slots.assign(slot_count, slot_state{});
        m_pages.clear();
        m_free.clear();
        // Taken from the back: slot 0 first.
        for (uint32_t slot = slot_count; slot > 0; --slot)
        {
            m_free.push_back(slot - 1);
        }
        m_has_clipmap = false;
    }

    uint32_t virtual_shadow_page_cache::slot_count() const noexcept
    {
        return static_cast<uint32_t>(m_slots.size());
    }

    void virtual_shadow_page_cache::begin_frame(const virtual_shadow_clipmap& clipmap)
    {
        ++m_frame;
        if (m_has_clipmap && !same_pages(m_clipmap, clipmap))
        {
            invalidate_all();
        }
        m_clipmap = clipmap;
        m_has_clipmap = true;
    }

    void virtual_shadow_page_cache::invalidate_all() noexcept
    {
        const bool had_clipmap = m_has_clipmap;
        reset(static_cast<uint32_t>(m_slots.size()));
        m_has_clipmap = had_clipmap;
    }

    void virtual_shadow_page_cache::invalidate(const math::aabb& bounds)
    {
        if (!m_has_clipmap)
        {
            return;
        }
        const math::vec4 rect = clipmap_rect(m_clipmap, bounds);
        for (slot_state& slot : m_slots)
        {
            if (!slot.used || !slot.current)
            {
                continue;
            }
            const float size = m_clipmap.page_size(slot.level);
            const float x0 = static_cast<float>(slot.x) * size;
            const float y0 = static_cast<float>(slot.y) * size;
            if (rect.z >= x0 && rect.x <= x0 + size && rect.w >= y0 && rect.y <= y0 + size)
            {
                slot.current = false;
            }
        }
    }

    uint64_t virtual_shadow_page_cache::page_key(uint32_t level, int32_t x, int32_t y) noexcept
    {
        constexpr uint64_t mask = (uint64_t{1} << 28) - 1;
        return (uint64_t{level} << 56) | ((static_cast<uint64_t>(static_cast<uint32_t>(x)) & mask) << 28) |
               (static_cast<uint64_t>(static_cast<uint32_t>(y)) & mask);
    }

    int32_t virtual_shadow_page_cache::take_slot()
    {
        if (!m_free.empty())
        {
            const uint32_t slot = m_free.back();
            m_free.pop_back();
            return static_cast<int32_t>(slot);
        }
        // The slot asked for least recently, if this frame does not ask for it.
        int32_t oldest = -1;
        uint64_t oldest_frame = m_frame;
        for (std::size_t i = 0; i < m_slots.size(); ++i)
        {
            if (m_slots[i].last_requested < oldest_frame)
            {
                oldest_frame = m_slots[i].last_requested;
                oldest = static_cast<int32_t>(i);
            }
        }
        if (oldest >= 0)
        {
            m_pages.erase(m_slots[static_cast<std::size_t>(oldest)].key);
            m_slots[static_cast<std::size_t>(oldest)] = slot_state{};
        }
        return oldest;
    }

    void virtual_shadow_page_cache::allocate(const virtual_shadow_requests& requests,
                                             uint32_t render_budget,
                                             std::vector<virtual_shadow_page>& to_render)
    {
        to_render.clear();
        if (!m_has_clipmap)
        {
            return;
        }

        // Every asked-for page that holds a slot is kept from eviction
        // first, so placing a new page never takes the slot of one asked for
        // this frame.
        for (uint32_t level = 0; level < m_clipmap.level_count; ++level)
        {
            const auto& bits = requests.pages[level];
            for (std::size_t i = 0; i < virtual_shadow_window_pages; ++i)
            {
                if (!bits.test(i))
                {
                    continue;
                }
                const int32_t x = m_clipmap.origin_x[level] + static_cast<int32_t>(i % virtual_shadow_level_pages);
                const int32_t y = m_clipmap.origin_y[level] + static_cast<int32_t>(i / virtual_shadow_level_pages);
                if (const auto found = m_pages.find(page_key(level, x, y)); found != m_pages.end())
                {
                    m_slots[found->second].last_requested = m_frame;
                }
            }
        }

        // The coarsest level first: a finer page left without depth falls
        // back to it.
        for (uint32_t level = m_clipmap.level_count; level > 0; --level)
        {
            const uint32_t l = level - 1;
            const auto& bits = requests.pages[l];
            for (std::size_t i = 0; i < virtual_shadow_window_pages; ++i)
            {
                if (!bits.test(i))
                {
                    continue;
                }
                const int32_t x = m_clipmap.origin_x[l] + static_cast<int32_t>(i % virtual_shadow_level_pages);
                const int32_t y = m_clipmap.origin_y[l] + static_cast<int32_t>(i / virtual_shadow_level_pages);
                const uint64_t key = page_key(l, x, y);
                const auto found = m_pages.find(key);
                if (found != m_pages.end() && m_slots[found->second].current)
                {
                    continue;
                }
                if (to_render.size() >= render_budget)
                {
                    // Out of budget: a stale page is dropped rather than read.
                    if (found != m_pages.end())
                    {
                        m_slots[found->second] = slot_state{};
                        m_free.push_back(found->second);
                        m_pages.erase(found);
                    }
                    continue;
                }
                int32_t slot = found != m_pages.end() ? static_cast<int32_t>(found->second) : take_slot();
                if (slot < 0)
                {
                    continue;
                }
                slot_state& state = m_slots[static_cast<std::size_t>(slot)];
                state.key = key;
                state.used = true;
                state.current = true;
                state.level = l;
                state.x = x;
                state.y = y;
                state.last_requested = m_frame;
                m_pages[key] = static_cast<uint32_t>(slot);
                to_render.push_back({static_cast<uint32_t>(slot), l, x, y});
            }
        }
    }

    int32_t virtual_shadow_page_cache::resident_slot(uint32_t level, int32_t x, int32_t y) const noexcept
    {
        const auto found = m_pages.find(page_key(level, x, y));
        if (found == m_pages.end() || !m_slots[found->second].current)
        {
            return -1;
        }
        return static_cast<int32_t>(found->second);
    }

    uint32_t virtual_shadow_page_cache::resident_count() const noexcept
    {
        return static_cast<uint32_t>(
            std::count_if(m_slots.begin(), m_slots.end(), [](const slot_state& s) { return s.used && s.current; }));
    }

    void pack_virtual_shadow_buffer(const virtual_shadow_clipmap* clipmap,
                                    const virtual_shadow_page_cache& cache,
                                    const virtual_shadow_shading& shading,
                                    std::span<uint32_t> out)
    {
        std::fill(out.begin(), out.end(), 0u);
        if (clipmap == nullptr || out.size() < std::size_t{virtual_shadow_buffer_rows} * 4)
        {
            return;
        }
        const auto word = [&out](uint32_t row, uint32_t column) -> uint32_t& { return out[row * 4 + column]; };
        const auto bits = [](float value) { return std::bit_cast<uint32_t>(value); };

        const uint32_t slots_a_side = shading.pool_size / virtual_shadow_page_texels;
        word(0, 0) = 1;
        word(0, 1) = clipmap->level_count;
        word(0, 2) = static_cast<uint32_t>(shading.light_index);
        word(0, 3) = shading.pcf_kernel;
        word(1, 0) = bits(clipmap->page_size(0));
        word(1, 1) = bits(clipmap->depth_range);
        word(1, 2) = bits(shading.bias_texels);
        word(1, 3) = bits(static_cast<float>(shading.pool_size));
        word(2, 0) = bits(clipmap->camera.x);
        word(2, 1) = bits(clipmap->camera.y);
        word(2, 2) = bits(clipmap->camera.z);
        word(2, 3) = slots_a_side;

        // World to (clipmap x, clipmap y, depth): light x, -light y, and the
        // depth the page boxes give.
        const std::array<float, 4> row_x = matrix_row(clipmap->light_rotation, 0);
        const std::array<float, 4> row_y = matrix_row(clipmap->light_rotation, 1);
        const std::array<float, 4> row_z = matrix_row(clipmap->light_rotation, 2);
        const float inverse_range = 1.0f / clipmap->depth_range;
        for (uint32_t c = 0; c < 4; ++c)
        {
            word(3, c) = bits(row_x[c]);
            word(4, c) = bits(-row_y[c]);
            const float offset = c == 3 ? clipmap->depth_center + 0.5f * clipmap->depth_range : 0.0f;
            word(5, c) = bits((offset - row_z[c]) * inverse_range);
        }

        for (uint32_t level = 0; level < clipmap->level_count; ++level)
        {
            word(6 + level, 0) = static_cast<uint32_t>(clipmap->origin_x[level]);
            word(6 + level, 1) = static_cast<uint32_t>(clipmap->origin_y[level]);
            for (uint32_t i = 0; i < virtual_shadow_window_pages; ++i)
            {
                const int32_t x = clipmap->origin_x[level] + static_cast<int32_t>(i % virtual_shadow_level_pages);
                const int32_t y = clipmap->origin_y[level] + static_cast<int32_t>(i / virtual_shadow_level_pages);
                const int32_t slot = cache.resident_slot(level, x, y);
                out[std::size_t{virtual_shadow_header_rows} * 4 + level * virtual_shadow_window_pages + i] =
                    slot < 0 ? 0u : static_cast<uint32_t>(slot) + 1u;
            }
        }
    }
} // namespace rendering_engine
