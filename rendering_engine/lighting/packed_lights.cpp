// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/packed_lights.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/math.hpp>

namespace rendering_engine
{
    namespace
    {
        void write_vec3(float (&dst)[4], const core::math::vec3& v, float w)
        {
            dst[0] = v.x;
            dst[1] = v.y;
            dst[2] = v.z;
            dst[3] = w;
        }

        gpu_local_light pack_local(const light_proxy& l)
        {
            gpu_local_light slot{};
            write_vec3(slot.position, l.position, -1.0f);
            write_vec3(slot.color, l.color * l.intensity, 0.0f);
            slot.attenuation[0] = l.range;
            slot.attenuation[1] = l.constant_attenuation;
            slot.attenuation[2] = l.linear_attenuation;
            slot.attenuation[3] = l.quadratic_attenuation;
            if (l.type == light_type::spot)
            {
                write_vec3(slot.direction, core::math::normalize(l.direction), 0.0f);
                // The inner cone can never be wider than the outer one, so
                // the shader's smoothstep always runs in the right order.
                const float outer = l.outer_angle;
                const float inner = std::min(l.inner_angle, outer);
                slot.cone[0] = std::cos(outer);
                slot.cone[1] = std::cos(inner);
            }
            else if (is_area_light(l.type))
            {
                // An area light has no constant, linear or quadratic
                // falloff; y holds its shadow's penumbra size, given with
                // its shadow tiles.
                slot.attenuation[1] = 0.0f;
                slot.attenuation[2] = 0.0f;
                slot.attenuation[3] = 0.0f;
                // A rect's half-extent axes, so the shader has its corners,
                // or a disc's radius axes; either emits along cross(first
                // axis, second axis). A tube's half axis and its radius.
                const core::math::vec3 forward = core::math::normalize(l.direction);
                const core::math::vec3 across = core::math::normalize(l.tangent);
                const core::math::vec3 up = core::math::cross(forward, across);
                switch (l.type)
                {
                case light_type::disc:
                    write_vec3(slot.direction, across * l.radius, l.two_sided ? 1.0f : 0.0f);
                    write_vec3(slot.cone, up * l.radius, area_shape_disc);
                    break;
                case light_type::tube:
                    write_vec3(slot.direction, across * (0.5f * l.length), 0.0f);
                    write_vec3(slot.cone, core::math::vec3{l.radius, 0.0f, 0.0f}, area_shape_tube);
                    break;
                default:
                    write_vec3(slot.direction, across * (0.5f * l.width), l.two_sided ? 1.0f : 0.0f);
                    write_vec3(slot.cone, up * (0.5f * l.height), area_shape_rect);
                    break;
                }
            }
            return slot;
        }
    } // namespace

    void pack_lights(const view_lights& lights, gpu_lights& out, std::vector<gpu_local_light>& local)
    {
        out = gpu_lights{};
        write_vec3(out.ambient, lights.ambient, 0.0f);

        const size_t directional_count = std::min<size_t>(lights.directional.size(), max_directional_lights);
        for (size_t i = 0; i < directional_count; ++i)
        {
            const light_proxy& l = *lights.directional[i];
            write_vec3(out.directional[i].direction, core::math::normalize(l.direction), 0.0f);
            write_vec3(out.directional[i].color, l.color * l.intensity, 0.0f);
        }

        local.clear();
        local.reserve(lights.point.size() + lights.spot.size() + lights.area.size());
        for (const light_proxy* l : lights.point)
        {
            local.push_back(pack_local(*l));
        }
        for (const light_proxy* l : lights.spot)
        {
            local.push_back(pack_local(*l));
        }
        for (const light_proxy* l : lights.area)
        {
            local.push_back(pack_local(*l));
        }

        out.directional_count = static_cast<int32_t>(directional_count);
        out.point_count = static_cast<int32_t>(lights.point.size());
        out.spot_count = static_cast<int32_t>(lights.spot.size());
        out.area_count = static_cast<int32_t>(lights.area.size());
    }

    void set_shadow_tiles(std::span<const local_shadow_light> shadows, std::span<gpu_local_light> local) noexcept
    {
        for (const local_shadow_light& shadow : shadows)
        {
            if (shadow.local_index < local.size())
            {
                local[shadow.local_index].position[3] = static_cast<float>(shadow.first_tile);
                if (shadow.penumbra > 0.0f)
                {
                    local[shadow.local_index].attenuation[1] = shadow.penumbra;
                }
            }
        }
    }
} // namespace rendering_engine
