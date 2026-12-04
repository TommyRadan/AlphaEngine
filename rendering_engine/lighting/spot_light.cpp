// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/spot_light.hpp>

#include <memory>

namespace rendering_engine
{
    spot_light::spot_light() : light(light_type::spot) {}

    spot_light::~spot_light() = default;

    std::unique_ptr<spot_light> spot_light::create()
    {
        return std::make_unique<spot_light>();
    }
} // namespace rendering_engine
