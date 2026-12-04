// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/morph_targets.hpp>

#include <algorithm>
#include <cstring>

#include <assets/vertex.hpp>
#include <core/math/math.hpp>

namespace assets
{
    namespace
    {
        namespace math = core::math;

        math::vec3 read_vec3(const std::byte* record, uint32_t offset)
        {
            math::vec3 value{};
            std::memcpy(&value, record + offset, sizeof(value));
            return value;
        }

        void write_vec3(std::byte* record, uint32_t offset, const math::vec3& value)
        {
            std::memcpy(record + offset, &value, sizeof(value));
        }

        // @p value scaled to unit length, or left as it is when it has none.
        math::vec3 renormalised(const math::vec3& value)
        {
            const float length = math::length(value);
            return length > 0.0f ? value / length : value;
        }
    } // namespace

    bool morphable(const mesh_data& mesh) noexcept
    {
        if (mesh.morph_targets.empty() || mesh.vertex_stride == 0 ||
            (mesh.format != vertex_format::position_uv_normal_tangent &&
             mesh.format != vertex_format::position_uv_normal_tangent_skin) ||
            mesh.vertex_stride != vertex_format_stride(mesh.format) ||
            mesh.vertex_bytes.size() % mesh.vertex_stride != 0)
        {
            return false;
        }
        const std::size_t vertex_count = mesh.vertex_bytes.size() / mesh.vertex_stride;
        const auto fits = [vertex_count](const std::vector<math::vec3>& channel)
        { return channel.empty() || channel.size() == vertex_count; };
        return std::all_of(mesh.morph_targets.begin(),
                           mesh.morph_targets.end(),
                           [&fits](const morph_target& target)
                           { return fits(target.positions) && fits(target.normals) && fits(target.tangents); });
    }

    std::optional<math::aabb> morph_position_extent(const mesh_data& mesh)
    {
        std::optional<math::aabb> extent;
        for (const morph_target& target : mesh.morph_targets)
        {
            if (target.positions.empty())
            {
                continue;
            }
            math::vec3 low{0.0f, 0.0f, 0.0f};
            math::vec3 high{0.0f, 0.0f, 0.0f};
            for (const math::vec3& offset : target.positions)
            {
                low = math::vec3{std::min(low.x, offset.x), std::min(low.y, offset.y), std::min(low.z, offset.z)};
                high = math::vec3{std::max(high.x, offset.x), std::max(high.y, offset.y), std::max(high.z, offset.z)};
            }
            if (!extent.has_value())
            {
                extent = math::aabb{math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{0.0f, 0.0f, 0.0f}};
            }
            extent->min += low;
            extent->max += high;
        }
        return extent;
    }

    void apply_morph_targets(const mesh_data& mesh, std::span<const float> weights, std::vector<std::byte>& vertices)
    {
        vertices = mesh.vertex_bytes;
        if (!morphable(mesh))
        {
            return;
        }
        const std::size_t vertex_count = mesh.vertex_bytes.size() / mesh.vertex_stride;
        const std::size_t targets = std::min(weights.size(), mesh.morph_targets.size());
        for (std::size_t v = 0; v < vertex_count; ++v)
        {
            std::byte* record = vertices.data() + v * mesh.vertex_stride;
            math::vec3 position = read_vec3(record, 0);
            math::vec3 normal = read_vec3(record, morph_normal_offset);
            math::vec3 tangent = read_vec3(record, morph_tangent_offset);
            for (std::size_t t = 0; t < targets; ++t)
            {
                const float weight = weights[t];
                if (weight == 0.0f)
                {
                    continue;
                }
                const morph_target& target = mesh.morph_targets[t];
                if (!target.positions.empty())
                {
                    position += target.positions[v] * weight;
                }
                if (!target.normals.empty())
                {
                    normal += target.normals[v] * weight;
                }
                if (!target.tangents.empty())
                {
                    tangent += target.tangents[v] * weight;
                }
            }
            write_vec3(record, 0, position);
            write_vec3(record, morph_normal_offset, renormalised(normal));
            write_vec3(record, morph_tangent_offset, renormalised(tangent));
        }
    }
} // namespace assets
