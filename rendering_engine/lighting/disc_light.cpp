// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/disc_light.hpp>

#include <memory>

namespace rendering_engine
{
    disc_light::disc_light() : light(light_type::disc) {}
} // namespace rendering_engine

std::unique_ptr<rendering_engine::disc_light> rendering_engine::disc_light::create()
{
    return std::make_unique<disc_light>();
}
