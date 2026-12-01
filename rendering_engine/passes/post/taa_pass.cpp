// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/taa_pass.hpp>

#include <array>
#include <string>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/passes/post/taa_resolve_math.hpp>

namespace
{
    // The resolve's params block (std140): {output size, 1 / output size},
    // {render size, 1 / render size}, {jitter (NDC), history feedback,
    // variance gamma}.
    struct taa_params
    {
        std::array<float, 4> output{};
        std::array<float, 4> render{};
        std::array<float, 4> resolve{};
    };
    constexpr size_t taa_ubo_size = sizeof(taa_params);

    // The history and the resolved scene colour share the HDR format.
    constexpr rendering_engine::gpu::texture_format history_format =
        rendering_engine::gpu::texture_format::rgba16_float;
} // namespace

namespace rendering_engine
{
    // What the pass keeps for one view: its history, the two-attachment
    // targets per history half (that half, then the output transient) and
    // the resolve bind group per half, against the inputs they were built
    // with.
    struct taa_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            destroy_bind_groups();
            destroy_targets();
            destroy_history();
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        // (Re)creates the history's two textures at @p width x @p height.
        void create_history(uint32_t width, uint32_t height)
        {
            for (gpu::texture& texture : history.textures)
            {
                gpu::texture_descriptor descriptor{};
                descriptor.dimension = gpu::texture_dimension::d2;
                descriptor.format = history_format;
                descriptor.width = width;
                descriptor.height = height;
                descriptor.mipmaps = false;
                descriptor.usage = gpu::texture_usage_default | gpu::texture_usage_render_attachment;
                // Linear and clamped: the Catmull-Rom fetch folds its inner
                // taps into bilinear ones, and taps past the edge repeat it.
                descriptor.min_filter = gpu::filter_mode::linear;
                descriptor.mag_filter = gpu::filter_mode::linear;
                descriptor.mipmap_filter = gpu::mipmap_mode::none;
                descriptor.address_u = gpu::address_mode::clamp_edge;
                descriptor.address_v = gpu::address_mode::clamp_edge;
                descriptor.address_w = gpu::address_mode::clamp_edge;
                texture = device->create_texture(descriptor);
            }
            history.width = width;
            history.height = height;
            history.write_index = 0;
        }

        void destroy_history()
        {
            for (gpu::texture& texture : history.textures)
            {
                if (texture.valid())
                {
                    device->destroy(texture);
                    texture = {};
                }
            }
        }

        // Rebuilds, for each history half, the two-attachment target the
        // resolve writes (that half, then the output transient @p output).
        void rebuild_targets(const transient_target& output)
        {
            destroy_targets();
            for (size_t index = 0; index < targets.size(); ++index)
            {
                gpu::render_target_descriptor descriptor{};
                descriptor.color.push_back({history_format, history.textures[index]});
                descriptor.color.push_back({history_format, output.texture()});
                descriptor.width = output.width();
                descriptor.height = output.height();
                descriptor.with_depth = false;
                targets[index] = device->create_render_target(descriptor);
            }
            bound_output = output.texture();
        }

        void destroy_targets()
        {
            for (gpu::render_target& target : targets)
            {
                if (target.valid())
                {
                    device->destroy(target);
                    target = {};
                }
            }
            bound_output = {};
        }

        void destroy_bind_groups()
        {
            for (gpu::bind_group& group : bind_groups)
            {
                if (group.valid())
                {
                    device->destroy(group);
                    group = {};
                }
            }
            bound_current = {};
            bound_velocity = {};
            bound_depth = {};
        }

        gpu::device* device;
        taa_view_history history{};

        // The two-attachment targets and bind groups per history half, and
        // the output texture the targets were built over.
        std::array<gpu::render_target, 2> targets{};
        std::array<gpu::bind_group, 2> bind_groups{};
        gpu::texture bound_output{};

        // The inputs the bind groups were built against.
        gpu::texture bound_current{};
        gpu::texture bound_velocity{};
        gpu::texture bound_depth{};
    };

    taa_pass::taa_pass(gpu::device& device, uint32_t width, uint32_t height) : temporal_upscaler(device)
    {
        auto& gpu = this->device();

        // Degenerate backbuffer (no settings, zero-sized window): leave the
        // pass disabled so the scene colour flows on unresolved.
        if (width == 0 || height == 0)
        {
            return;
        }

        m_vertex_shader =
            gpu::create_library_shader_module(gpu, "passes/fullscreen.vert.glsl", gpu::shader_stage::vertex);
        m_resolve_shader =
            gpu::create_library_shader_module(gpu, "passes/taa_resolve.frag.glsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        gpu::bind_group_layout_descriptor resolve_layout{};
        for (uint32_t binding = 0; binding < 4; ++binding)
        {
            resolve_layout.entries.push_back({binding, gpu::binding_kind::texture});
        }
        gpu::bind_group_layout_entry params_entry{4, gpu::binding_kind::uniform_buffer};
        params_entry.has_dynamic_offset = true;
        resolve_layout.entries.push_back(params_entry);
        m_resolve_layout = gpu.create_bind_group_layout(resolve_layout);

        // The history is per view, created at the view's output size the
        // first frame the view resolves.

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
        pipeline_descriptor.fragment_shader = m_resolve_shader;
        pipeline_descriptor.vertex_buffers.push_back(vertex_layout);
        pipeline_descriptor.depth = depth;
        pipeline_descriptor.blend = blend;
        pipeline_descriptor.rasterizer = rasterizer;
        pipeline_descriptor.bind_group_layouts.push_back(m_resolve_layout);
        // It writes the history half and the resolved scene colour, both
        // rgba16f, without depth.
        gpu::attachment_formats formats{};
        formats.color[0] = history_format;
        formats.color[1] = history_format;
        formats.color_count = 2;
        pipeline_descriptor.attachments = {formats};
        m_resolve_pipeline = gpu.create_pipeline(pipeline_descriptor);

        m_enabled = true;
    }

    taa_pass::~taa_pass()
    {
        auto& gpu = device();
        if (m_resolve_pipeline.valid())
        {
            gpu.destroy(m_resolve_pipeline);
        }
        if (m_resolve_layout.valid())
        {
            gpu.destroy(m_resolve_layout);
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
        }
        if (m_resolve_shader.valid())
        {
            gpu.destroy(m_resolve_shader);
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
        }
    }

    void taa_pass::rebuild_bind_groups(view_state& state,
                                       gpu::texture current_color,
                                       gpu::texture velocity,
                                       gpu::texture depth)
    {
        auto& gpu = device();
        // Safe mid-frame: the device defers the destroy until the command
        // buffer that may still reference the old groups has retired.
        state.destroy_bind_groups();
        for (size_t index = 0; index < state.bind_groups.size(); ++index)
        {
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_resolve_layout;
            // The half being written samples the other half as history.
            const std::array<gpu::texture, 4> textures = {
                current_color, state.history.textures[1 - index], velocity, depth};
            for (uint32_t binding = 0; binding < textures.size(); ++binding)
            {
                gpu::binding_value slot{};
                slot.binding = binding;
                slot.kind = gpu::binding_kind::texture;
                slot.texture_value = textures[binding];
                descriptor.entries.push_back(slot);
            }
            gpu::binding_value params_slot{};
            params_slot.binding = 4;
            params_slot.kind = gpu::binding_kind::uniform_buffer;
            params_slot.buffer_value = gpu.upload_buffer();
            params_slot.size = taa_ubo_size;
            descriptor.entries.push_back(params_slot);
            state.bind_groups[index] = gpu.create_bind_group(descriptor);
        }
        state.bound_current = current_color;
        state.bound_velocity = velocity;
        state.bound_depth = depth;
    }

    void taa_pass::declare_history(pass_io_builder& io) const
    {
        // The history is last frame's resolve, which this pass keeps to
        // itself rather than publishing.
        io.read_unordered("taa_history");
        io.write("taa_history");
    }

    bool taa_pass::prepare_upscale(const upscaler_frame& frame, const transient_target& output)
    {
        if (!m_enabled)
        {
            return false;
        }
        view_state& state = frame.context->view_state<view_state>(this, device());

        // The history follows the size of the image it accumulates: the
        // view's output.
        if (state.history.width != output.width() || state.history.height != output.height())
        {
            state.destroy_bind_groups();
            state.destroy_targets();
            state.destroy_history();
            state.create_history(output.width(), output.height());
        }
        if (output.texture() != state.bound_output || !state.targets[0].valid())
        {
            state.rebuild_targets(output);
        }
        if (frame.color != state.bound_current || frame.velocity != state.bound_velocity ||
            frame.depth != state.bound_depth || !state.bind_groups[0].valid())
        {
            rebuild_bind_groups(state, frame.color, frame.velocity, frame.depth);
        }
        const auto output_width = static_cast<float>(frame.output_width);
        const auto output_height = static_cast<float>(frame.output_height);
        const auto render_width = static_cast<float>(frame.render_width);
        const auto render_height = static_cast<float>(frame.render_height);
        taa_params params{};
        params.output = {output_width, output_height, 1.0f / output_width, 1.0f / output_height};
        params.render = {render_width, render_height, 1.0f / render_width, 1.0f / render_height};
        const float feedback = frame.reset ? 0.0f : frame.context->post.taa.feedback;
        params.resolve = {frame.jitter.x, frame.jitter.y, feedback, taa_variance_gamma};
        m_params_offset = gpu::upload(device(), &params, taa_ubo_size).dynamic_offset();

        // This frame's half holds a real frame once record() draws it: the
        // view's next frame reads it as history.
        m_view = &state;
        m_draw_index = state.history.write_index;
        state.history.write_index = 1u - state.history.write_index;
        return true;
    }

    void taa_pass::record_upscale(gpu::command_encoder& encoder, const upscaler_frame& /*frame*/)
    {
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_view->targets[m_draw_index];
        for (uint32_t i = 0; i < 2; ++i)
        {
            descriptor.color[i].load = gpu::load_op::clear;
            descriptor.color[i].store = gpu::store_op::store;
        }
        descriptor.use_depth = false;

        auto pass_encoder = encoder.begin_render_pass(descriptor);
        pass_encoder->set_pipeline(m_resolve_pipeline);
        pass_encoder->set_bind_group(0, m_view->bind_groups[m_draw_index], {&m_params_offset, 1});
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }
} // namespace rendering_engine
