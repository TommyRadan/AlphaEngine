// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/passes/post/frame_generator.hpp>

#include <algorithm>

#include <core/log.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/passes/resource_store.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    bool frame_generation_resets(const frame_generation_history& history,
                                 uint64_t frame_index,
                                 uint32_t width,
                                 uint32_t height,
                                 camera_proxy_handle camera,
                                 bool camera_cut) noexcept
    {
        return !history.valid || history.frame_index + 1 != frame_index || history.width != width ||
               history.height != height || history.camera != camera || camera_cut;
    }

    frame_generation_selection select_frame_generation(bool asked,
                                                       bool has_generator,
                                                       bool intermediate_present,
                                                       const std::string& generator_problem)
    {
        frame_generation_selection selection{};
        if (!asked)
        {
            return selection;
        }
        if (!has_generator)
        {
            selection.fallback_reason = "no frame generator is registered";
        }
        else if (!intermediate_present)
        {
            selection.fallback_reason = "the device presents once a frame";
        }
        else if (!generator_problem.empty())
        {
            selection.fallback_reason = generator_problem;
        }
        selection.runs = selection.fallback_reason.empty();
        return selection;
    }

    frame_generation_views frame_generation_views_of(size_t swapchain_views, bool first_is_whole) noexcept
    {
        if (swapchain_views == 0)
        {
            return frame_generation_views::none_on_swapchain;
        }
        if (swapchain_views > 1)
        {
            return frame_generation_views::several;
        }
        return first_is_whole ? frame_generation_views::whole : frame_generation_views::part;
    }

    const char* frame_generation_views_problem(frame_generation_views views) noexcept
    {
        switch (views)
        {
        case frame_generation_views::whole:
            return "";
        case frame_generation_views::none_on_swapchain:
            return "with no view on the swapchain";
        case frame_generation_views::several:
            return "with several views on the swapchain";
        case frame_generation_views::part:
            return "whose one view draws part of the swapchain";
        }
        return "";
    }

    frame_generator::frame_generator(gpu::device& device) : m_device(&device) {}

    frame_generator::~frame_generator()
    {
        release_output();
    }

    void frame_generator::declare_io(pass_io_builder& io) const
    {
        io.read(frame_resources::composition, gpu::resource_state::shader_read);
        io.read_optional(frame_resources::scene_depth, gpu::resource_state::shader_read);
        io.read_optional(frame_resources::velocity, gpu::resource_state::shader_read);
        // The generated image, which the renderer reads between the frame's
        // two walks of the UI stages, not a pass.
        io.write(frame_resources::generated_frame, gpu::resource_state::render_target);
        io.side_effects();
        declare_inputs(io);
    }

    void frame_generator::declare_inputs(pass_io_builder& /*io*/) const {}

    void frame_generator::release_output()
    {
        if (m_output.target.valid())
        {
            m_device->destroy(m_output.target);
        }
        if (m_output.texture.valid())
        {
            m_device->destroy(m_output.texture);
        }
        m_output = {};
        m_output_width = 0;
        m_output_height = 0;
    }

    bool frame_generator::follow_output(uint32_t width, uint32_t height)
    {
        if (m_output.target.valid() && m_output_width == width && m_output_height == height)
        {
            return true;
        }
        release_output();
        // A texture of the generator's own, written as storage by a compute
        // pass or drawn into, attached to a target the UI draws over, and
        // read back by --screenshot-generated.
        gpu::texture_descriptor texture{};
        texture.format = gpu::texture_format::rgba16_float;
        texture.width = width;
        texture.height = height;
        texture.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage | gpu::texture_usage_render_attachment |
                        gpu::texture_usage_copy_src;
        m_output.texture = m_device->create_texture(texture);
        if (!m_output.texture.valid())
        {
            LOG_ERR("frame generation: could not create a %ux%u output", width, height);
            return false;
        }
        m_device->set_debug_name(m_output.texture, "generated frame");
        gpu::render_target_descriptor target{};
        target.color = {{gpu::texture_format::rgba16_float, m_output.texture}};
        target.width = width;
        target.height = height;
        target.with_depth = false;
        m_output.target = m_device->create_render_target(target);
        if (!m_output.target.valid())
        {
            release_output();
            return false;
        }
        m_output_width = width;
        m_output_height = height;
        return true;
    }

    void frame_generator::prepare(const frame_context& ctx)
    {
        m_runs = false;
        m_generates = false;

        frame_generator_frame frame{};
        frame.color = ctx.resources->get(frame_resources::composition).texture;
        frame.depth = ctx.resources->get(frame_resources::scene_depth);
        frame.velocity = ctx.resources->get(frame_resources::velocity);
        frame.width = ctx.output_width;
        frame.height = ctx.output_height;
        frame.render_width = ctx.viewport_width;
        frame.render_height = ctx.viewport_height;
        frame.jitter = ctx.jitter;
        frame.context = &ctx;
        // The motion vectors hold this frame's motion on a frame the
        // renderer runs the generator on (frame_context::frame_generation).
        if (!ctx.frame_generation || !frame.color.valid() || !frame.depth.valid() || !frame.velocity.valid() ||
            ctx.active_camera == nullptr || frame.width == 0 || frame.height == 0 || frame.render_width == 0 ||
            frame.render_height == 0 || !follow_output(frame.width, frame.height))
        {
            // A frame it does not run on leaves a gap the next one resets at.
            m_history.valid = false;
            return;
        }
        frame.view = ctx.active_camera->view;
        frame.projection = ctx.active_camera->projection;
        frame.previous_view_projection = ctx.prev_view_projection;
        frame.reset = frame_generation_resets(
            m_history, ctx.frame_index, frame.width, frame.height, ctx.active_camera_handle, ctx.camera_cut);

        m_generates = prepare_generation(frame);
        m_runs = true;
        m_frame = frame;
        m_history = {true, ctx.frame_index, frame.width, frame.height, ctx.active_camera_handle};
        if (m_generates)
        {
            ctx.resources->publish(frame_resources::generated_frame, m_output);
        }
    }

    void frame_generator::record(gpu::command_encoder& encoder, const frame_context& ctx)
    {
        if (!m_runs)
        {
            return;
        }
        m_frame.context = &ctx;
        record_generation(encoder, m_frame, m_generates);
    }
} // namespace rendering_engine
