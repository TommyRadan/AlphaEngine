// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/upscaler_selection.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace rendering_engine
{
    namespace
    {
        constexpr gpu::texture_usage k_storage = gpu::texture_usage_storage;
        constexpr gpu::texture_usage k_storage_read = gpu::texture_usage_storage | gpu::texture_usage_storage_read;
        constexpr gpu::texture_usage k_storage_atomic = gpu::texture_usage_storage | gpu::texture_usage_storage_atomic;

        constexpr std::array<upscaler_format_need, 9> k_fsr2_format_needs{{
            {gpu::texture_format::rgba16_float, k_storage, "rgba16_float"},
            {gpu::texture_format::r32_uint, k_storage_atomic, "r32_uint"},
            {gpu::texture_format::rg16_float, k_storage, "rg16_float"},
            {gpu::texture_format::r32_float, k_storage, "r32_float"},
            {gpu::texture_format::r16_float, k_storage_read, "r16_float"},
            {gpu::texture_format::r8_unorm, k_storage_read, "r8_unorm"},
            {gpu::texture_format::rgba8_unorm, k_storage, "rgba8_unorm"},
            {gpu::texture_format::rg8_unorm, k_storage, "rg8_unorm"},
            {gpu::texture_format::rg32_float, k_storage_read, "rg32_float"},
        }};

        // The first use of @p needed that @p supported lacks, as the
        // device-problem message names it.
        const char* missing_use(gpu::texture_usage needed, gpu::texture_usage supported)
        {
            if ((needed & gpu::texture_usage_storage) != 0 && (supported & gpu::texture_usage_storage) == 0)
            {
                return "storage";
            }
            if ((needed & gpu::texture_usage_storage_read) != 0 && (supported & gpu::texture_usage_storage_read) == 0)
            {
                return "storage reads";
            }
            if ((needed & gpu::texture_usage_storage_atomic) != 0 &&
                (supported & gpu::texture_usage_storage_atomic) == 0)
            {
                return "storage atomics";
            }
            return nullptr;
        }
    } // namespace

    float upscaler_quality_render_scale(upscaler_quality_mode quality) noexcept
    {
        switch (quality)
        {
        case upscaler_quality_mode::native:
            return 1.0f;
        case upscaler_quality_mode::quality:
            return 0.67f;
        case upscaler_quality_mode::balanced:
            return 0.59f;
        case upscaler_quality_mode::performance:
            return 0.5f;
        case upscaler_quality_mode::ultra_performance:
            return 0.33f;
        }
        return 1.0f;
    }

    float effective_render_scale(const graphics_settings& settings) noexcept
    {
        if (settings.render_scale > 0.0f)
        {
            return std::clamp(
                settings.render_scale, graphics_settings::min_render_scale, graphics_settings::max_render_scale);
        }
        return upscaler_quality_render_scale(settings.upscaler_quality);
    }

    float upscaler_mip_bias(upscaler_kind upscaler, float render_scale) noexcept
    {
        switch (upscaler)
        {
        case upscaler_kind::taa:
            return 0.0f;
        case upscaler_kind::fsr2:
            return std::log2(render_scale > 0.0f ? render_scale : 1.0f) - 1.0f;
        }
        return 0.0f;
    }

    std::span<const upscaler_format_need> fsr2_format_needs() noexcept
    {
        return k_fsr2_format_needs;
    }

    std::string fsr2_device_problem(bool compute, const format_support_query& format_support)
    {
        if (!compute)
        {
            return "the device has no compute shaders";
        }
        const std::string lack = fsr2_format_lack(format_support);
        return lack.empty() ? std::string{} : "the device lacks " + lack;
    }

    std::string fsr2_format_lack(const format_support_query& format_support)
    {
        const std::string missing = missing_format_uses(k_fsr2_format_needs, format_support);
        return missing.empty() ? std::string{} : "texture uses FSR 2 needs: " + missing;
    }

    std::string missing_format_uses(std::span<const upscaler_format_need> needs,
                                    const format_support_query& format_support)
    {
        std::string missing;
        for (const upscaler_format_need& need : needs)
        {
            const gpu::texture_usage supported = format_support ? format_support(need.format) : 0u;
            const char* use = missing_use(need.usage, supported);
            if (use == nullptr)
            {
                continue;
            }
            missing += missing.empty() ? "" : ", ";
            missing += need.name;
            missing += " (";
            missing += use;
            missing += ")";
        }
        return missing;
    }

    upscaler_selection select_upscaler(const graphics_settings& settings, const upscaler_availability& availability)
    {
        upscaler_selection selection;
        selection.render_scale = effective_render_scale(settings);
        selection.upscaler = settings.upscaler;
        if (settings.upscaler == upscaler_kind::fsr2)
        {
            if (!availability.fsr2_built)
            {
                selection.fallback_reason = "this build has no FSR 2 passes";
            }
            else if (!availability.fsr2_device_problem.empty())
            {
                selection.fallback_reason = availability.fsr2_device_problem;
            }
        }
        if (!selection.fallback_reason.empty())
        {
            selection.upscaler = upscaler_kind::taa;
        }
        selection.texture_mip_bias = upscaler_mip_bias(selection.upscaler, selection.render_scale);
        return selection;
    }
} // namespace rendering_engine
