// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file graphics_preset.hpp
 * @brief The settings a graphics backend starts with where they differ from the compiled defaults.
 *
 * A preset is the settings layer right above the compiled defaults (@c core::settings_layer::preset): the project's
 * settings, the user's file, the environment and the command line each override it, field by field.
 */

#pragma once

#include <string>

#include <nlohmann/json.hpp>

#include <core/export.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/graphics_settings.hpp>

namespace rendering_engine
{
    /** @brief The GPU interface's name for @p backend. */
    [[nodiscard]] ALPHA_API gpu::backend_type gpu_backend_type(graphics_backend backend);

    /**
     * @brief The backend that runs when the settings name @p wanted: @p wanted itself, or
     *        @ref default_graphics_backend where the build lacks it.
     */
    [[nodiscard]] ALPHA_API graphics_backend running_graphics_backend(graphics_backend wanted);

    /**
     * @brief The `web` preset, in the shape of `settings.json`: what the WebGPU backend starts with, in a page and on
     *        native Dawn alike, so a desktop run draws what the page will.
     */
    [[nodiscard]] ALPHA_API nlohmann::json web_graphics_preset();

    /**
     * @brief The preset of @p backend as @c core::load_settings takes it: the `web` preset's document for WebGPU, empty
     *        for a backend that starts with the compiled defaults.
     */
    [[nodiscard]] ALPHA_API std::string graphics_preset(graphics_backend backend);
} // namespace rendering_engine
