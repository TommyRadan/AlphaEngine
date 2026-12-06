// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/rect_light.hpp>

#include <memory>

namespace rendering_engine
{
    rect_light::rect_light() : light(light_type::rect) {}
} // namespace rendering_engine

std::unique_ptr<rendering_engine::rect_light> rendering_engine::rect_light::create()
{
    return std::make_unique<rect_light>();
}
