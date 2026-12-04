// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/ambient_light.hpp>

namespace rendering_engine
{
    ambient_light::ambient_light() : light(light_type::ambient) {}

    ambient_light::~ambient_light() = default;
} // namespace rendering_engine
