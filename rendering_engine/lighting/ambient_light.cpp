// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/ambient_light.hpp>

#include <memory>

namespace rendering_engine
{
    ambient_light::ambient_light() : light(light_type::ambient) {}
} // namespace rendering_engine

std::unique_ptr<rendering_engine::ambient_light> rendering_engine::ambient_light::create()
{
    return std::make_unique<ambient_light>();
}
