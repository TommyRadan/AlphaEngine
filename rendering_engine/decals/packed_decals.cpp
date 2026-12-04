// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/decals/packed_decals.hpp>

#include <algorithm>
#include <cmath>

namespace rendering_engine
{
    uint32_t pack_decal_cluster_info(uint32_t count, uint32_t per_cluster) noexcept
    {
        return std::min(count, 0xFFFFu) | (std::min(per_cluster, max_decals_per_cluster) << 16);
    }

    gpu_decal pack_decal(const selected_decal& selected) noexcept
    {
        const frame_decal& decal = *selected.decal;
        const decal_proxy& proxy = *decal.proxy;
        const decal_settings& settings = proxy.settings;

        gpu_decal packed{};
        // The world-to-box matrix's rows: the inverse's column-major data
        // read across.
        const core::math::mat4 to_box = core::math::inverse(proxy.box);
        for (int row = 0; row < 3; ++row)
        {
            for (int column = 0; column < 4; ++column)
            {
                packed.world_to_box[row][column] = to_box.data()[column * 4 + row];
            }
        }
        const float* box = proxy.box.data();
        for (int axis = 0; axis < 3; ++axis)
        {
            for (int component = 0; component < 3; ++component)
            {
                packed.axes[axis][component] = box[axis * 4 + component] * 0.5f;
            }
        }
        packed.centre[0] = box[12];
        packed.centre[1] = box[13];
        packed.centre[2] = box[14];
        packed.centre[3] = settings.color.w * selected.fade;

        packed.color[0] = settings.color.x;
        packed.color[1] = settings.color.y;
        packed.color[2] = settings.color.z;
        packed.color[3] = settings.albedo_strength;

        packed.params[0] = settings.normal_strength;
        packed.params[1] = settings.surface_strength;
        packed.params[2] = settings.roughness;
        packed.params[3] = settings.metalness;

        const decal_angle_cosines cosines =
            make_decal_angle_cosines(settings.angle_fade_start, settings.angle_fade_end);
        packed.fade[0] = cosines.start;
        packed.fade[1] = cosines.end;

        packed.info[0] = decal.layer;
        packed.info[1] = decal.maps;
        return packed;
    }

    void pack_decals(const view_decals& decals, std::vector<gpu_decal>& out)
    {
        out.clear();
        out.reserve(decals.decals.size());
        for (const selected_decal& selected : decals.decals)
        {
            out.push_back(pack_decal(selected));
        }
    }

    core::math::aabb decal_view_bounds(const core::math::mat4& view, const gpu_decal& decal) noexcept
    {
        const core::math::vec4 centre =
            view * core::math::vec4{decal.centre[0], decal.centre[1], decal.centre[2], 1.0f};
        core::math::vec3 extent{0.0f, 0.0f, 0.0f};
        for (const auto& axis : decal.axes)
        {
            const core::math::vec4 in_view = view * core::math::vec4{axis[0], axis[1], axis[2], 0.0f};
            extent += core::math::vec3{std::fabs(in_view.x), std::fabs(in_view.y), std::fabs(in_view.z)};
        }
        const core::math::vec3 middle{centre.x, centre.y, centre.z};
        return {middle - extent, middle + extent};
    }

    bool decal_meets_cluster(const gpu_light_cluster_params& params, uint32_t cluster, const gpu_decal& decal) noexcept
    {
        const core::math::aabb box = light_cluster_bounds(params, cluster);
        const core::math::aabb bounds = decal_view_bounds(params.view, decal);
        return bounds.max.x >= box.min.x && bounds.max.y >= box.min.y && bounds.max.z >= box.min.z &&
               bounds.min.x <= box.max.x && bounds.min.y <= box.max.y && bounds.min.z <= box.max.z;
    }

    void assign_decal_cluster(const gpu_light_cluster_params& params,
                              uint32_t cluster,
                              std::span<const gpu_decal> decals,
                              uint32_t capacity,
                              std::vector<uint32_t>& out)
    {
        out.clear();
        for (uint32_t index = 0; index < decals.size() && out.size() < capacity; ++index)
        {
            if (decal_meets_cluster(params, cluster, decals[index]))
            {
                out.push_back(index);
            }
        }
    }
} // namespace rendering_engine
