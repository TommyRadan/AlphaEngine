// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/volumetric_clouds_pass.hpp>

#include <array>
#include <cstddef>
#include <cstring>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/lighting/atmosphere.hpp>
#include <rendering_engine/lighting/clouds.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/passes/transient_pool.hpp>
#include <rendering_engine/view_depth.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // std140 size of the temporal block: the reprojection matrix, then the
    // blend row.
    constexpr std::size_t temporal_floats = 16 + 4;

    // The noise frame repeats after this many frames, keeping the float the
    // shader adds exact.
    constexpr uint64_t noise_frame_period = 64;

    // The Earth's radius in metres, which the clouds curve with while no
    // atmosphere gives the planet's.
    constexpr float default_planet_radius = 6360000.0f;

    // The camera's view-projection with neither its translation nor its
    // jitter: the clouds' rays and their reprojection depend on its turn
    // alone.
    core::math::mat4 rotation_view_projection(const rendering_engine::camera_proxy& camera)
    {
        core::math::mat4 view = camera.view;
        view.data()[12] = 0.0f;
        view.data()[13] = 0.0f;
        view.data()[14] = 0.0f;
        return camera.projection * view;
    }

    gpu::binding_value texture_entry(uint32_t binding, gpu::texture texture)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::texture;
        value.texture_value = texture;
        return value;
    }
} // namespace

namespace rendering_engine
{
    // What the pass keeps for one view: a target over its march transient,
    // its two history textures with their targets and the groups over them,
    // and the previous frame's turn of the camera.
    struct volumetric_clouds_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            release_history();
            march.release(*device);
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        void release_groups()
        {
            for (gpu::bind_group* group :
                 {&temporal_groups[0], &temporal_groups[1], &composite_groups[0], &composite_groups[1]})
            {
                if (group->valid())
                {
                    device->destroy(*group);
                    *group = {};
                }
            }
        }

        void release_history()
        {
            release_groups();
            for (std::size_t i = 0; i < 2; ++i)
            {
                if (targets[i].valid())
                {
                    device->destroy(targets[i]);
                    targets[i] = {};
                }
                if (history[i].valid())
                {
                    device->destroy(history[i]);
                    history[i] = {};
                }
            }
            width = 0;
            height = 0;
            has_history = false;
        }

        gpu::device* device;
        transient_target march{};
        std::array<gpu::texture, 2> history{};
        std::array<gpu::render_target, 2> targets{};
        // temporal_groups[i] writes history[i] from the march and
        // history[1 - i]; composite_groups[i] draws history[i].
        std::array<gpu::bind_group, 2> temporal_groups{};
        std::array<gpu::bind_group, 2> composite_groups{};
        uint32_t width{0};
        uint32_t height{0};
        // The history written last, and whether it holds a frame.
        uint32_t current{0};
        bool has_history{false};
        core::math::mat4 previous_view_projection{};
    };

    volumetric_clouds_pass::volumetric_clouds_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;

        m_fullscreen_shader =
            gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_march_shader =
            gpu::create_library_shader_module(gpu, "passes/volumetric_clouds.hlsl", gpu::shader_stage::fragment);
        m_temporal_shader = gpu::create_library_shader_module(
            gpu, "passes/volumetric_clouds_temporal.hlsl", gpu::shader_stage::fragment);
        m_composite_vertex_shader = gpu::create_library_shader_module(
            gpu, "passes/volumetric_clouds_composite.hlsl", gpu::shader_stage::vertex);
        m_composite_fragment_shader = gpu::create_library_shader_module(
            gpu, "passes/volumetric_clouds_composite.hlsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        gpu::bind_group_layout_descriptor march_layout{};
        gpu::bind_group_layout_entry march_block{0, gpu::binding_kind::uniform_buffer};
        march_block.has_dynamic_offset = true;
        march_layout.entries.push_back(march_block);
        march_layout.entries.push_back({1, gpu::binding_kind::texture});
        march_layout.entries.push_back({2, gpu::binding_kind::texture});
        march_layout.entries.push_back({3, gpu::binding_kind::texture});
        gpu::bind_group_layout_entry march_air{4, gpu::binding_kind::texture};
        march_air.dimension = gpu::texture_dimension::d3;
        march_layout.entries.push_back(march_air);
        m_march_layout = gpu.create_bind_group_layout(march_layout);

        gpu::bind_group_layout_descriptor temporal_layout{};
        gpu::bind_group_layout_entry temporal_block{0, gpu::binding_kind::uniform_buffer};
        temporal_block.has_dynamic_offset = true;
        temporal_layout.entries.push_back(temporal_block);
        temporal_layout.entries.push_back({1, gpu::binding_kind::texture});
        temporal_layout.entries.push_back({2, gpu::binding_kind::texture});
        m_temporal_layout = gpu.create_bind_group_layout(temporal_layout);

        gpu::bind_group_layout_descriptor composite_layout{};
        composite_layout.entries.push_back({0, gpu::binding_kind::texture});
        m_composite_layout = gpu.create_bind_group_layout(composite_layout);

        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        // The march and the temporal stage overwrite their own targets.
        gpu::pipeline_descriptor march{};
        march.vertex_shader = m_fullscreen_shader;
        march.fragment_shader = m_march_shader;
        march.vertex_buffers.push_back(vertex_layout);
        march.depth.test_enabled = false;
        march.depth.write_enabled = false;
        march.blend.enabled = false;
        march.rasterizer = rasterizer;
        march.bind_group_layouts.push_back(m_march_layout);
        march.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float)};
        m_march_pipeline = gpu.create_pipeline(march);

        gpu::pipeline_descriptor temporal = march;
        temporal.fragment_shader = m_temporal_shader;
        temporal.bind_group_layouts = {m_temporal_layout};
        m_temporal_pipeline = gpu.create_pipeline(temporal);

        // The composite: dst = src.rgb + dst.rgb * src.a, the sky through
        // the clouds plus their light, alpha left as the scene left it;
        // tested at the far plane against the scene depth, never writing it.
        gpu::pipeline_descriptor composite{};
        composite.vertex_shader = m_composite_vertex_shader;
        composite.fragment_shader = m_composite_fragment_shader;
        composite.vertex_buffers.push_back(vertex_layout);
        composite.depth.test_enabled = true;
        composite.depth.write_enabled = false;
        composite.depth.compare = view_depth_compare_equal;
        composite.blend.enabled = true;
        composite.blend.src = gpu::blend_factor::one;
        composite.blend.dst = gpu::blend_factor::src_alpha;
        composite.blend.op = gpu::blend_op::add;
        composite.blend.write_mask = gpu::color_write_red | gpu::color_write_green | gpu::color_write_blue;
        composite.rasterizer = rasterizer;
        composite.bind_group_layouts.push_back(m_composite_layout);
        m_composite_pipeline = gpu.create_pipeline(composite);
    }

    volumetric_clouds_pass::~volumetric_clouds_pass()
    {
        auto& gpu = *m_device;
        const auto release = [&gpu](auto& handle)
        {
            if (handle.valid())
            {
                gpu.destroy(handle);
                handle = {};
            }
        };
        release(m_composite_pipeline);
        release(m_temporal_pipeline);
        release(m_march_pipeline);
        release(m_march_group);
        release(m_composite_layout);
        release(m_temporal_layout);
        release(m_march_layout);
        release(m_no_aerial_perspective);
        release(m_weather);
        release(m_detail_noise);
        release(m_shape_noise);
        release(m_vertex_buffer);
        release(m_composite_fragment_shader);
        release(m_composite_vertex_shader);
        release(m_temporal_shader);
        release(m_march_shader);
        release(m_fullscreen_shader);
    }

    void volumetric_clouds_pass::build_noise(core::job_pool* jobs)
    {
        auto& gpu = *m_device;

        // Sampled between texels and repeating on every axis: the noises tile.
        auto make = [&gpu](gpu::texture_dimension dimension, uint32_t size, uint32_t depth)
        {
            gpu::texture_descriptor descriptor{};
            descriptor.dimension = dimension;
            descriptor.format = gpu::texture_format::rgba8_unorm;
            descriptor.width = size;
            descriptor.height = size;
            descriptor.depth = depth;
            descriptor.min_filter = gpu::filter_mode::linear;
            descriptor.mag_filter = gpu::filter_mode::linear;
            descriptor.address_u = gpu::address_mode::repeat;
            descriptor.address_v = gpu::address_mode::repeat;
            descriptor.address_w = gpu::address_mode::repeat;
            return gpu.create_texture(descriptor);
        };

        const cloud_noise_volume shape = generate_cloud_shape_noise(shape_noise_size, jobs);
        m_shape_noise = make(gpu::texture_dimension::d3, shape_noise_size, shape_noise_size);
        gpu.write_texture_3d(m_shape_noise, shape.texels.data(), shape.texels.size());
        gpu.set_debug_name(m_shape_noise, "cloud shape noise");

        const cloud_noise_volume detail = generate_cloud_detail_noise(detail_noise_size, jobs);
        m_detail_noise = make(gpu::texture_dimension::d3, detail_noise_size, detail_noise_size);
        gpu.write_texture_3d(m_detail_noise, detail.texels.data(), detail.texels.size());
        gpu.set_debug_name(m_detail_noise, "cloud detail noise");

        const std::vector<uint8_t> weather = generate_cloud_weather(weather_size, jobs);
        m_weather = make(gpu::texture_dimension::d2, weather_size, 1);
        gpu.write_texture(m_weather, weather.data(), weather.size());
        gpu.set_debug_name(m_weather, "cloud weather");

        m_no_aerial_perspective = make(gpu::texture_dimension::d3, 1, 1);
        const std::array<uint8_t, 4> no_air{};
        gpu.write_texture_3d(m_no_aerial_perspective, no_air.data(), no_air.size());
        gpu.set_debug_name(m_no_aerial_perspective, "cloud no aerial perspective");
    }

    void volumetric_clouds_pass::bind_march(gpu::texture aerial_perspective)
    {
        const gpu::texture air = aerial_perspective.valid() ? aerial_perspective : m_no_aerial_perspective;
        if (m_march_group.valid() && air == m_bound_aerial_perspective)
        {
            return;
        }
        auto& gpu = *m_device;
        if (m_march_group.valid())
        {
            gpu.destroy(m_march_group);
        }
        gpu::bind_group_descriptor group{};
        group.layout = m_march_layout;
        gpu::binding_value block{};
        block.binding = 0;
        block.kind = gpu::binding_kind::uniform_buffer;
        block.buffer_value = gpu.upload_buffer();
        block.size = cloud_block_floats * sizeof(float);
        group.entries.push_back(block);
        group.entries.push_back(texture_entry(1, m_shape_noise));
        group.entries.push_back(texture_entry(2, m_detail_noise));
        group.entries.push_back(texture_entry(3, m_weather));
        group.entries.push_back(texture_entry(4, air));
        m_march_group = gpu.create_bind_group(group);
        m_bound_aerial_perspective = air;
    }

    void volumetric_clouds_pass::prepare(const frame_context& ctx)
    {
        const cloud_settings& clouds = ctx.clouds;
        m_draws = clouds.enabled && ctx.active_camera != nullptr && ctx.selected_lights != nullptr;
        if (!m_draws)
        {
            return;
        }

        auto& gpu = *m_device;
        if (!m_weather.valid())
        {
            build_noise(ctx.jobs);
        }
        const aerial_perspective_data* air = ctx.resources->find(frame_resources::aerial_perspective);
        bind_march(air != nullptr ? air->volume : gpu::texture{});

        view_state& state = ctx.view_state<view_state>(this, gpu);
        const bool march_changed = state.march.follow(gpu, *ctx.transients, march_transient);
        if (!state.march.target().valid())
        {
            m_draws = false;
            return;
        }

        // The history follows the march's size; a new one starts empty.
        if (march_changed || state.width != state.march.width() || state.height != state.march.height())
        {
            state.release_history();
            state.width = state.march.width();
            state.height = state.march.height();
            for (std::size_t i = 0; i < 2; ++i)
            {
                gpu::texture_descriptor descriptor{};
                descriptor.format = gpu::texture_format::rgba16_float;
                descriptor.width = state.width;
                descriptor.height = state.height;
                descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_render_attachment;
                descriptor.min_filter = gpu::filter_mode::linear;
                descriptor.mag_filter = gpu::filter_mode::linear;
                descriptor.address_u = gpu::address_mode::clamp_edge;
                descriptor.address_v = gpu::address_mode::clamp_edge;
                descriptor.address_w = gpu::address_mode::clamp_edge;
                state.history[i] = gpu.create_texture(descriptor);
                gpu.set_debug_name(state.history[i], "cloud history");

                gpu::render_target_descriptor target{};
                gpu::attachment_desc color{};
                color.format = gpu::texture_format::rgba16_float;
                color.texture = state.history[i];
                target.color.push_back(color);
                target.width = state.width;
                target.height = state.height;
                state.targets[i] = gpu.create_render_target(target);
            }
            for (std::size_t i = 0; i < 2; ++i)
            {
                gpu::bind_group_descriptor temporal{};
                temporal.layout = m_temporal_layout;
                gpu::binding_value block{};
                block.binding = 0;
                block.kind = gpu::binding_kind::uniform_buffer;
                block.buffer_value = gpu.upload_buffer();
                block.size = temporal_floats * sizeof(float);
                temporal.entries.push_back(block);
                temporal.entries.push_back(texture_entry(1, state.march.texture()));
                temporal.entries.push_back(texture_entry(2, state.history[1 - i]));
                state.temporal_groups[i] = gpu.create_bind_group(temporal);

                gpu::bind_group_descriptor composite{};
                composite.layout = m_composite_layout;
                composite.entries.push_back(texture_entry(0, state.history[i]));
                state.composite_groups[i] = gpu.create_bind_group(composite);
            }
        }

        // The march's block: the settings, the light reaching the clouds,
        // the planet, the camera and its turn.
        const camera_proxy& camera = *ctx.active_camera;
        const core::math::mat4 view_projection = rotation_view_projection(camera);
        const core::math::mat4 inverse_view_projection = core::math::inverse(view_projection);
        const float* eye = camera.world.data() + 12;
        const core::math::vec3 camera_position{eye[0], eye[1], eye[2]};
        float planet_radius = default_planet_radius;
        float ground_height = 0.0f;
        if (ctx.atmosphere.model != nullptr)
        {
            planet_radius = ctx.atmosphere.model->settings().planet_radius * 1000.0f;
            ground_height = ctx.atmosphere.model->settings().ground_height;
        }
        const cloud_lighting lighting = compute_cloud_lighting(clouds, ctx.atmosphere, *ctx.selected_lights);
        auto block = pack_cloud_block(clouds,
                                      lighting,
                                      planet_radius,
                                      ground_height,
                                      camera_position,
                                      ctx.cloud_offset,
                                      static_cast<float>(ctx.frame_index % noise_frame_period),
                                      inverse_view_projection,
                                      air != nullptr ? air->params : core::math::vec4{0.0f, 0.0f, 0.0f, 0.0f});
        // The layer is a pattern of the world: the march's offset, which
        // the camera's place in render space is added to, takes the render
        // origin as well.
        constexpr std::size_t march_offset_x = 12;
        block[march_offset_x] += static_cast<float>(ctx.render_origin.x);
        block[march_offset_x + 1] += static_cast<float>(ctx.render_origin.y);
        m_march_offset = gpu::upload(gpu, block.data(), block.size() * sizeof(float)).dynamic_offset();

        // The temporal block: this frame's view ray to its place in the
        // previous frame's image, and whether there is a previous frame to
        // read. Each view keeps its own history; it starts again on a new
        // view, a camera cut, or a frame whose view has no previous
        // projection to reproject against (a different camera won the
        // view, or the last frame had none).
        const bool has_history = state.has_history && !ctx.camera_cut && ctx.has_prev_view_projection;
        const core::math::mat4 reprojection = state.previous_view_projection * inverse_view_projection;
        std::array<float, temporal_floats> temporal{};
        std::memcpy(temporal.data(), reprojection.data(), sizeof(float) * 16);
        temporal[16] = history_weight;
        temporal[17] = has_history ? 1.0f : 0.0f;
        temporal[18] = 1.0f / static_cast<float>(state.width);
        temporal[19] = 1.0f / static_cast<float>(state.height);
        m_temporal_offset = gpu::upload(gpu, temporal.data(), temporal.size() * sizeof(float)).dynamic_offset();

        // This frame writes the history the last one read.
        const uint32_t next = 1 - state.current;
        state.current = next;
        state.has_history = true;
        state.previous_view_projection = view_projection;

        m_march_target = state.march.target();
        m_history_target = state.targets[next];
        m_temporal_group = state.temporal_groups[next];
        m_composite_group = state.composite_groups[next];
        m_scene_target = ctx.resources->get(frame_resources::scene_color).target;
    }

    void volumetric_clouds_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draws)
        {
            return;
        }

        // 1. March the layer at a quarter of the view's resolution.
        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_march_target;
            descriptor.color[0].load = gpu::load_op::dont_care;
            auto pass_encoder = encoder.begin_render_pass(descriptor);
            pass_encoder->set_pipeline(m_march_pipeline);
            pass_encoder->set_bind_group(0, m_march_group, {&m_march_offset, 1});
            pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
            pass_encoder->draw(3);
            pass_encoder->end();
        }

        // 2. Blend it into the view's history.
        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_history_target;
            descriptor.color[0].load = gpu::load_op::dont_care;
            auto pass_encoder = encoder.begin_render_pass(descriptor);
            pass_encoder->set_pipeline(m_temporal_pipeline);
            pass_encoder->set_bind_group(0, m_temporal_group, {&m_temporal_offset, 1});
            pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
            pass_encoder->draw(3);
            pass_encoder->end();
        }

        // 3. Blend the history over the sky, behind the scene.
        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_scene_target;
            descriptor.color[0].load = gpu::load_op::load;
            descriptor.use_depth = true;
            descriptor.depth.load = gpu::load_op::load;
            auto pass_encoder = encoder.begin_render_pass(descriptor);
            pass_encoder->set_pipeline(m_composite_pipeline);
            pass_encoder->set_bind_group(0, m_composite_group);
            pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
            pass_encoder->draw(3);
            pass_encoder->end();
        }
    }
} // namespace rendering_engine
