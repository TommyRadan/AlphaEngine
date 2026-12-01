// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/motion_blur_pass.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/passes/view_bind_group.hpp>

namespace
{
    // The blur is shaders/passes/motion_blur.frag.glsl, drawn over the
    // shared fullscreen triangle. std140 lays its params block out as two
    // vec4s: blur {shutter scale, max radius in pixels, tap count, noise
    // frame offset} and frame {width, height, 1/width, 1/height}.
    constexpr std::size_t params_ubo_size = 8 * sizeof(float);

    // Tap-count bounds; the shader clamps to the same range.
    constexpr int min_taps = 2;
    constexpr int max_taps = 32;

    // The interleaved-gradient-noise pattern's per-frame offset repeats
    // after this many frames, as in the volumetric fog march.
    constexpr uint64_t noise_frame_period = 64;
} // namespace

namespace rendering_engine
{
    // What the pass keeps for one view: its output target at the view's
    // output size, and the bind group over the view's inputs.
    struct motion_blur_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device), inputs(device) {}

        ~view_state() override
        {
            inputs.release();
            // The target owns its colour attachment, so destroying it
            // releases the texture too.
            if (target.valid())
            {
                device->destroy(target);
            }
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        // (Re)creates the target at @p width x @p height when it is missing
        // or another size: the replacement first, so the scene colour handle
        // the pass publishes changes and its consumers rebind. Releasing the
        // old one mid-frame is safe: the device retires it only once the
        // last command buffer that used it has finished.
        void follow(uint32_t width, uint32_t height)
        {
            if (target.valid() && width == target_width && height == target_height)
            {
                return;
            }
            const gpu::render_target old_target = target;
            // Same format as the scene colour it stands in for; no depth,
            // the post chain runs depth-disabled.
            gpu::render_target_descriptor descriptor{};
            descriptor.color = {{gpu::texture_format::rgba16_float}};
            descriptor.width = width;
            descriptor.height = height;
            descriptor.with_depth = false;
            target = device->create_render_target(descriptor);
            texture = device->render_target_color_texture(target);
            target_width = width;
            target_height = height;
            if (old_target.valid())
            {
                device->destroy(old_target);
            }
        }

        gpu::device* device;
        gpu::render_target target{};
        gpu::texture texture{};
        uint32_t target_width{0};
        uint32_t target_height{0};
        view_bind_group<2> inputs;
    };

    motion_blur_pass::motion_blur_pass(gpu::device& device, uint32_t width, uint32_t height) : m_device(&device)
    {
        auto& gpu = *m_device;

        // Degenerate backbuffer (no settings, zero-sized window): leave the
        // pass disabled so it never draws and the chain reads the scene
        // colour directly.
        if (width == 0 || height == 0)
        {
            return;
        }

        m_vertex_shader =
            gpu::create_library_shader_module(gpu, "passes/fullscreen.vert.glsl", gpu::shader_stage::vertex);
        m_fragment_shader =
            gpu::create_library_shader_module(gpu, "passes/motion_blur.frag.glsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        gpu::bind_group_layout_descriptor layout{};
        layout.entries.push_back({0, gpu::binding_kind::texture});
        layout.entries.push_back({1, gpu::binding_kind::texture});
        // The params block is uploaded every drawn frame (the noise offset
        // moves while temporal AA runs) and bound by offset.
        gpu::bind_group_layout_entry params_entry{2, gpu::binding_kind::uniform_buffer};
        params_entry.has_dynamic_offset = true;
        layout.entries.push_back(params_entry);
        m_layout = gpu.create_bind_group_layout(layout);

        // The output targets wait for prepare(): motion blur is off by
        // default, and a full-resolution target it never draws into is not
        // worth holding.

        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

        gpu::depth_state depth{};
        depth.test_enabled = false;
        depth.write_enabled = false;
        depth.compare = gpu::compare_function::always;

        gpu::blend_state blend{};
        blend.enabled = false;

        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        gpu::pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.vertex_shader = m_vertex_shader;
        pipeline_descriptor.fragment_shader = m_fragment_shader;
        pipeline_descriptor.vertex_buffers.push_back(vertex_layout);
        pipeline_descriptor.depth = depth;
        pipeline_descriptor.blend = blend;
        pipeline_descriptor.rasterizer = rasterizer;
        pipeline_descriptor.bind_group_layouts.push_back(m_layout);
        // It writes its own rgba16f target, without depth.
        pipeline_descriptor.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float)};
        m_pipeline = gpu.create_pipeline(pipeline_descriptor);

        // The bind group samples the scene colour and the motion vectors,
        // which are looked up in the frame's store; prepare() builds it on
        // the first drawn frame and rebuilds it whenever either changes.
        m_enabled = true;
    }

    motion_blur_pass::~motion_blur_pass()
    {
        auto& gpu = *m_device;

        if (m_pipeline.valid())
        {
            gpu.destroy(m_pipeline);
            m_pipeline = {};
        }
        if (m_layout.valid())
        {
            gpu.destroy(m_layout);
            m_layout = {};
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
            m_vertex_buffer = {};
        }
        if (m_fragment_shader.valid())
        {
            gpu.destroy(m_fragment_shader);
            m_fragment_shader = {};
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
            m_vertex_shader = {};
        }
    }

    gpu::bind_group motion_blur_pass::build_bind_group(gpu::texture scene_color, gpu::texture velocity)
    {
        auto& gpu = *m_device;

        gpu::bind_group_descriptor descriptor{};
        descriptor.layout = m_layout;

        gpu::binding_value color_slot{};
        color_slot.binding = 0;
        color_slot.kind = gpu::binding_kind::texture;
        color_slot.texture_value = scene_color;
        descriptor.entries.push_back(color_slot);

        gpu::binding_value velocity_slot{};
        velocity_slot.binding = 1;
        velocity_slot.kind = gpu::binding_kind::texture;
        velocity_slot.texture_value = velocity;
        descriptor.entries.push_back(velocity_slot);

        gpu::binding_value params_slot{};
        params_slot.binding = 2;
        params_slot.kind = gpu::binding_kind::uniform_buffer;
        params_slot.buffer_value = gpu.upload_buffer();
        params_slot.size = params_ubo_size;
        descriptor.entries.push_back(params_slot);

        return gpu.create_bind_group(descriptor);
    }

    void motion_blur_pass::upload_params(const frame_context& ctx)
    {
        auto& gpu = *m_device;
        const motion_blur_settings& settings = ctx.post.motion_blur;

        // The noise only moves while temporal AA is there to average it;
        // without it a moving pattern would crawl.
        const float noise_frame =
            ctx.post.taa.enabled ? static_cast<float>(ctx.frame_index % noise_frame_period) : 0.0f;
        const auto width = static_cast<float>(ctx.output_width);
        const auto height = static_cast<float>(ctx.output_height);
        const std::array<float, 8> params = {
            settings.intensity,
            settings.max_radius,
            static_cast<float>(std::clamp(settings.samples, min_taps, max_taps)),
            noise_frame,
            width,
            height,
            1.0f / width,
            1.0f / height,
        };
        m_params_offset = gpu::upload(gpu, params.data(), params_ubo_size).dynamic_offset();
    }

    void motion_blur_pass::prepare(const frame_context& ctx)
    {
        // A view's output target is allocated the first time motion blur
        // is on for it, so the default configuration never pays for it, and
        // follows the view's output size.
        const bool active = motion_blur_active(ctx.post.motion_blur);
        m_draws = false;
        if (!m_enabled || !active || ctx.output_width == 0 || ctx.output_height == 0)
        {
            return;
        }
        view_state& state = ctx.view_state<view_state>(this, *m_device);
        state.follow(ctx.output_width, ctx.output_height);

        // Without motion vectors there is nothing to blur along: publish
        // nothing, so the chain after this pass reads the scene colour.
        const color_target scene_color = ctx.resources->get(frame_resources::scene_color);
        const gpu::texture velocity = ctx.resources->get(frame_resources::velocity);
        m_draws = state.target.valid() && velocity.valid();
        if (!m_draws)
        {
            return;
        }

        // Inside the frame bracket, where the upload allocator hands out
        // this frame's slices.
        upload_params(ctx);

        // Bind the view's scene colour and motion vectors. Both handles
        // are stable until a resize recreates their targets, so compare
        // against what the view's group was built with and rebuild on
        // change — its first drawn frame included.
        if (!state.inputs.matches({scene_color.texture, velocity}))
        {
            state.inputs.reset(build_bind_group(scene_color.texture, velocity), {scene_color.texture, velocity});
        }
        m_target = state.target;
        m_bind_group = state.inputs.group;

        // The passes after this one work on the blurred copy.
        ctx.resources->publish(frame_resources::scene_color, color_target{state.target, state.texture});
    }

    void motion_blur_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draws)
        {
            return;
        }

        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        // The fullscreen triangle writes every pixel; clearing is strictly
        // redundant but cheap, as in the other fullscreen post passes.
        descriptor.color[0].load = gpu::load_op::clear;
        descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
        descriptor.use_depth = false;

        auto pass_encoder = encoder.begin_render_pass(descriptor);
        pass_encoder->set_pipeline(m_pipeline);
        pass_encoder->set_bind_group(0, m_bind_group, {&m_params_offset, 1});
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }
} // namespace rendering_engine
