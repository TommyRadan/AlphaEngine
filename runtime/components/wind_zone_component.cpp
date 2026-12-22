// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/wind_zone_component.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/dmat4.hpp>
#include <core/math/trs.hpp>
#include <runtime/node.hpp>

rendering_engine::wind_zone runtime::wind_zone_component::in_world(const node& owner) const
{
    const core::math::dmat4 world = owner.world_matrix();
    rendering_engine::wind_zone zone;
    zone.center = core::math::get_translation(world);
    // The turn and the scale, taken about the node so a far one keeps them.
    const core::math::trs pose = core::math::to_trs(core::math::relative_to(world, zone.center));
    const core::math::vec3 stretch{std::fabs(pose.scale.x), std::fabs(pose.scale.y), std::fabs(pose.scale.z)};
    zone.rotation = pose.rotation;
    if (shape == wind_zone_shape::box)
    {
        zone.half_extents = half_extents * stretch;
    }
    else
    {
        zone.radius = radius * std::max({stretch.x, stretch.y, stretch.z});
    }
    zone.falloff = falloff;
    zone.scale = scale;
    zone.turn = turn;
    return zone;
}
