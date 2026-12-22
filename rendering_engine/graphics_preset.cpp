// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/graphics_preset.hpp>

#include <stdexcept>

namespace rendering_engine
{
    gpu::backend_type gpu_backend_type(graphics_backend backend)
    {
        switch (backend)
        {
        case graphics_backend::vulkan:
            return gpu::backend_type::vulkan;
        case graphics_backend::d3d12:
            return gpu::backend_type::d3d12;
        case graphics_backend::metal:
            return gpu::backend_type::metal;
        case graphics_backend::webgpu:
            return gpu::backend_type::webgpu;
        case graphics_backend::null:
            return gpu::backend_type::null;
        }
        throw std::logic_error{"gpu_backend_type: unknown graphics_backend"};
    }

    graphics_backend running_graphics_backend(graphics_backend wanted)
    {
        return gpu::backend_available(gpu_backend_type(wanted)) ? wanted : default_graphics_backend;
    }

    nlohmann::json web_graphics_preset()
    {
        nlohmann::json graphics;
        // The passes no WebGPU device runs, which the render feature plan (render_feature_plan.hpp) falls back from.
        graphics["mesh_shaders"] = false;
        graphics["async_compute"] = async_compute_mode_name(async_compute_mode::off);
        graphics["dynamic_gi"] = false;
        graphics["upscaler"] = upscaler_kind_name(upscaler_kind::taa);
        // The scene at the output's resolution and the shadow and probe maps at the desktop's sizes. The desktop tier
        // draws the full lit path, so a WebGPU picture differs from another backend's by the plan's fallbacks alone;
        // every size is within WebGPU's default limit of 8192 texels a side. They are stated here, though the
        // compiled defaults are the same today, so that raising those for the desktop leaves the page's as they are.
        graphics["upscaler_quality"] = upscaler_quality_mode_name(upscaler_quality_mode::native);
        graphics["reflection_probe_resolution"] = 128;
        nlohmann::json shadows;
        shadows["resolution"] = 2048;
        shadows["atlas_size"] = 4096;
        return {{"graphics", std::move(graphics)}, {"shadows", std::move(shadows)}};
    }

    std::string graphics_preset(graphics_backend backend)
    {
        return backend == graphics_backend::webgpu ? web_graphics_preset().dump() : std::string{};
    }
} // namespace rendering_engine
