// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/light_clusters.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/sphere.hpp>

namespace rendering_engine
{
    namespace
    {
        // The view depth of the point NDC depth @p ndc_z unprojects to on
        // the view axis.
        float unprojected_depth(const core::math::mat4& inverse_projection, float ndc_z) noexcept
        {
            const core::math::vec4 view = inverse_projection * core::math::vec4{0.0f, 0.0f, ndc_z, 1.0f};
            return -view.z / view.w;
        }

        uint32_t tile_of(float ndc, uint32_t tiles) noexcept
        {
            const float tile = std::floor((ndc * 0.5f + 0.5f) * static_cast<float>(tiles));
            return static_cast<uint32_t>(std::clamp(tile, 0.0f, static_cast<float>(tiles - 1)));
        }
    } // namespace

    light_cluster_depth make_light_cluster_depth(const core::math::mat4& projection) noexcept
    {
        const core::math::mat4 inverse_projection = core::math::inverse(projection);
        light_cluster_depth depth{};
        depth.near_depth = unprojected_depth(inverse_projection, 0.0f);
        depth.far_depth = unprojected_depth(inverse_projection, 1.0f);
        if (!(depth.far_depth > depth.near_depth))
        {
            depth.far_depth = depth.near_depth + 1.0f;
        }
        const auto slices = static_cast<float>(light_cluster_slices);
        depth.linear = !(depth.near_depth > 0.0f);
        if (depth.linear)
        {
            depth.scale = slices / (depth.far_depth - depth.near_depth);
            depth.bias = -depth.near_depth * depth.scale;
        }
        else
        {
            const float log_ratio = std::log(depth.far_depth / depth.near_depth);
            depth.scale = slices / log_ratio;
            depth.bias = -std::log(depth.near_depth) * depth.scale;
        }
        return depth;
    }

    uint32_t light_cluster_slice(const light_cluster_depth& depth, float view_depth) noexcept
    {
        const float mapped = depth.linear ? view_depth : std::log(std::max(view_depth, 1e-30f));
        const float slice = std::floor(mapped * depth.scale + depth.bias);
        return static_cast<uint32_t>(std::clamp(slice, 0.0f, static_cast<float>(light_cluster_slices - 1)));
    }

    float light_cluster_slice_depth(const light_cluster_depth& depth, uint32_t slice) noexcept
    {
        const float mapped = (static_cast<float>(slice) - depth.bias) / depth.scale;
        return depth.linear ? mapped : std::exp(mapped);
    }

    uint32_t light_cluster_index(const core::math::mat4& projection,
                                 const light_cluster_depth& depth,
                                 const core::math::vec3& view_position) noexcept
    {
        const core::math::vec4 clip =
            projection * core::math::vec4{view_position.x, view_position.y, view_position.z, 1.0f};
        const uint32_t x = tile_of(clip.x / clip.w, light_cluster_tiles_x);
        const uint32_t y = tile_of(clip.y / clip.w, light_cluster_tiles_y);
        const uint32_t slice = light_cluster_slice(depth, -view_position.z);
        return x + light_cluster_tiles_x * (y + light_cluster_tiles_y * slice);
    }

    gpu_light_cluster_params make_light_cluster_params(const core::math::mat4& view,
                                                       const core::math::mat4& projection,
                                                       uint32_t local_light_count,
                                                       uint32_t lights_per_cluster) noexcept
    {
        const light_cluster_depth depth = make_light_cluster_depth(projection);
        gpu_light_cluster_params params{};
        params.view = view;
        params.projection = projection;
        params.inverse_projection = core::math::inverse(projection);
        params.grid[3] = std::clamp(lights_per_cluster, 1u, max_lights_per_cluster);
        params.depth[0] = depth.near_depth;
        params.depth[1] = depth.far_depth;
        params.depth[2] = depth.scale;
        params.depth[3] = depth.bias;
        params.info[0] = local_light_count;
        params.info[1] = depth.linear ? 1u : 0u;
        return params;
    }

    void pack_light_cluster_bounds(const view_lights& lights, std::vector<core::math::vec4>& out)
    {
        out.clear();
        out.reserve(lights.point.size() + lights.spot.size());
        const auto pack = [&out](const light_proxy* light)
        {
            core::math::sphere bounds{};
            if (local_light_bounds(*light, bounds))
            {
                out.push_back({bounds.center.x, bounds.center.y, bounds.center.z, bounds.radius});
            }
            else
            {
                out.push_back({light->position.x, light->position.y, light->position.z, -1.0f});
            }
        };
        for (const light_proxy* light : lights.point)
        {
            pack(light);
        }
        for (const light_proxy* light : lights.spot)
        {
            pack(light);
        }
    }
} // namespace rendering_engine
