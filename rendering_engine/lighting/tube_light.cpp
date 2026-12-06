// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/tube_light.hpp>

#include <memory>

namespace rendering_engine
{
    tube_light::tube_light() : light(light_type::tube) {}
} // namespace rendering_engine

std::unique_ptr<rendering_engine::tube_light> rendering_engine::tube_light::create()
{
    return std::make_unique<tube_light>();
}
