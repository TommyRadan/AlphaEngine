// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/decals/decal.hpp>

#include <algorithm>

namespace rendering_engine
{
    void place_decal(const core::math::mat4& world, decal_proxy& proxy) noexcept
    {
        const core::math::vec3& size = proxy.settings.size;
        const core::math::vec3 extent{std::max(size.x, decal_settings::min_size),
                                      std::max(size.y, decal_settings::min_size),
                                      std::max(size.z, decal_settings::min_size)};
        proxy.world = world;
        proxy.box = world * core::math::scale(extent);
    }

    core::math::aabb decal_world_bounds(const decal_proxy& proxy) noexcept
    {
        const core::math::aabb unit{{-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}};
        return core::math::transform(unit, proxy.box);
    }
} // namespace rendering_engine
