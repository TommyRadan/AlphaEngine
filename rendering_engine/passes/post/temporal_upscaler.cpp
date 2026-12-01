// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/temporal_upscaler.hpp>

#include <algorithm>
#include <cmath>

#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine
{
    uint32_t scaled_extent(uint32_t output, float scale)
    {
        const float scaled = std::round(static_cast<float>(output) * scale);
        const auto extent = static_cast<uint32_t>(std::max(scaled, 1.0f));
        return std::min(extent, std::max(output, 1u));
    }

    float upsample_weight(const core::math::vec2& distance)
    {
        // exp(-2.29 d^2): a Gaussian close to a Blackman-Harris window of one
        // pixel's radius, the reconstruction filter temporal upscalers use.
        return std::exp(-2.29f * (distance.x * distance.x + distance.y * distance.y));
    }

    core::math::vec2 jittered_sample_uv(const core::math::vec2& texel,
                                        uint32_t render_width,
                                        uint32_t render_height,
                                        const core::math::vec2& jitter)
    {
        // The jitter moves every projected point by +jitter in NDC, so the
        // sample at a texel's centre saw the point -jitter from it; NDC y
        // runs up and UV v down.
        return {(texel.x + 0.5f) / static_cast<float>(render_width) - 0.5f * jitter.x,
                (texel.y + 0.5f) / static_cast<float>(render_height) + 0.5f * jitter.y};
    }

    temporal_upscaler::temporal_upscaler(gpu::device& device) : m_device(&device) {}

    temporal_upscaler::~temporal_upscaler()
    {
        m_output.release(*m_device);
    }

    void temporal_upscaler::declare_io(pass_io_builder& io) const
    {
        io.read(frame_resources::scene_color, gpu::resource_state::shader_read);
        io.read(frame_resources::velocity, gpu::resource_state::shader_read);
        io.read(frame_resources::scene_depth, gpu::resource_state::shader_read);
        // The eye adaptation auto exposure leaves behind, the previous
        // frame's, read at record time.
        io.read_unordered(frame_resources::exposure);
        // The upscaled scene colour, an rgba16f transient at the output
        // resolution under the scene colour's own name, so it lives until
        // the last pass that reads the scene colour.
        io.create(frame_resources::scene_color,
                  {gpu::texture_format::rgba16_float, 0, false, true},
                  gpu::resource_state::render_target);
        declare_history(io);
    }

    void temporal_upscaler::declare_history(pass_io_builder& /*io*/) const {}

    void temporal_upscaler::prepare(const frame_context& ctx)
    {
        m_draw = false;

        upscaler_frame frame{};
        frame.color = ctx.resources->get(frame_resources::scene_color).texture;
        frame.depth = ctx.resources->get(frame_resources::scene_depth);
        frame.velocity = ctx.resources->get(frame_resources::velocity);
        frame.exposure_scale = ctx.post.exposure;
        frame.jitter = ctx.jitter;
        frame.render_width = ctx.viewport_width;
        frame.render_height = ctx.viewport_height;
        frame.context = &ctx;
        m_output.follow(*m_device, *ctx.transients, frame_resources::scene_color.name);
        frame.output_width = m_output.width();
        frame.output_height = m_output.height();
        if (!frame.color.valid() || !frame.depth.valid() || !frame.velocity.valid() || !m_output.target().valid() ||
            frame.render_width == 0 || frame.render_height == 0)
        {
            return;
        }

        // What was accumulated belongs to the camera it was accumulated from,
        // to the frame before this one and to the output size: a frame with
        // no camera or another one, a camera cut, the first frame after the
        // pass did not run (temporal AA was off) and a resize all start over,
        // so nothing ghosts against a stale image.
        const bool follows_last_frame = m_last_frame.has_value() && *m_last_frame + 1 == ctx.frame_index;
        frame.reset = ctx.active_camera == nullptr || ctx.active_camera_handle != m_last_camera || ctx.camera_cut ||
                      !follows_last_frame || frame.output_width != m_last_output_width ||
                      frame.output_height != m_last_output_height;
        m_last_camera = ctx.active_camera != nullptr ? ctx.active_camera_handle : camera_proxy_handle{};
        m_last_frame = ctx.frame_index;
        m_last_output_width = frame.output_width;
        m_last_output_height = frame.output_height;

        if (!prepare_upscale(frame, m_output))
        {
            return;
        }
        ctx.resources->publish(frame_resources::scene_color, color_target{m_output.target(), m_output.texture()});
        m_frame = frame;
        m_draw = true;
    }

    void temporal_upscaler::record(gpu::command_encoder& encoder, const frame_context& ctx)
    {
        if (!m_draw)
        {
            return;
        }
        m_frame.exposure = ctx.resources->get(frame_resources::exposure);
        m_frame.context = &ctx;
        record_upscale(encoder, m_frame);
    }
} // namespace rendering_engine
