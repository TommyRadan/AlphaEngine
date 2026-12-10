// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/distance_field_lighting.hpp>

#include <algorithm>
#include <cstring>

#include <core/math/math.hpp>

namespace rendering_engine
{
    float distance_field_ao_step(uint32_t step) noexcept
    {
        return distance_field_ao_first_step * static_cast<float>(1u << step);
    }

    float distance_field_ao_falloff(uint32_t step) noexcept
    {
        return 1.0f - static_cast<float>(step) / static_cast<float>(distance_field_ao_steps);
    }

    core::math::vec3 distance_field_ao_cone(uint32_t cone) noexcept
    {
        if (cone == 0)
        {
            return core::math::vec3{0.0f, 0.0f, 1.0f};
        }
        const float around =
            2.0f * 3.14159265f * static_cast<float>(cone - 1) / static_cast<float>(distance_field_ao_cones - 1);
        const float sine = std::sin(distance_field_ao_cone_tilt);
        return core::math::vec3{
            sine * std::cos(around), sine * std::sin(around), std::cos(distance_field_ao_cone_tilt)};
    }

    float distance_field_cone_visibility(const std::array<float, distance_field_ao_steps>& distances) noexcept
    {
        float visibility = 1.0f;
        for (uint32_t step = 0; step < distance_field_ao_steps; ++step)
        {
            const float width = distance_field_ao_step(step) * distance_field_ao_aperture;
            const float open = std::clamp(distances[step] / width, 0.0f, 1.0f);
            visibility = std::min(visibility, 1.0f - (1.0f - open) * distance_field_ao_falloff(step));
        }
        return visibility;
    }

    std::array<float, distance_field_lighting_param_floats>
    pack_distance_field_lighting_params(const core::math::mat4& inverse_projection,
                                        const core::math::mat4& view_to_world,
                                        const core::math::vec3& light_direction,
                                        int light_index,
                                        float shadow_from,
                                        bool occlusion,
                                        bool shadow)
    {
        std::array<float, distance_field_lighting_param_floats> params{};
        std::memcpy(params.data(), inverse_projection.data(), sizeof(core::math::mat4));
        std::memcpy(params.data() + 16, view_to_world.data(), sizeof(core::math::mat4));
        const float length = core::math::length(light_direction);
        const core::math::vec3 toward =
            length > 0.0f ? light_direction * (-1.0f / length) : core::math::vec3{0.0f, 0.0f, 1.0f};
        params[32] = toward.x;
        params[33] = toward.y;
        params[34] = toward.z;
        params[35] = static_cast<float>(light_index);
        params[36] = shadow_from;
        params[37] = occlusion ? 1.0f : 0.0f;
        params[38] = shadow ? 1.0f : 0.0f;
        params[39] = 0.0f;
        return params;
    }
} // namespace rendering_engine
