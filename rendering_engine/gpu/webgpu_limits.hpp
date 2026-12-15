// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>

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

        /** @brief Whether every limit here is at least @p other's. */
        constexpr bool covers(const webgpu_stage_limits& other) const noexcept
        {
            return sampled_textures >= other.sampled_textures && samplers >= other.samplers &&
                   storage_buffers >= other.storage_buffers && storage_textures >= other.storage_textures &&
                   uniform_buffers >= other.uniform_buffers;
        }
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

    /** @brief The limits a WebGPU device asks of its adapter. */
    enum class webgpu_tier
    {
        adapter, /**< Every limit the adapter has and the optional features the engine uses. */
        desktop, /**< The desktop tier's limits and the optional features the engine uses. */
        core,    /**< WebGPU's default limits and no optional feature. */
    };

    /**
     * @brief The tier a device asking for @p tier gets on an adapter with
     *        @p adapter's limits: the desktop tier falls to the core tier on
     *        an adapter that lacks one of its limits.
     */
    constexpr webgpu_tier resolve_webgpu_tier(webgpu_tier tier, const webgpu_stage_limits& adapter) noexcept
    {
        if (tier == webgpu_tier::desktop && !adapter.covers(webgpu_desktop_stage_limits))
        {
            return webgpu_tier::core;
        }
        return tier;
    }
} // namespace rendering_engine::gpu
