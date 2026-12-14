// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/hair/hair_lod.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <vector>

#include <rendering_engine/hair/hair.hpp>
#include <rendering_engine/hair/hair_simulation.hpp>

namespace rendering_engine
{
    namespace math = core::math;

    float hair_guide_spacing(const assets::strand_asset& strands)
    {
        const std::size_t count = strands.guides.count();
        if (count < 2)
        {
            return 0.0f;
        }
        std::vector<math::vec3> roots;
        roots.reserve(count);
        for (std::size_t g = 0; g < count; ++g)
        {
            const std::span<const math::vec3> points = strands.guides.strand(g);
            if (!points.empty())
            {
                roots.push_back(points[0]);
            }
        }
        if (roots.size() < 2)
        {
            return 0.0f;
        }
        double sum = 0.0;
        for (std::size_t a = 0; a < roots.size(); ++a)
        {
            float nearest = std::numeric_limits<float>::max();
            for (std::size_t b = 0; b < roots.size(); ++b)
            {
                if (a != b)
                {
                    nearest = std::min(nearest, math::length(roots[a] - roots[b]));
                }
            }
            sum += nearest;
        }
        return static_cast<float>(sum / static_cast<double>(roots.size()));
    }

    math::aabb hair_bounds(const hair_proxy& proxy)
    {
        const float big = std::numeric_limits<float>::max();
        math::aabb box{math::vec3{big, big, big}, math::vec3{-big, -big, -big}};
        if (proxy.strands == nullptr)
        {
            return box;
        }
        const assets::strand_set& guides = proxy.strands->guides;
        float longest = 0.0f;
        bool any = false;
        for (std::size_t g = 0; g < guides.count() && g < proxy.frames.size(); ++g)
        {
            const std::span<const math::vec3> points = guides.strand(g);
            if (points.empty())
            {
                continue;
            }
            const math::vec3 root = hair_frame_point(proxy.frames[g], points[0]);
            float length = 0.0f;
            for (std::size_t k = 1; k < points.size(); ++k)
            {
                length += math::length(hair_frame_point(proxy.frames[g], points[k]) -
                                       hair_frame_point(proxy.frames[g], points[k - 1]));
            }
            longest = std::max(longest, length);
            box = any ? math::merge(box, root) : math::aabb{root, root};
            any = true;
        }
        if (!any)
        {
            return box;
        }
        const math::vec3 grow{longest, longest, longest};
        return math::aabb{box.min - grow, box.max + grow};
    }

    hair_level select_hair_level(const math::aabb& bounds, float card_error, const lod_view& view, hair_level current)
    {
        if (!(card_error > 0.0f) || bounds.min.x > bounds.max.x)
        {
            return hair_level::strands;
        }
        // The levels' ranges are never drawn from: only their errors choose.
        const std::array<assets::mesh_lod, 2> levels{assets::mesh_lod{0, 0, 0.0f}, assets::mesh_lod{0, 0, card_error}};
        const std::uint32_t level = select_lod(levels, bounds, math::mat4{}, view, static_cast<std::uint32_t>(current));
        return level == 0 ? hair_level::strands : hair_level::cards;
    }
} // namespace rendering_engine
