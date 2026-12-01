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
        case graphics_backend::d3d12:
            return "d3d12";
        case graphics_backend::metal:
            return "metal";
        }
        return "unknown";
    }

    const char* d3d12_adapter_name(d3d12_adapter adapter) noexcept
    {
        switch (adapter)
        {
        case d3d12_adapter::hardware:
            return "hardware";
        case d3d12_adapter::warp:
            return "warp";
        }
        return "unknown";
    }

    const char* debug_layer_mode_name(gpu::debug_layer_mode mode) noexcept
    {
        switch (mode)
        {
        case gpu::debug_layer_mode::automatic:
            return "auto";
        case gpu::debug_layer_mode::off:
            return "off";
        case gpu::debug_layer_mode::on:
            return "on";
        case gpu::debug_layer_mode::gpu_validation:
            return "gpu";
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
