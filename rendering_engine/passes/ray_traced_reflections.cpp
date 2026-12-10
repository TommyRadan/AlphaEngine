// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/ray_traced_reflections.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

#include <core/math/math.hpp>

namespace rendering_engine
{
    float ray_traced_reflection_weight(float roughness, float cutoff)
    {
        const float start = cutoff - ray_traced_reflection_fade;
        if (roughness >= cutoff)
        {
            return 0.0f;
        }
        if (roughness <= start)
        {
            return 1.0f;
        }
        return (cutoff - roughness) / ray_traced_reflection_fade;
    }

    core::math::vec3 sample_ggx_visible_normal(const core::math::vec3& view, float alpha, const core::math::vec2& u)
    {
        // The view stretched to the hemisphere configuration.
        const core::math::vec3 vh = core::math::normalize(core::math::vec3{alpha * view.x, alpha * view.y, view.z});
        // An orthonormal basis about it.
        const float length_squared = vh.x * vh.x + vh.y * vh.y;
        const core::math::vec3 t1 = length_squared > 0.0f
                                        ? core::math::vec3{-vh.y, vh.x, 0.0f} / std::sqrt(length_squared)
                                        : core::math::vec3{1.0f, 0.0f, 0.0f};
        const core::math::vec3 t2 = core::math::cross(vh, t1);
        // A point on the disc, its half shifted toward the view.
        const float r = std::sqrt(u.x);
        const float phi = 2.0f * std::numbers::pi_v<float> * u.y;
        const float p1 = r * std::cos(phi);
        float p2 = r * std::sin(phi);
        const float s = 0.5f * (1.0f + vh.z);
        p2 = (1.0f - s) * std::sqrt(std::max(1.0f - p1 * p1, 0.0f)) + s * p2;
        const float p3 = std::sqrt(std::max(1.0f - p1 * p1 - p2 * p2, 0.0f));
        const core::math::vec3 nh = t1 * p1 + t2 * p2 + vh * p3;
        // Back to the ellipsoid configuration.
        return core::math::normalize(core::math::vec3{alpha * nh.x, alpha * nh.y, std::max(nh.z, 0.0f)});
    }

    core::math::vec3 reflect_about(const core::math::vec3& view, const core::math::vec3& half)
    {
        return half * (2.0f * core::math::dot(view, half)) - view;
    }

    float ray_traced_reflection_temporal_weight(uint32_t history_frames)
    {
        const float frames = static_cast<float>(std::min(history_frames, ray_traced_reflection_max_history - 1));
        return 1.0f / (frames + 1.0f);
    }

    bool ray_traced_reflection_history_kept(float view_depth, float previous_depth)
    {
        if (!(view_depth > 0.0f) || !(previous_depth > 0.0f))
        {
            return false;
        }
        return std::abs(view_depth - previous_depth) <= ray_traced_reflection_depth_tolerance * view_depth;
    }

    float ray_traced_reflection_spatial_weight(const reflection_sample& centre,
                                               const reflection_sample& neighbour,
                                               float distance)
    {
        if (!(neighbour.view_depth > 0.0f) || !(centre.view_depth > 0.0f))
        {
            return 0.0f;
        }
        constexpr float sigma = 2.0f;
        const float spatial = std::exp(-(distance * distance) / (2.0f * sigma * sigma));
        const float depth = std::exp(-std::abs(centre.view_depth - neighbour.view_depth) / (0.05f * centre.view_depth));
        const float facing = std::max(core::math::dot(centre.normal, neighbour.normal), 0.0f);
        const float facing2 = facing * facing;
        const float facing4 = facing2 * facing2;
        const float facing8 = facing4 * facing4;
        const float facing16 = facing8 * facing8;
        const float normal = facing16 * facing16;
        const float roughness = std::exp(-std::abs(centre.roughness - neighbour.roughness) / 0.1f);
        return spatial * depth * normal * roughness;
    }

    std::array<float, ray_traced_reflection_param_floats>
    pack_ray_traced_reflection_params(const core::math::mat4& inverse_projection,
                                      const core::math::mat4& view_to_world,
                                      uint32_t seed,
                                      uint32_t light_count,
                                      const core::math::vec3& ambient,
                                      bool environment)
    {
        std::array<float, ray_traced_reflection_param_floats> params{};
        std::memcpy(params.data(), inverse_projection.data(), sizeof(core::math::mat4));
        std::memcpy(params.data() + 16, view_to_world.data(), sizeof(core::math::mat4));
        // The seed and the light count are read as bits.
        std::memcpy(&params[32], &seed, sizeof(seed));
        std::memcpy(&params[33], &light_count, sizeof(light_count));
        params[34] = ray_traced_reflection_cutoff;
        params[35] = ray_traced_reflection_fade;
        params[36] = ray_traced_reflection_normal_offset;
        params[37] = ray_traced_reflection_min_offset;
        params[38] = ray_traced_reflection_ray_length;
        params[39] = 0.0f;
        params[40] = ambient.x;
        params[41] = ambient.y;
        params[42] = ambient.z;
        params[43] = environment ? 1.0f : 0.0f;
        return params;
    }

    std::array<float, ray_traced_reflection_temporal_floats>
    pack_ray_traced_reflection_temporal_params(const core::math::mat4& inverse_view_projection,
                                               const core::math::mat4& previous_view_projection,
                                               const core::math::mat4& view,
                                               bool history)
    {
        std::array<float, ray_traced_reflection_temporal_floats> params{};
        std::memcpy(params.data(), inverse_view_projection.data(), sizeof(core::math::mat4));
        std::memcpy(params.data() + 16, previous_view_projection.data(), sizeof(core::math::mat4));
        // Row 2 of the column-major view matrix: its z of each column; the
        // camera looks down -z, so the view depth is its negation.
        for (int column = 0; column < 4; ++column)
        {
            params[32 + column] = -view.m[column * 4 + 2];
        }
        params[36] = history ? 1.0f : 0.0f;
        params[37] = static_cast<float>(ray_traced_reflection_max_history);
        params[38] = ray_traced_reflection_depth_tolerance;
        params[39] = 0.0f;
        return params;
    }
} // namespace rendering_engine
