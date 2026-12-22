// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>

#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu
{
    /**
     * @brief The per-stage binding limits of a WebGPU device, by kind, as
     *        WebGPU's @c maxSampledTexturesPerShaderStage and its siblings
     *        name them.
     */
    struct webgpu_stage_limits
    {
        uint32_t sampled_textures{0};
        uint32_t samplers{0};
        uint32_t storage_buffers{0};
        uint32_t storage_textures{0};
        uint32_t uniform_buffers{0};

        friend constexpr bool operator==(const webgpu_stage_limits&, const webgpu_stage_limits&) = default;
    };

    /** @brief WebGPU's default per-stage limits: what any browser's WebGPU gives, a phone's included. */
    inline constexpr webgpu_stage_limits webgpu_default_stage_limits{16, 16, 8, 4, 12};

    /**
     * @brief The desktop tier's per-stage limits: WebGPU's defaults with the
     *        sampled textures, storage buffers and storage textures desktop
     *        browsers grant, the full lit path's budget.
     *
     * The numbers are the tiers Dawn, and so Chrome, reports on desktop GPUs
     * (its limit tiers in @c src/dawn/native/Limits.cpp): 48 sampled
     * textures and 8 storage textures, and 10 storage buffers, the tier a
     * Metal device reaches. The samplers stay at the default 16 on every
     * device. @c cmake/web/webgpu.js holds the page's copy
     * (@c desktopStageLimits), which a unit test holds to this one.
     */
    inline constexpr webgpu_stage_limits webgpu_desktop_stage_limits{48, 16, 10, 8, 12};

    /**
     * @brief The storage uses a WebGPU device gives a texture format: the one list of the formats the tier writes.
     *
     * @c rgba8_unorm, @c rgba16_float, @c rgba32_float, @c r32_float and @c rg32_float are written; @c r32_uint is
     * written and read back; no other format has a storage use. WGSL has no atomics on a storage texture, so none
     * offers @c texture_usage_storage_atomic. The WebGPU device's @c format_support and @c alpha_shaderc's check of
     * a shader's storage textures read it; @c render_device_profile (render_feature_plan.cpp) holds a copy of it for
     * a typical WebGPU device, which names this as its twin.
     *
     * @return The storage uses of @p format; 0 for a format with none.
     */
    constexpr texture_usage webgpu_storage_usage(texture_format format) noexcept
    {
        switch (format)
        {
        case texture_format::r32_uint:
            return texture_usage_storage | texture_usage_storage_read;
        case texture_format::rgba8_unorm:
        case texture_format::rgba16_float:
        case texture_format::rgba32_float:
        case texture_format::r32_float:
        case texture_format::rg32_float:
            return texture_usage_storage;
        default:
            return texture_usage{0};
        }
    }

    /** @brief The limits a WebGPU device asks of its adapter. */
    enum class webgpu_tier
    {
        adapter, /**< Every limit the adapter has and the optional features the engine uses. */
        desktop, /**< The desktop tier's limits, each clamped to the adapter's, and the optional features. */
        core,    /**< WebGPU's default limits and no optional feature. */
    };

    /**
     * @brief The per-stage limits a device asking for @p tier's asks of an
     *        adapter with @p adapter's: each of @p tier's, or the adapter's
     *        where it has less, so an adapter short of one limit gives up
     *        that one alone. An adapter has at least WebGPU's defaults.
     */
    constexpr webgpu_stage_limits clamp_to_adapter(const webgpu_stage_limits& tier,
                                                   const webgpu_stage_limits& adapter) noexcept
    {
        const auto least = [](uint32_t a, uint32_t b) { return a < b ? a : b; };
        return webgpu_stage_limits{least(tier.sampled_textures, adapter.sampled_textures),
                                   least(tier.samplers, adapter.samplers),
                                   least(tier.storage_buffers, adapter.storage_buffers),
                                   least(tier.storage_textures, adapter.storage_textures),
                                   least(tier.uniform_buffers, adapter.uniform_buffers)};
    }
} // namespace rendering_engine::gpu
