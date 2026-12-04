// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/directional_light.hpp>

#include <memory>

namespace rendering_engine
{
    directional_light::directional_light() : light(light_type::directional) {}
} // namespace rendering_engine

std::unique_ptr<rendering_engine::directional_light> rendering_engine::directional_light::create()
{
    return std::make_unique<directional_light>();
}
