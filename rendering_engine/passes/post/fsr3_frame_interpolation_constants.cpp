// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/fsr3_frame_interpolation_constants.hpp>

#include <algorithm>
#include <cmath>

#include <rendering_engine/passes/post/fsr2_constants.hpp>
#include <rendering_engine/view_depth.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    constexpr gpu::texture_usage k_storage = gpu::texture_usage_storage;
    constexpr gpu::texture_usage k_storage_read = gpu::texture_usage_storage | gpu::texture_usage_storage_read;
    constexpr gpu::texture_usage k_storage_atomic = gpu::texture_usage_storage | gpu::texture_usage_storage_atomic;

    constexpr std::array<rendering_engine::upscaler_format_need, 5> k_format_needs{{
        {gpu::texture_format::rgba16_float, k_storage_read, "rgba16_float"},
        {gpu::texture_format::r32_uint, k_storage_atomic, "r32_uint"},
        {gpu::texture_format::rg16_float, k_storage, "rg16_float"},
        {gpu::texture_format::r32_float, k_storage, "r32_float"},
        {gpu::texture_format::rg8_unorm, k_storage, "rg8_unorm"},
    }};
} // namespace

namespace rendering_engine
{
    fsr3_fi_constants fsr3_fi_frame_constants(const fsr3_fi_frame_inputs& inputs) noexcept
    {
        const auto render_width = static_cast<int32_t>(inputs.render_width);
        const auto render_height = static_cast<int32_t>(inputs.render_height);
        const auto display_width = static_cast<int32_t>(inputs.display_width);
        const auto display_height = static_cast<int32_t>(inputs.display_height);

        fsr3_fi_constants constants{};
        constants.render_size = {render_width, render_height};
        constants.max_render_size = {render_width, render_height};
        constants.display_size = {display_width, display_height};
        constants.display_size_rcp = {display_width > 0 ? 1.0f / static_cast<float>(display_width) : 0.0f,
                                      display_height > 0 ? 1.0f / static_cast<float>(display_height) : 0.0f};
        // FSR 3 interpolates the whole display, whose size the upscaler
        // targets.
        constants.upscaler_target_size = {display_width, display_height};
        constants.interpolation_rect_base = {0, 0};
        constants.interpolation_rect_size = {display_width, display_height};
        constants.mode = 0;
        constants.reset = inputs.reset ? 1 : 0;

        // FidelityFX's depth factors are FSR 2's for the same projection
        // (setupDeviceDepthToViewSpaceDepthParams in both runtimes), as is
        // the tangent of half the horizontal field of view.
        const fsr2_view_factors factors = fsr2_projection_factors(inputs.projection);
        constants.device_to_view_depth = factors.device_to_view_depth;
        constants.tan_half_fov = factors.tan_half_fov;
        // The planes the factors map depth 1 and 0 to, Z = [1] / (depth - [0]).
        const float offset = factors.device_to_view_depth[0];
        const float scale = factors.device_to_view_depth[1];
        if (offset != 0.0f && offset != 1.0f)
        {
            constants.camera_near = std::abs(scale / (view_depth_near - offset));
            constants.camera_far = std::abs(scale / (view_depth_far - offset));
        }

        // FidelityFX hands the kernels its frame time clamped as FSR 3 does.
        constants.delta_time = std::clamp(inputs.delta_seconds, 0.0f, 1.0f);

        // No HUD-less image and no distortion field: FidelityFX's defaults,
        // one texel of no offset.
        constants.hudless_attached_factor = 0;
        constants.distortion_field_size = {1, 1};

        // The optical flow's scale and block size FSR 3 hands its frame
        // interpolation: one block per 8 display pixels.
        constants.optical_flow_scale = {display_width > 0 ? 1.0f / static_cast<float>(display_width) : 0.0f,
                                        display_height > 0 ? 1.0f / static_cast<float>(display_height) : 0.0f};
        constants.optical_flow_block_size = fsr3_fi_optical_flow_block_size;
        constants.dispatch_flags = 0;

        // The composition holds gamma-encoded colour with 1 at SDR white.
        constants.back_buffer_transfer_function = 0;
        constants.min_max_luminance = {0.0f, 1000.0f};

        const core::math::vec2 jitter =
            fsr2_jitter_pixels(inputs.jitter_ndc, inputs.render_width, inputs.render_height);
        constants.jitter = {jitter.x, jitter.y};
        // The velocity pass writes current minus previous UV; FidelityFX
        // reads the offset from the current position to the previous one,
        // in UV, which its runtime divides the application's scale by the
        // motion vectors' size for.
        constants.motion_vector_scale = {-1.0f, -1.0f};
        return constants;
    }

    fsr3_fi_pyramid_dispatch fsr3_fi_pyramid_setup(uint32_t width, uint32_t height) noexcept
    {
        fsr3_fi_pyramid_dispatch dispatch{};
        if (width == 0 || height == 0)
        {
            return dispatch;
        }
        // ffxSpdSetup over the rectangle (0, 0, width, height): the first
        // work group at offset 0, the last covering the last texel.
        dispatch.groups_x = (width - 1) / 64 + 1;
        dispatch.groups_y = (height - 1) / 64 + 1;
        dispatch.constants.num_work_groups = dispatch.groups_x * dispatch.groups_y;
        const uint32_t longest = std::max(width, height);
        dispatch.constants.mips =
            static_cast<uint32_t>(std::min(std::floor(std::log2(static_cast<float>(longest))), 12.0f));
        dispatch.constants.work_group_offset = {0, 0};
        return dispatch;
    }

    uint32_t fsr3_fi_pyramid_mip_count(uint32_t display_width, uint32_t display_height) noexcept
    {
        // A full chain from half the display (FidelityFX creates the
        // pyramid at displaySize / 2 with every level).
        uint32_t extent = std::max({display_width / 2, display_height / 2, 1u});
        uint32_t levels = 1;
        while (extent > 1)
        {
            extent /= 2;
            ++levels;
        }
        return levels;
    }

    std::span<const upscaler_format_need> fsr3_fi_format_needs() noexcept
    {
        return k_format_needs;
    }

    std::string fsr3_frame_generation_device_problem(bool compute, const format_support_query& format_support)
    {
        if (!compute)
        {
            return "the device has no compute shaders";
        }
        const std::string missing = missing_format_uses(k_format_needs, format_support);
        return missing.empty() ? std::string{}
                               : "the device lacks texture uses FSR 3 frame interpolation needs: " + missing;
    }
} // namespace rendering_engine
