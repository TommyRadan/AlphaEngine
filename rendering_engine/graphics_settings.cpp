// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/graphics_settings.hpp>

namespace rendering_engine
{
    const char* graphics_backend_name(graphics_backend backend) noexcept
    {
        switch (backend)
        {
        case graphics_backend::vulkan:
            return "vulkan";
        }
        return "unknown";
    }

    const char* async_compute_mode_name(async_compute_mode mode) noexcept
    {
        switch (mode)
        {
        case async_compute_mode::automatic:
            return "auto";
        case async_compute_mode::on:
            return "on";
        case async_compute_mode::off:
            return "off";
        }
        return "unknown";
    }
} // namespace rendering_engine
