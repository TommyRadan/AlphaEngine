// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/point_light.hpp>

namespace rendering_engine
{
    point_light::point_light() : light(light_type::point) {}

    point_light::~point_light() = default;
} // namespace rendering_engine
