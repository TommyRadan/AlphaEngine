// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/fsr2_constants.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

#include <rendering_engine/passes/projection_jitter.hpp>

namespace
{
    // FSR 2's depth factors for a finite projection with depth 1 at
    // @p near_plane and 0 at @p far_plane (setupDeviceDepthToViewSpaceDepthParams'
    // inverted case).
    std::array<float, 4> finite_depth_factors(float near_plane, float far_plane) noexcept
    {
        const float q = near_plane / (far_plane - near_plane);
        return {-q, q * far_plane, 0.0f, 0.0f};
    }
} // namespace

namespace rendering_engine
{
    bool fsr2_render_size_supported(uint32_t render_width, uint32_t render_height) noexcept
    {
        return std::min(render_width, render_height) >= 32 && std::max(render_width, render_height) >= 64;
    }

    core::math::vec2 fsr2_jitter_offset(uint64_t index, uint32_t phase_count) noexcept
    {
        const uint32_t phases = std::max(phase_count, 1u);
        const auto sample = static_cast<uint32_t>(index % phases) + 1u;
        return core::math::vec2{halton(sample, 2u) - 0.5f, halton(sample, 3u) - 0.5f};
    }

    core::math::vec2
    fsr2_jitter_ndc(uint64_t frame_index, uint32_t render_width, uint32_t render_height, uint32_t output_width) noexcept
    {
        if (render_width == 0 || render_height == 0)
        {
            return core::math::vec2{0.0f, 0.0f};
        }
        const core::math::vec2 offset =
            fsr2_jitter_offset(frame_index, upscaler_jitter_phase_count(render_width, output_width));
        return core::math::vec2{2.0f * offset.x / static_cast<float>(render_width),
                                -2.0f * offset.y / static_cast<float>(render_height)};
    }

    core::math::vec2
    fsr2_jitter_pixels(const core::math::vec2& jitter_ndc, uint32_t render_width, uint32_t render_height) noexcept
    {
        return core::math::vec2{0.5f * jitter_ndc.x * static_cast<float>(render_width),
                                -0.5f * jitter_ndc.y * static_cast<float>(render_height)};
    }

    fsr2_view_factors fsr2_projection_factors(const core::math::mat4& projection) noexcept
    {
        // Column-major: row r of column c at m[c * 4 + r].
        const float* m = projection.m;
        fsr2_view_factors factors{};
        if (m[11] != 0.0f)
        {
            // Perspective: clip w = m[11] * z and clip z = m[10] * z + m[14],
            // so with Z = m[11] * z, the distance in front of the camera,
            // depth = m[10] / m[11] + m[14] / Z, and Z = m[14] / (depth - m[10] / m[11]).
            // A view-space position at NDC (x, y) and distance Z is
            // (x * Z / m[0], y * Z / m[5]), and 1 / m[0] is tan(fov_x / 2).
            // A far plane at infinity leaves m[10] at 0, and the background
            // no distance: FSR 2 holds the offset an epsilon below 0 there.
            factors.device_to_view_depth = {
                std::min(m[10] / m[11], -std::numeric_limits<float>::epsilon()), m[14], 1.0f / m[0], 1.0f / m[5]};
            factors.tan_half_fov = 1.0f / m[0];
            return factors;
        }
        // Orthographic: depth = m[10] * z + m[14], 0 on the far plane at
        // z = -far. FSR 2's hyperbolic form cannot map depth linearly; planes
        // at half the far plane and the far plane order depths as the
        // projection does and stay well conditioned in floats, where a near
        // plane close to the eye would cancel every far depth to nothing.
        if (m[10] != 0.0f)
        {
            const float far_plane = m[14] / m[10];
            if (far_plane > 0.0f)
            {
                factors.device_to_view_depth = finite_depth_factors(0.5f * far_plane, far_plane);
                return factors;
            }
        }
        // A projection that maps no depth range (the identity of a frame
        // with no camera): the planes of a default perspective camera.
        factors.device_to_view_depth = finite_depth_factors(0.1f, 1000.0f);
        return factors;
    }

    fsr2_constants fsr2_frame_constants(const fsr2_frame_inputs& inputs, fsr2_history& history) noexcept
    {
        const auto render_width = static_cast<int32_t>(inputs.render_width);
        const auto render_height = static_cast<int32_t>(inputs.render_height);

        fsr2_constants constants{};
        constants.render_size = {render_width, render_height};
        constants.max_render_size = {render_width, render_height};
        constants.display_size = {static_cast<int32_t>(inputs.output_width),
                                  static_cast<int32_t>(inputs.output_height)};
        constants.input_color_resource_dimensions = {render_width, render_height};
        // FSR 2 divides the largest render size by 2 << level, in floats.
        const auto mip_divisor = static_cast<float>(2 << fsr2_luma_mip_level);
        constants.luma_mip_dimensions = {static_cast<int32_t>(static_cast<float>(render_width) / mip_divisor),
                                         static_cast<int32_t>(static_cast<float>(render_height) / mip_divisor)};
        constants.luma_mip_level_to_use = fsr2_luma_mip_level;

        const fsr2_view_factors factors = fsr2_projection_factors(inputs.projection);
        constants.device_to_view_depth = factors.device_to_view_depth;
        constants.tan_half_fov = factors.tan_half_fov;

        const core::math::vec2 jitter =
            fsr2_jitter_pixels(inputs.jitter_ndc, inputs.render_width, inputs.render_height);
        constants.jitter = {jitter.x, jitter.y};
        // The velocity pass writes current minus previous UV; FSR 2 reads
        // the offset from the current position to the previous one.
        constants.motion_vector_scale = {-1.0f, -1.0f};
        constants.downscale_factor = {
            inputs.output_width > 0 ? static_cast<float>(render_width) / static_cast<float>(inputs.output_width) : 1.0f,
            inputs.output_height > 0 ? static_cast<float>(render_height) / static_cast<float>(inputs.output_height)
                                     : 1.0f};
        constants.pre_exposure = 1.0f;
        constants.previous_frame_pre_exposure = 1.0f;
        constants.view_space_to_meters_factor = 1.0f;
        constants.delta_time = std::clamp(inputs.delta_seconds, 0.0f, 1.0f);

        const auto phase_count =
            static_cast<float>(upscaler_jitter_phase_count(inputs.render_width, inputs.output_width));
        if (inputs.reset || history.jitter_phase_count == 0.0f)
        {
            history.jitter_phase_count = phase_count;
        }
        else if (phase_count > history.jitter_phase_count)
        {
            history.jitter_phase_count += 1.0f;
        }
        else if (phase_count < history.jitter_phase_count)
        {
            history.jitter_phase_count -= 1.0f;
        }
        constants.jitter_sequence_length = history.jitter_phase_count;

        history.frame_index = inputs.reset ? 0 : history.frame_index + 1;
        constants.frame_index = history.frame_index;

        constants.engine_exposure = inputs.engine_exposure ? 1u : 0u;
        return constants;
    }

    fsr2_spd_dispatch fsr2_spd_setup(uint32_t render_width, uint32_t render_height) noexcept
    {
        fsr2_spd_dispatch dispatch{};
        if (render_width == 0 || render_height == 0)
        {
            return dispatch;
        }
        // A rectangle at the origin: the first work group is at offset 0,
        // and the last covers the last texel.
        dispatch.groups_x = (render_width - 1) / 64 + 1;
        dispatch.groups_y = (render_height - 1) / 64 + 1;
        dispatch.constants.num_work_groups = dispatch.groups_x * dispatch.groups_y;
        const uint32_t longest = std::max(render_width, render_height);
        dispatch.constants.mips =
            static_cast<uint32_t>(std::min(std::floor(std::log2(static_cast<float>(longest))), 12.0f));
        dispatch.constants.work_group_offset = {0, 0};
        dispatch.constants.render_size = {render_width, render_height};
        return dispatch;
    }
} // namespace rendering_engine
