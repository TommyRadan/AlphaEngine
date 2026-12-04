// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <memory>

#include <core/export.hpp>
#include <rendering_engine/lighting/light.hpp>

namespace rendering_engine
{
    // Uniform fill light that reaches every surface from all directions
    // equally — no position, no direction. The scene pass sums every
    // ambient light's @c color * @c intensity into a single ambient term
    // in the lights UBO.
    struct ALPHA_API ambient_light : light
    {
        ambient_light();
        ~ambient_light() override;

        /**
         * @brief A new ambient light, made in the engine's code: one a game
         *        module library makes itself has the library's copy of its
         *        virtual table on MSVC, which a reload of the library
         *        refuses to leave behind.
         */
        static std::unique_ptr<ambient_light> create();
    };
} // namespace rendering_engine
