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
        case graphics_backend::webgpu:
            return "webgpu";
        case graphics_backend::null:
            return "null";
        }
        return "unknown";
    }

    const char* global_illumination_mode_name(global_illumination_mode mode) noexcept
    {
        switch (mode)
        {
        case global_illumination_mode::baked:
            return "baked";
        case global_illumination_mode::dynamic:
            return "dynamic";
        }
        return "unknown";
    }

    const char* hdr_output_mode_name(hdr_output_mode mode) noexcept
    {
        switch (mode)
        {
        case hdr_output_mode::off:
            return "off";
        case hdr_output_mode::automatic:
            return "auto";
        case hdr_output_mode::hdr10:
            return "hdr10";
        case hdr_output_mode::scrgb:
            return "scrgb";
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

    const char* webgpu_limits_name(webgpu_limits limits) noexcept
    {
        switch (limits)
        {
        case webgpu_limits::adapter:
            return "adapter";
        case webgpu_limits::desktop:
            return "desktop";
        case webgpu_limits::core:
            return "core";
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

    const char* path_tracer_traversal_name(path_tracer_traversal_mode traversal) noexcept
    {
        switch (traversal)
        {
        case path_tracer_traversal_mode::automatic:
            return "auto";
        case path_tracer_traversal_mode::software:
            return "software";
        case path_tracer_traversal_mode::hardware:
            return "hardware";
        }
        return "unknown";
    }

    const char* upscaler_kind_name(upscaler_kind upscaler) noexcept
    {
        switch (upscaler)
        {
        case upscaler_kind::taa:
            return "taa";
        case upscaler_kind::fsr2:
            return "fsr2";
        }
        return "unknown";
    }

    const char* frame_generator_kind_name(frame_generator_kind generator) noexcept
    {
        switch (generator)
        {
        case frame_generator_kind::automatic:
            return "auto";
        case frame_generator_kind::copy:
            return "copy";
        }
        return "unknown";
    }

    const char* upscaler_quality_mode_name(upscaler_quality_mode quality) noexcept
    {
        switch (quality)
        {
        case upscaler_quality_mode::native:
            return "native";
        case upscaler_quality_mode::quality:
            return "quality";
        case upscaler_quality_mode::balanced:
            return "balanced";
        case upscaler_quality_mode::performance:
            return "performance";
        case upscaler_quality_mode::ultra_performance:
            return "ultra_performance";
        }
        return "unknown";
    }
} // namespace rendering_engine
