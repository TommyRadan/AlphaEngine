// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/subsurface_scattering_pass.hpp>

#include <array>
#include <initializer_list>
#include <span>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/materials/subsurface_profiles.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/post_settings.hpp>

namespace
{
    constexpr std::size_t profiles_ubo_size = sizeof(rendering_engine::subsurface_profiles::table_type);
    static_assert(profiles_ubo_size == 256 * 16, "the profile table is 256 vec4s");

    // Binding numbers of the blurs' group.
    constexpr uint32_t source_binding = 0;
    constexpr uint32_t scene_color_binding = 1;
    constexpr uint32_t scene_depth_binding = 2;
    constexpr uint32_t params_binding = 3;
    constexpr uint32_t profiles_binding = 4;
} // namespace

namespace rendering_engine
{
    subsurface_blur_params
    make_subsurface_blur_params(bool first, int taps, const core::math::mat4& projection, uint32_t height)
    {
        subsurface_blur_params params{};
        params.direction =
            core::math::vec4{first ? 1.0f : 0.0f, first ? 0.0f : 1.0f, first ? 1.0f : 0.0f, static_cast<float>(taps)};
        // A world unit at view depth 1 spans projection[1][1] in NDC, half
        // the image's height a unit of NDC.
        params.lens = core::math::vec4{projection.data()[5] * 0.5f * static_cast<float>(height), 0.0f, 0.0f, 0.0f};
        params.inverse_projection = core::math::inverse(projection);
        return params;
    }

    // What the pass keeps for one view: targets over its two transients
    // and the groups over them, the scene colour and its depth.
    struct subsurface_scattering_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            release_bind_groups();
            vertical.release(*device);
            horizontal.release(*device);
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        void release_bind_groups()
        {
            for (gpu::bind_group* group : {&composite_group, &vertical_group, &horizontal_group})
            {
                if (group->valid())
                {
                    device->destroy(*group);
                    *group = {};
                }
            }
            bound_color = {};
            bound_depth = {};
        }

        gpu::device* device;
        transient_target horizontal{};
        transient_target vertical{};
        gpu::bind_group horizontal_group{};
        gpu::bind_group vertical_group{};
        gpu::bind_group composite_group{};
        gpu::texture bound_color{};
        gpu::texture bound_depth{};
    };

    subsurface_scattering_pass::subsurface_scattering_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;

        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_blur_shader =
            gpu::create_library_shader_module(gpu, "passes/subsurface_blur.hlsl", gpu::shader_stage::fragment);
        m_composite_shader =
            gpu::create_library_shader_module(gpu, "passes/subsurface_composite.hlsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        gpu::bind_group_layout_descriptor blur_layout{};
        blur_layout.entries.push_back({source_binding, gpu::binding_kind::texture});
        blur_layout.entries.push_back({scene_color_binding, gpu::binding_kind::texture});
        blur_layout.entries.push_back({scene_depth_binding, gpu::binding_kind::texture});
        gpu::bind_group_layout_entry params_entry{params_binding, gpu::binding_kind::uniform_buffer};
        params_entry.has_dynamic_offset = true;
        blur_layout.entries.push_back(params_entry);
        gpu::bind_group_layout_entry profiles_entry{profiles_binding, gpu::binding_kind::uniform_buffer};
        profiles_entry.has_dynamic_offset = true;
        blur_layout.entries.push_back(profiles_entry);
        m_blur_layout = gpu.create_bind_group_layout(blur_layout);

        gpu::bind_group_layout_descriptor composite_layout{};
        composite_layout.entries.push_back({0, gpu::binding_kind::texture});
        m_composite_layout = gpu.create_bind_group_layout(composite_layout);

        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

        gpu::depth_state depth{};
        depth.test_enabled = false;
        depth.write_enabled = false;
        depth.compare = gpu::compare_function::always;

        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        gpu::blend_state opaque_blend{};
        opaque_blend.enabled = false;

        auto make_pipeline = [&](gpu::shader_module fragment, gpu::bind_group_layout layout)
        {
            gpu::pipeline_descriptor descriptor{};
            descriptor.vertex_shader = m_vertex_shader;
            descriptor.fragment_shader = fragment;
            descriptor.vertex_buffers.push_back(vertex_layout);
            descriptor.depth = depth;
            descriptor.blend = opaque_blend;
            descriptor.rasterizer = rasterizer;
            descriptor.bind_group_layouts.push_back(layout);
            // The blurs write their rgba16f transients, the composite the
            // HDR scene colour, all without depth.
            descriptor.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float)};
            return gpu.create_pipeline(descriptor);
        };
        m_blur_pipeline = make_pipeline(m_blur_shader, m_blur_layout);
        m_composite_pipeline = make_pipeline(m_composite_shader, m_composite_layout);
    }

    subsurface_scattering_pass::~subsurface_scattering_pass()
    {
        auto& gpu = *m_device;
        for (gpu::pipeline* pipeline : {&m_composite_pipeline, &m_blur_pipeline})
        {
            if (pipeline->valid())
            {
                gpu.destroy(*pipeline);
                *pipeline = {};
            }
        }
        for (gpu::bind_group_layout* layout : {&m_composite_layout, &m_blur_layout})
        {
            if (layout->valid())
            {
                gpu.destroy(*layout);
                *layout = {};
            }
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
            m_vertex_buffer = {};
        }
        for (gpu::shader_module* shader : {&m_composite_shader, &m_blur_shader, &m_vertex_shader})
        {
            if (shader->valid())
            {
                gpu.destroy(*shader);
                *shader = {};
            }
        }
    }

    void subsurface_scattering_pass::rebuild_bind_groups(view_state& state,
                                                         gpu::texture scene_color,
                                                         gpu::texture scene_depth)
    {
        auto& gpu = *m_device;
        state.release_bind_groups();

        auto texture_entry = [](uint32_t binding, gpu::texture texture_handle)
        {
            gpu::binding_value value{};
            value.binding = binding;
            value.kind = gpu::binding_kind::texture;
            value.texture_value = texture_handle;
            return value;
        };
        auto uniform_entry = [&gpu](uint32_t binding, std::size_t size)
        {
            gpu::binding_value value{};
            value.binding = binding;
            value.kind = gpu::binding_kind::uniform_buffer;
            value.buffer_value = gpu.upload_buffer();
            value.size = size;
            return value;
        };
        auto blur_group = [&](gpu::texture source)
        {
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_blur_layout;
            descriptor.entries.push_back(texture_entry(source_binding, source));
            descriptor.entries.push_back(texture_entry(scene_color_binding, scene_color));
            descriptor.entries.push_back(texture_entry(scene_depth_binding, scene_depth));
            descriptor.entries.push_back(uniform_entry(params_binding, sizeof(subsurface_blur_params)));
            descriptor.entries.push_back(uniform_entry(profiles_binding, profiles_ubo_size));
            return gpu.create_bind_group(descriptor);
        };

        // The first stage reads the scene colour as its source too.
        state.horizontal_group = blur_group(scene_color);
        state.vertical_group = blur_group(state.horizontal.texture());

        gpu::bind_group_descriptor composite_descriptor{};
        composite_descriptor.layout = m_composite_layout;
        composite_descriptor.entries.push_back(texture_entry(0, state.vertical.texture()));
        state.composite_group = gpu.create_bind_group(composite_descriptor);

        state.bound_color = scene_color;
        state.bound_depth = scene_depth;
    }

    void subsurface_scattering_pass::prepare(const frame_context& ctx)
    {
        const subsurface_scattering_settings& settings = ctx.post.subsurface;
        const color_target scene = ctx.resources->get(frame_resources::scene_color);
        const gpu::texture scene_depth = ctx.resources->get(frame_resources::scene_depth);
        // The scene pass told the materials the diffusion runs by the same
        // test (make_view_globals), so they split their light exactly when
        // this pass blurs it.
        m_draws = subsurface_diffusion_active(settings, ctx.subsurface_draws) && ctx.active_camera != nullptr &&
                  scene.texture.valid() && scene_depth.valid() && m_blur_pipeline.valid() &&
                  m_composite_pipeline.valid();
        if (!m_draws)
        {
            return;
        }

        view_state& state = ctx.view_state<view_state>(this, *m_device);
        const bool horizontal_changed = state.horizontal.follow(*m_device, *ctx.transients, horizontal_transient);
        const bool vertical_changed = state.vertical.follow(*m_device, *ctx.transients, vertical_transient);
        if (!state.horizontal.target().valid() || !state.vertical.target().valid())
        {
            m_draws = false;
            return;
        }
        if (scene.texture != state.bound_color || scene_depth != state.bound_depth || horizontal_changed ||
            vertical_changed || !state.horizontal_group.valid())
        {
            rebuild_bind_groups(state, scene.texture, scene_depth);
        }

        auto& gpu = *m_device;
        const int taps = subsurface_diffusion_taps(settings.quality);
        const core::math::mat4& projection = ctx.active_camera->projection;
        const subsurface_blur_params horizontal =
            make_subsurface_blur_params(true, taps, projection, ctx.viewport_height);
        const subsurface_blur_params vertical =
            make_subsurface_blur_params(false, taps, projection, ctx.viewport_height);
        const subsurface_profiles::table_type profiles = standard_subsurface_profiles().table();
        const uint32_t profiles_offset = gpu::upload(gpu, profiles.data(), profiles_ubo_size).dynamic_offset();
        m_horizontal_offsets = {gpu::upload(gpu, &horizontal, sizeof(horizontal)).dynamic_offset(), profiles_offset};
        m_vertical_offsets = {gpu::upload(gpu, &vertical, sizeof(vertical)).dynamic_offset(), profiles_offset};

        m_horizontal_target = state.horizontal.target();
        m_vertical_target = state.vertical.target();
        m_scene_target = scene.target;
        m_horizontal_group = state.horizontal_group;
        m_vertical_group = state.vertical_group;
        m_composite_group = state.composite_group;
    }

    void subsurface_scattering_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draws)
        {
            return;
        }

        auto draw_stage = [&](gpu::render_target target,
                              gpu::load_op load,
                              gpu::pipeline pipeline,
                              gpu::bind_group group,
                              std::span<const uint32_t> offsets)
        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = target;
            descriptor.color[0].load = load;
            descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
            descriptor.use_depth = false;
            auto pass_encoder = encoder.begin_render_pass(descriptor);
            pass_encoder->set_pipeline(pipeline);
            pass_encoder->set_bind_group(0, group, offsets);
            pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
            pass_encoder->draw(3);
            pass_encoder->end();
        };

        draw_stage(m_horizontal_target, gpu::load_op::clear, m_blur_pipeline, m_horizontal_group, m_horizontal_offsets);
        draw_stage(m_vertical_target, gpu::load_op::clear, m_blur_pipeline, m_vertical_group, m_vertical_offsets);
        // The composite loads the scene colour and overwrites only the
        // pixels a profile was drawn on; depth is off, so the scene
        // target's depth attachment is left alone.
        draw_stage(m_scene_target, gpu::load_op::load, m_composite_pipeline, m_composite_group, {});
    }
} // namespace rendering_engine
