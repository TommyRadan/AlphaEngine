// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/light_selection.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/constants.hpp>

namespace rendering_engine
{
    namespace
    {
        // The widest outer cone a spot light is bounded as a cone; at or
        // past a right angle it lights a hemisphere or more and is
        // bounded by its whole range sphere.
        constexpr float max_bounded_cone = core::math::half_pi * 0.999f;

        // A cone wider than this is bounded by the sphere on its rim
        // rather than the one through its apex.
        constexpr float wide_cone = core::math::half_pi * 0.5f;
    } // namespace

    void view_lights::clear() noexcept
    {
        ambient = core::math::vec3{0.0f, 0.0f, 0.0f};
        directional.clear();
        point.clear();
        spot.clear();
        area.clear();
        directional_shadow_caster = -1;
        shadow_casters.clear();
        attenuated.clear();
        local_enabled = 0;
        local_culled = 0;
        local_dropped = 0;
        candidates.clear();
    }

    const local_shadow_caster* view_lights::first_shadow_caster(light_type type) const noexcept
    {
        for (const local_shadow_caster& caster : shadow_casters)
        {
            if (caster.light->type == type)
            {
                return &caster;
            }
        }
        return nullptr;
    }

    bool local_light_bounds(const light_proxy& light, core::math::sphere& out) noexcept
    {
        const float range = light.range;
        if (range <= 0.0f)
        {
            return false;
        }
        if (light.type != light_type::spot || light.outer_angle >= max_bounded_cone)
        {
            out = core::math::sphere{light.position, range};
            return true;
        }

        // The reach of a spot light is the sector of its range sphere
        // inside the outer cone. For a narrow cone the smallest sphere
        // holding it passes through the apex and the rim circle, with its
        // centre on the axis at r / (2 cos a); for a cone wider than 45
        // degrees the rim circle's own sphere (centre r cos a along the
        // axis, radius r sin a) holds the apex and the cap as well and is
        // smaller.
        const float angle = std::max(light.outer_angle, 0.0f);
        const float length = core::math::length(light.direction);
        const core::math::vec3 axis = length > 0.0f ? light.direction / length : core::math::vec3{0.0f, 0.0f, -1.0f};
        const float cos_angle = std::cos(angle);
        if (angle > wide_cone)
        {
            out = core::math::sphere{light.position + axis * (range * cos_angle), range * std::sin(angle)};
        }
        else
        {
            const float radius = range / (2.0f * cos_angle);
            out = core::math::sphere{light.position + axis * radius, radius};
        }
        return true;
    }

    bool local_light_in_view(const light_proxy& light, const core::math::frustum& view) noexcept
    {
        core::math::sphere bounds{};
        if (!local_light_bounds(light, bounds))
        {
            return true;
        }
        return view.intersects(bounds);
    }

    float light_relevance(const light_proxy& light, const core::math::vec3& eye) noexcept
    {
        const float luminance = 0.2126f * light.color.x + 0.7152f * light.color.y + 0.0722f * light.color.z;
        float power = std::max(luminance, 0.0f) * std::max(light.intensity, 0.0f);
        if (is_area_light(light.type))
        {
            power *= area_light_shown_area(light);
        }
        if (light.range <= 0.0f)
        {
            return power;
        }
        const core::math::vec3 offset = light.position - eye;
        const float distance_squared = core::math::dot(offset, offset);
        const float range_squared = light.range * light.range;
        return power * range_squared / (range_squared + distance_squared);
    }

    float area_light_shown_area(const light_proxy& light) noexcept
    {
        const float radius = std::max(light.radius, 0.0f);
        switch (light.type)
        {
        case light_type::rect:
            return std::max(light.width, 0.0f) * std::max(light.height, 0.0f);
        case light_type::disc:
            return core::math::pi * radius * radius;
        case light_type::tube:
            return 2.0f * radius * std::max(light.length, 0.0f) + core::math::pi * radius * radius;
        default:
            return 0.0f;
        }
    }

    float area_light_size(const light_proxy& light) noexcept
    {
        return std::sqrt(area_light_shown_area(light));
    }

    uint32_t area_shadow_face_count(const light_proxy& light) noexcept
    {
        const bool one_sided = (light.type == light_type::rect || light.type == light_type::disc) && !light.two_sided;
        return one_sided ? 5u : 6u;
    }

    void select_view_lights(std::span<const light_proxy* const> lights,
                            const core::math::frustum* frustum,
                            const core::math::vec3& eye,
                            uint32_t local_light_budget,
                            view_lights& out,
                            std::span<const uint64_t> keys)
    {
        out.clear();

        // Gather the ambient sum, the directional lights and the local
        // lights in view, each local one with its place in enable order
        // and its relevance.
        uint32_t order = 0;
        for (std::size_t position = 0; position < lights.size(); ++position)
        {
            const light_proxy* light = lights[position];
            const uint64_t key = position < keys.size() ? keys[position] : static_cast<uint64_t>(position) + 1;
            switch (light->type)
            {
            case light_type::ambient:
                out.ambient += light->color * light->intensity;
                break;
            case light_type::directional:
                if (out.directional.size() < max_directional_lights)
                {
                    if (light->cast_shadow && out.directional_shadow_caster < 0)
                    {
                        out.directional_shadow_caster = static_cast<int32_t>(out.directional.size());
                    }
                    out.directional.push_back(light);
                }
                break;
            case light_type::point:
            case light_type::spot:
            case light_type::rect:
            case light_type::disc:
            case light_type::tube:
                ++out.local_enabled;
                if (frustum != nullptr && !local_light_in_view(*light, *frustum))
                {
                    ++out.local_culled;
                    break;
                }
                out.candidates.push_back({light, order++, light_relevance(*light, eye), key});
                break;
            }
        }

        // Over budget, keep the most relevant (the earlier enabled between
        // equals), then put the survivors back in enable order, so the
        // lights a frame packs keep their order whatever the ranking did.
        std::vector<view_lights::candidate>& candidates = out.candidates;
        if (candidates.size() > local_light_budget)
        {
            const auto by_relevance = [](const view_lights::candidate& a, const view_lights::candidate& b)
            { return a.relevance != b.relevance ? a.relevance > b.relevance : a.order < b.order; };
            std::sort(candidates.begin(), candidates.end(), by_relevance);
            out.local_dropped = static_cast<uint32_t>(candidates.size()) - local_light_budget;
            candidates.resize(local_light_budget);
            std::sort(candidates.begin(),
                      candidates.end(),
                      [](const view_lights::candidate& a, const view_lights::candidate& b)
                      { return a.order < b.order; });
        }

        for (const view_lights::candidate& kept : candidates)
        {
            std::vector<const light_proxy*>& list = kept.light->type == light_type::point  ? out.point
                                                    : kept.light->type == light_type::spot ? out.spot
                                                                                           : out.area;
            if (kept.light->cast_shadow)
            {
                out.shadow_casters.push_back(
                    {kept.light, static_cast<uint32_t>(list.size()), kept.relevance, kept.key});
            }
            list.push_back(kept.light);
        }

        // The casters are gathered in enable order; a stable sort keeps
        // that order between equally relevant ones.
        std::stable_sort(out.shadow_casters.begin(),
                         out.shadow_casters.end(),
                         [](const local_shadow_caster& a, const local_shadow_caster& b)
                         { return a.relevance > b.relevance; });
    }
} // namespace rendering_engine
