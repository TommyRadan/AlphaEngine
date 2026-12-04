// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/spot_light.hpp>

#include <memory>

namespace rendering_engine
{
    spot_light::spot_light() : light(light_type::spot) {}
} // namespace rendering_engine

std::unique_ptr<rendering_engine::spot_light> rendering_engine::spot_light::create()
{
    return std::make_unique<spot_light>();
}
