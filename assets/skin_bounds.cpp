// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/skin_bounds.hpp>

#include <algorithm>
#include <cstddef>
#include <cstring>

#include <assets/mesh_data.hpp>
#include <assets/vertex.hpp>

namespace assets
{
    std::vector<std::optional<core::math::aabb>> compute_joint_bounds(const mesh_data& data)
    {
        using skin_vertex = vertex_position_uv_normal_tangent_skin;
        std::vector<std::optional<core::math::aabb>> bounds;
        if (data.format != vertex_format::position_uv_normal_tangent_skin || data.vertex_stride != sizeof(skin_vertex))
        {
            return bounds;
        }

        const std::size_t count = data.vertex_bytes.size() / sizeof(skin_vertex);
        for (std::size_t v = 0; v < count; ++v)
        {
            skin_vertex vertex{};
            std::memcpy(&vertex, data.vertex_bytes.data() + v * sizeof(skin_vertex), sizeof(skin_vertex));
            for (int k = 0; k < 4; ++k)
            {
                // A zero weight leaves the joint out of the blend, so it does
                // not move the vertex.
                if (!(vertex.weights.data()[k] > 0.0f))
                {
                    continue;
                }
                const std::size_t joint = vertex.joints[static_cast<std::size_t>(k)];
                if (joint >= bounds.size())
                {
                    bounds.resize(joint + 1);
                }
                std::optional<core::math::aabb>& box = bounds[joint];
                box = box.has_value() ? core::math::merge(*box, vertex.pos) : core::math::aabb{vertex.pos, vertex.pos};
            }
        }
        return bounds;
    }

    std::optional<core::math::aabb>
    compute_skinned_bounds(std::span<const std::optional<core::math::aabb>> joint_bounds,
                           std::span<const core::math::mat4> palette)
    {
        if (palette.empty())
        {
            return std::nullopt;
        }

        std::optional<core::math::aabb> result;
        for (std::size_t joint = 0; joint < joint_bounds.size(); ++joint)
        {
            if (!joint_bounds[joint].has_value())
            {
                continue;
            }
            const core::math::mat4& matrix = palette[std::min(joint, palette.size() - 1)];
            const core::math::aabb box = core::math::transform(*joint_bounds[joint], matrix);
            result = result.has_value() ? core::math::merge(*result, box) : box;
        }
        return result;
    }
} // namespace assets
