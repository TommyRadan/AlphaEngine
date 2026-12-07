// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/post_process_settings.hpp>

namespace rendering_engine
{
    const char* tonemap_curve_name(tonemap_curve curve) noexcept
    {
        switch (curve)
        {
        case tonemap_curve::none:
            return "none";
        case tonemap_curve::reinhard:
            return "reinhard";
        case tonemap_curve::aces:
            return "aces";
        }
        return "unknown";
    }

    const char* ambient_occlusion_level_name(ambient_occlusion_level level) noexcept
    {
        switch (level)
        {
        case ambient_occlusion_level::low:
            return "low";
        case ambient_occlusion_level::medium:
            return "medium";
        case ambient_occlusion_level::high:
            return "high";
        }
        return "unknown";
    }

    const char* depth_of_field_level_name(depth_of_field_level level) noexcept
    {
        switch (level)
        {
        case depth_of_field_level::low:
            return "low";
        case depth_of_field_level::medium:
            return "medium";
        case depth_of_field_level::high:
            return "high";
        }
        return "unknown";
    }

    const char* subsurface_scattering_level_name(subsurface_scattering_level level) noexcept
    {
        switch (level)
        {
        case subsurface_scattering_level::low:
            return "low";
        case subsurface_scattering_level::medium:
            return "medium";
        case subsurface_scattering_level::high:
            return "high";
        }
        return "unknown";
    }
} // namespace rendering_engine
