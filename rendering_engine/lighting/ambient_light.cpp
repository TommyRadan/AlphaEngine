// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/ambient_light.hpp>

#include <memory>

namespace rendering_engine
{
    ambient_light::ambient_light() : light(light_type::ambient) {}

    ambient_light::~ambient_light() = default;

    std::unique_ptr<ambient_light> ambient_light::create()
    {
        return std::make_unique<ambient_light>();
    }
} // namespace rendering_engine
