// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/physics/buoyancy.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/vec4.hpp>

namespace runtime::physics
{
    std::array<buoyancy_point, buoyancy_point_count> buoyancy_box_points(const core::math::vec3& center,
                                                                         const core::math::vec3& size) noexcept
    {
        const core::math::vec3 quarter{0.25f * std::fabs(size.x), 0.25f * std::fabs(size.y), 0.25f * std::fabs(size.z)};
        const float volume = std::fabs(size.x * size.y * size.z) / static_cast<float>(buoyancy_point_count);
        std::array<buoyancy_point, buoyancy_point_count> points{};
        for (std::uint32_t i = 0; i < buoyancy_point_count; ++i)
        {
            const float x = (i & 1u) != 0 ? quarter.x : -quarter.x;
            const float y = (i & 2u) != 0 ? quarter.y : -quarter.y;
            const float z = (i & 4u) != 0 ? quarter.z : -quarter.z;
            points[i].position = center + core::math::vec3{x, y, z};
            points[i].volume = volume;
        }
        return points;
    }

    float buoyancy_submerged(float z, float height, float surface) noexcept
    {
        if (!(height > 0.0f))
        {
            return z <= surface ? 1.0f : 0.0f;
        }
        return std::clamp((surface - (z - 0.5f * height)) / height, 0.0f, 1.0f);
    }

    float buoyancy_forces(const buoyancy_body& body,
                          const core::math::vec3& center,
                          const core::math::vec3& size,
                          float drag,
                          const core::math::vec3& gravity,
                          const buoyancy_surface& surface,
                          std::vector<buoyancy_force>& forces)
    {
        forces.clear();
        const core::math::mat4 axes_matrix{body.world};
        const float* m = axes_matrix.data();
        const core::math::vec3 axes[3] = {core::math::vec3{m[0], m[1], m[2]},
                                          core::math::vec3{m[4], m[5], m[6]},
                                          core::math::vec3{m[8], m[9], m[10]}};
        // A cell is half the box along each axis; the height it spans in
        // the world is that of its box along the world's Z.
        const float half[3] = {0.5f * std::fabs(size.x), 0.5f * std::fabs(size.y), 0.5f * std::fabs(size.z)};
        const float cell_height =
            std::fabs(axes[0].z) * half[0] + std::fabs(axes[1].z) * half[1] + std::fabs(axes[2].z) * half[2];
        const float volume_scale =
            core::math::length(axes[0]) * core::math::length(axes[1]) * core::math::length(axes[2]);
        const float point_mass = body.mass / static_cast<float>(buoyancy_point_count);

        float total = 0.0f;
        float submerged = 0.0f;
        for (const buoyancy_point& cell : buoyancy_box_points(center, size))
        {
            const core::math::dvec3 point = core::math::transform_point(body.world, cell.position);
            const float volume = cell.volume * volume_scale;
            total += volume;
            const std::optional<buoyancy_water> water = surface ? surface(point.x, point.y) : std::nullopt;
            if (!water.has_value())
            {
                continue;
            }
            const float share = buoyancy_submerged(static_cast<float>(point.z), cell_height, water->height);
            if (!(share > 0.0f))
            {
                continue;
            }
            submerged += volume * share;
            const core::math::vec3 velocity =
                body.linear_velocity +
                core::math::cross(body.angular_velocity, core::math::vec3{point - body.center_of_mass});
            const core::math::vec3 force =
                gravity * (-water->density * volume * share) - velocity * (drag * point_mass * share);
            forces.push_back({force, point});
        }
        return total > 0.0f ? submerged / total : 0.0f;
    }
} // namespace runtime::physics
