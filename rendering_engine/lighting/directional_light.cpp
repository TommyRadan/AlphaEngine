// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/directional_light.hpp>

namespace rendering_engine
{
    directional_light::directional_light() : light(light_type::directional) {}

    directional_light::~directional_light() = default;
} // namespace rendering_engine
