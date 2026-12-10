// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/render_origin.hpp>

#include <cmath>

core::math::dvec3 rendering_engine::next_render_origin(const core::math::dvec3& current,
                                                       const core::math::dvec3& eye) noexcept
{
    if (!std::isfinite(eye.x) || !std::isfinite(eye.y))
    {
        return current;
    }
    if (std::abs(eye.x - current.x) <= render_origin_reach && std::abs(eye.y - current.y) <= render_origin_reach)
    {
        return current;
    }
    return core::math::dvec3{std::round(eye.x / render_origin_grid) * render_origin_grid,
                             std::round(eye.y / render_origin_grid) * render_origin_grid,
                             0.0};
}
