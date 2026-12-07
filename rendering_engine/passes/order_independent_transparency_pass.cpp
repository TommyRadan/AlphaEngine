// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/order_independent_transparency_pass.hpp>

#include <cstdint>
#include <initializer_list>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/passes/transient_pool.hpp>
#include <rendering_engine/view_resources.hpp>

namespace rendering_engine
{
    // What the pass keeps for one view: the target over its two transients
    // and the scene depth, and the composite's group over the transients.
    struct order_independent_transparency_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            release();
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        void release()
        {
            if (composite_group.valid())
            {
                device->destroy(composite_group);
                composite_group = {};
            }
            if (targets.valid())
            {
                device->destroy(targets);
                targets = {};
            }
            accumulation = {};
            optical_depth = {};
            depth = {};
        }

        gpu::device* device;
        gpu::render_target targets{};
        gpu::bind_group composite_group{};
        // The textures @ref targets and @ref composite_group were built over.
        gpu::texture accumulation{};
        gpu::texture optical_depth{};
        gpu::texture depth{};
    };

    order_independent_transparency_pass::order_independent_transparency_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;

        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_composite_shader = gpu::create_library_shader_module(
            gpu, "passes/order_independent_composite.hlsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        gpu::bind_group_layout_descriptor composite_layout{};
        composite_layout.entries.push_back({0, gpu::binding_kind::texture});
        composite_layout.entries.push_back({1, gpu::binding_kind::texture});
        m_composite_layout = gpu.create_bind_group_layout(composite_layout);

        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

        gpu::pipeline_descriptor descriptor{};
        descriptor.vertex_shader = m_vertex_shader;
        descriptor.fragment_shader = m_composite_shader;
        descriptor.vertex_buffers.push_back(vertex_layout);
        descriptor.depth.test_enabled = false;
        descriptor.depth.write_enabled = false;
        descriptor.depth.compare = gpu::compare_function::always;
        descriptor.rasterizer.cull = gpu::cull_mode::none;
        descriptor.rasterizer.front = gpu::front_face::counter_clockwise;
        descriptor.rasterizer.polygon = gpu::polygon_mode::fill;
        // The average colour over the scene, as straight alpha of one minus
        // the product of the transparencies.
        descriptor.blend = to_blend_state(blend_mode::normal);
        descriptor.bind_group_layouts.push_back(m_composite_layout);
        // The HDR scene colour, without its depth.
        descriptor.attachments = {gpu::attachment_formats::single_color(view_scene_color_format)};
        m_composite_pipeline = gpu.create_pipeline(descriptor);
    }

    order_independent_transparency_pass::~order_independent_transparency_pass()
    {
        auto& gpu = *m_device;
        if (m_composite_pipeline.valid())
        {
            gpu.destroy(m_composite_pipeline);
            m_composite_pipeline = {};
        }
        if (m_composite_layout.valid())
        {
            gpu.destroy(m_composite_layout);
            m_composite_layout = {};
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
            m_vertex_buffer = {};
        }
        for (gpu::shader_module* shader : {&m_composite_shader, &m_vertex_shader})
        {
            if (shader->valid())
            {
                gpu.destroy(*shader);
                *shader = {};
            }
        }
    }

    void order_independent_transparency_pass::prepare(const frame_context& ctx)
    {
        m_draws = false;
        m_source = nullptr;
        const scene_view_data* view = ctx.resources->find(frame_resources::scene_view);
        if (ctx.active_camera == nullptr || view == nullptr || view->order_independent == nullptr ||
            view->order_independent->order_independent_count() == 0 || !m_composite_pipeline.valid())
        {
            return;
        }
        const color_target scene = ctx.resources->get(frame_resources::scene_color);
        const gpu::texture scene_depth = ctx.resources->get(frame_resources::scene_depth);
        const transient_pool::entry* accumulation = ctx.transients->find(accumulation_transient);
        const transient_pool::entry* optical_depth = ctx.transients->find(optical_depth_transient);
        if (!scene.target.valid() || !scene_depth.valid() || accumulation == nullptr || optical_depth == nullptr ||
            !accumulation->texture.valid() || !optical_depth->texture.valid())
        {
            return;
        }

        auto& gpu = *m_device;
        view_state& state = ctx.view_state<view_state>(this, gpu);
        if (state.accumulation != accumulation->texture || state.optical_depth != optical_depth->texture ||
            state.depth != scene_depth || !state.targets.valid())
        {
            state.release();

            gpu::render_target_descriptor targets{};
            targets.color.push_back({order_independent_accumulation_format, accumulation->texture});
            targets.color.push_back({order_independent_optical_depth_format, optical_depth->texture});
            targets.width = accumulation->width;
            targets.height = accumulation->height;
            targets.with_depth = true;
            targets.depth.format = view_scene_depth_format;
            targets.depth.texture = scene_depth;
            state.targets = gpu.create_render_target(targets);

            auto texture_entry = [](uint32_t binding, gpu::texture texture)
            {
                gpu::binding_value value{};
                value.binding = binding;
                value.kind = gpu::binding_kind::texture;
                value.texture_value = texture;
                return value;
            };
            gpu::bind_group_descriptor group{};
            group.layout = m_composite_layout;
            group.entries.push_back(texture_entry(0, accumulation->texture));
            group.entries.push_back(texture_entry(1, optical_depth->texture));
            state.composite_group = gpu.create_bind_group(group);

            state.accumulation = accumulation->texture;
            state.optical_depth = optical_depth->texture;
            state.depth = scene_depth;
        }
        if (!state.targets.valid() || !state.composite_group.valid())
        {
            return;
        }

        m_source = view->order_independent;
        m_targets = state.targets;
        m_scene_target = scene.target;
        m_composite_group = state.composite_group;
        m_draws = true;
    }

    void order_independent_transparency_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draws)
        {
            return;
        }

        // The surfaces into the cleared targets, tested against the scene
        // depth, which is loaded and kept.
        gpu::render_pass_descriptor accumulate{};
        accumulate.target = m_targets;
        accumulate.color[0].load = gpu::load_op::clear;
        accumulate.color[0].clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
        accumulate.color[1].load = gpu::load_op::clear;
        accumulate.color[1].clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
        accumulate.use_depth = true;
        accumulate.depth.load = gpu::load_op::load;
        accumulate.depth.store = gpu::store_op::store;
        {
            auto pass_encoder = encoder.begin_render_pass(accumulate);
            m_source->draw_order_independent(*pass_encoder);
            pass_encoder->end();
        }

        // The composite over the scene colour, which is loaded; depth is
        // off, so the scene target's depth attachment is left alone.
        gpu::render_pass_descriptor composite{};
        composite.target = m_scene_target;
        composite.color[0].load = gpu::load_op::load;
        composite.use_depth = false;
        auto pass_encoder = encoder.begin_render_pass(composite);
        pass_encoder->set_pipeline(m_composite_pipeline);
        pass_encoder->set_bind_group(0, m_composite_group);
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }
} // namespace rendering_engine
