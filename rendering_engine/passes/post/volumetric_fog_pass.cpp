// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/volumetric_fog_pass.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <initializer_list>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/volumes/fluid_simulator.hpp>
#include <rendering_engine/volumes/packed_volumes.hpp>

namespace
{
    // The three stages are shaders/passes/volumetric_fog.hlsl (the
    // half-resolution march), volumetric_fog_upsample.hlsl (the
    // depth-aware upsample) and volumetric_fog_composite.hlsl (the
    // blend over the scene colour), all drawn over the shared fullscreen
    // triangle.

    // std140 layout of the VolumetricFog block the march and the upsample
    // share: vec4 medium (x density scale, 0 for no height fog, y
    // anisotropy, z max distance, w intensity) at 0, vec4 march (x step
    // count, y noise frame offset, z the volumes' count, w the steps
    // through a volume) at 16, mat4 inverseProjection at 32. 96 bytes, no
    // padding.
    constexpr std::size_t params_floats = 4 + 4 + 16;
    constexpr std::size_t params_ubo_size = params_floats * sizeof(float);

    // The step count's range, matching FOG_MAX_STEPS in the march shader.
    constexpr int min_steps = 1;
    constexpr int max_steps = 128;

    // |g| of the Henyey-Greenstein phase is kept below 1, where the lobe
    // degenerates into a delta.
    constexpr float max_anisotropy = 0.99f;

    // The interleaved-gradient-noise pattern repeats its per-frame offset
    // after this many frames, keeping the float the shader adds exact.
    constexpr uint64_t noise_frame_period = 64;

    // Packs the std140 VolumetricFog block: the settings clamped to what
    // the shaders handle, the noise frame offset, and the inverse
    // projection the upsample linearises depth with.
    std::array<float, params_floats> pack_params(const rendering_engine::volumetric_fog_settings& settings,
                                                 bool height_fog,
                                                 uint32_t volume_count,
                                                 float frame_offset,
                                                 const core::math::mat4& inverse_projection)
    {
        std::array<float, params_floats> params{};
        params[0] = height_fog ? settings.density_scale : 0.0f;
        params[1] = std::clamp(settings.anisotropy, -max_anisotropy, max_anisotropy);
        params[2] = settings.max_distance;
        params[3] = std::max(settings.intensity, 0.0f);
        params[4] = static_cast<float>(std::clamp(settings.steps, min_steps, max_steps));
        params[5] = frame_offset;
        params[6] = static_cast<float>(volume_count);
        params[7] = static_cast<float>(std::clamp(settings.volume_steps, min_steps, max_steps));
        std::memcpy(params.data() + 8, inverse_projection.data(), sizeof(core::math::mat4));
        return params;
    }
} // namespace

namespace rendering_engine
{
    // What the pass keeps for one view: targets over the view's march and
    // upsample transients, and the three bind groups over them and the
    // view's scene depth.
    struct volumetric_fog_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            // Bind groups first, then the targets and buffers they reference.
            release_bind_groups();
            upsample.release(*device);
            march.release(*device);
            if (volumes.valid())
            {
                device->destroy(volumes);
                volumes = {};
            }
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        // Releases the three bind groups and forgets the depth they were
        // built against, so the next drawn frame rebuilds them. Safe
        // mid-frame as well as between frames: the device defers each
        // destroy until the command buffer that may still reference the
        // group has retired.
        void release_bind_groups()
        {
            for (gpu::bind_group* group : {&composite_group, &upsample_group, &march_group})
            {
                if (group->valid())
                {
                    device->destroy(*group);
                    *group = {};
                }
            }
            bound_depth = {};
            bound_grids = {};
            bound_fluid = {};
        }

        gpu::device* device;
        transient_target march{};
        transient_target upsample{};
        gpu::bind_group march_group{};
        gpu::bind_group upsample_group{};
        gpu::bind_group composite_group{};
        // The scene depth and the volume grid buffer the groups were built against.
        gpu::texture bound_depth{};
        gpu::buffer bound_grids{};
        gpu::texture bound_fluid{};
        // The records of the volumes the view marches, max_view_volumes of
        // them, rewritten every drawn frame the view has volumes.
        gpu::buffer volumes{};
    };

    volumetric_fog_pass::volumetric_fog_pass(gpu::device& device,
                                             gpu::bind_group_layout frame_layout,
                                             uint32_t width,
                                             uint32_t height)
        : m_device(&device)
    {
        auto& gpu = *m_device;

        // Degenerate backbuffer (no settings, zero-sized window): leave the
        // pass disabled so the scene colour flows through untouched.
        if (width == 0 || height == 0)
        {
            return;
        }

        // -- Shaders --------------------------------------------------
        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_march_shader =
            gpu::create_library_shader_module(gpu, "passes/volumetric_fog.hlsl", gpu::shader_stage::fragment);
        m_upsample_shader =
            gpu::create_library_shader_module(gpu, "passes/volumetric_fog_upsample.hlsl", gpu::shader_stage::fragment);
        m_composite_shader =
            gpu::create_library_shader_module(gpu, "passes/volumetric_fog_composite.hlsl", gpu::shader_stage::fragment);

        // -- Fullscreen-triangle vertex buffer ------------------------
        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        // -- Layouts --------------------------------------------------
        // The march's slot 1 sits beside the scene's per-frame set, so its
        // bindings come from the shared table and stay unique across both
        // sets. The params follow the live settings, frame and camera, so
        // they are uploaded every drawn frame and bound by offset.
        gpu::bind_group_layout_entry march_params_entry{gpu::shader_bindings::volumetric_fog_params,
                                                        gpu::binding_kind::uniform_buffer};
        march_params_entry.has_dynamic_offset = true;
        gpu::bind_group_layout_descriptor march_layout{};
        march_layout.entries.push_back(march_params_entry);
        march_layout.entries.push_back({gpu::shader_bindings::volumetric_fog_depth, gpu::binding_kind::texture});
        march_layout.entries.push_back(
            {gpu::shader_bindings::volumetric_fog_volumes, gpu::binding_kind::storage_buffer});
        march_layout.entries.push_back(
            {gpu::shader_bindings::volumetric_fog_volume_grids, gpu::binding_kind::storage_buffer});
        gpu::bind_group_layout_entry fluid_entry{gpu::shader_bindings::volumetric_fog_fluid,
                                                 gpu::binding_kind::texture};
        fluid_entry.dimension = gpu::texture_dimension::d3;
        march_layout.entries.push_back(fluid_entry);
        m_march_layout = gpu.create_bind_group_layout(march_layout);

        // What the march's fluid slot binds while the view has no fluid.
        const std::array<uint16_t, 4> no_fluid{};
        gpu::texture_descriptor fluid_descriptor{};
        fluid_descriptor.dimension = gpu::texture_dimension::d3;
        fluid_descriptor.format = gpu::texture_format::rgba16_float;
        fluid_descriptor.width = 1;
        fluid_descriptor.height = 1;
        fluid_descriptor.depth = 1;
        m_no_fluid = gpu.create_texture(fluid_descriptor);
        if (m_no_fluid.valid())
        {
            gpu.write_texture(m_no_fluid, no_fluid.data(), sizeof(no_fluid));
        }

        // What the march's grid slot binds while no volume is drawn.
        const std::array<uint32_t, 4> no_grids{};
        gpu::buffer_descriptor grids_descriptor{};
        grids_descriptor.size = sizeof(no_grids);
        grids_descriptor.usage = gpu::buffer_usage_storage;
        grids_descriptor.hint = gpu::buffer_usage_hint::static_data;
        grids_descriptor.initial_data = no_grids.data();
        m_no_volume_grids = gpu.create_buffer(grids_descriptor);

        gpu::bind_group_layout_descriptor upsample_layout{};
        upsample_layout.entries.push_back({0, gpu::binding_kind::texture});
        upsample_layout.entries.push_back({1, gpu::binding_kind::texture});
        gpu::bind_group_layout_entry upsample_params_entry{2, gpu::binding_kind::uniform_buffer};
        upsample_params_entry.has_dynamic_offset = true;
        upsample_layout.entries.push_back(upsample_params_entry);
        m_upsample_layout = gpu.create_bind_group_layout(upsample_layout);

        gpu::bind_group_layout_descriptor composite_layout{};
        composite_layout.entries.push_back({0, gpu::binding_kind::texture});
        m_composite_layout = gpu.create_bind_group_layout(composite_layout);

        // -- Fixed-function state shared by the three stages -----------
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

        // The march and the upsample overwrite their own targets.
        gpu::blend_state opaque_blend{};
        opaque_blend.enabled = false;

        // The composite: dst = src.rgb + dst.rgb * src.a, i.e. the scene
        // attenuated by the fog's transmittance plus its in-scattered
        // light. Alpha is masked off so the scene target's alpha stays as
        // the scene pass left it.
        gpu::blend_state composite_blend{};
        composite_blend.enabled = true;
        composite_blend.src = gpu::blend_factor::one;
        composite_blend.dst = gpu::blend_factor::src_alpha;
        composite_blend.op = gpu::blend_op::add;
        composite_blend.write_mask = gpu::color_write_red | gpu::color_write_green | gpu::color_write_blue;

        auto make_pipeline = [&](gpu::shader_module fragment,
                                 const gpu::blend_state& blend,
                                 std::initializer_list<gpu::bind_group_layout> layouts)
        {
            gpu::pipeline_descriptor descriptor{};
            descriptor.vertex_shader = m_vertex_shader;
            descriptor.fragment_shader = fragment;
            descriptor.vertex_buffers.push_back(vertex_layout);
            descriptor.depth = depth;
            descriptor.blend = blend;
            descriptor.rasterizer = rasterizer;
            descriptor.bind_group_layouts.assign(layouts.begin(), layouts.end());
            // The march, the upsample and the composite all write an rgba16f
            // image without depth: the pass's own targets or the HDR scene
            // colour.
            descriptor.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float)};
            return gpu.create_pipeline(descriptor);
        };

        m_march_pipeline = make_pipeline(m_march_shader, opaque_blend, {frame_layout, m_march_layout});
        m_upsample_pipeline = make_pipeline(m_upsample_shader, opaque_blend, {m_upsample_layout});
        m_composite_pipeline = make_pipeline(m_composite_shader, composite_blend, {m_composite_layout});

        // -- Targets --------------------------------------------------
        // The march and upsample targets are the frame graph's transients
        // and the bind groups are built lazily by prepare(): they sample
        // those and the scene depth, and are rebuilt whenever a handle
        // changes.

        m_enabled = true;
    }

    volumetric_fog_pass::~volumetric_fog_pass()
    {
        auto& gpu = *m_device;

        // The views' bind groups and targets go with the views; then the
        // pipelines, layouts and shaders.
        if (m_composite_pipeline.valid())
        {
            gpu.destroy(m_composite_pipeline);
            m_composite_pipeline = {};
        }
        if (m_upsample_pipeline.valid())
        {
            gpu.destroy(m_upsample_pipeline);
            m_upsample_pipeline = {};
        }
        if (m_march_pipeline.valid())
        {
            gpu.destroy(m_march_pipeline);
            m_march_pipeline = {};
        }
        if (m_composite_layout.valid())
        {
            gpu.destroy(m_composite_layout);
            m_composite_layout = {};
        }
        if (m_upsample_layout.valid())
        {
            gpu.destroy(m_upsample_layout);
            m_upsample_layout = {};
        }
        if (m_march_layout.valid())
        {
            gpu.destroy(m_march_layout);
            m_march_layout = {};
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
            m_vertex_buffer = {};
        }
        if (m_no_volume_grids.valid())
        {
            gpu.destroy(m_no_volume_grids);
            m_no_volume_grids = {};
        }
        if (m_no_fluid.valid())
        {
            gpu.destroy(m_no_fluid);
            m_no_fluid = {};
        }
        if (m_composite_shader.valid())
        {
            gpu.destroy(m_composite_shader);
            m_composite_shader = {};
        }
        if (m_upsample_shader.valid())
        {
            gpu.destroy(m_upsample_shader);
            m_upsample_shader = {};
        }
        if (m_march_shader.valid())
        {
            gpu.destroy(m_march_shader);
            m_march_shader = {};
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
            m_vertex_shader = {};
        }
    }

    void volumetric_fog_pass::rebuild_bind_groups(view_state& state,
                                                  gpu::texture scene_depth,
                                                  gpu::buffer grids,
                                                  gpu::texture fluid)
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
        auto params_entry = [&gpu](uint32_t binding)
        {
            gpu::binding_value value{};
            value.binding = binding;
            value.kind = gpu::binding_kind::uniform_buffer;
            value.buffer_value = gpu.upload_buffer();
            value.size = params_ubo_size;
            return value;
        };

        gpu::bind_group_descriptor march_descriptor{};
        march_descriptor.layout = m_march_layout;
        march_descriptor.entries.push_back(params_entry(gpu::shader_bindings::volumetric_fog_params));
        march_descriptor.entries.push_back(texture_entry(gpu::shader_bindings::volumetric_fog_depth, scene_depth));
        auto storage_entry = [](uint32_t binding, gpu::buffer buffer_handle)
        {
            gpu::binding_value value{};
            value.binding = binding;
            value.kind = gpu::binding_kind::storage_buffer;
            value.buffer_value = buffer_handle;
            return value;
        };
        march_descriptor.entries.push_back(storage_entry(gpu::shader_bindings::volumetric_fog_volumes, state.volumes));
        march_descriptor.entries.push_back(storage_entry(gpu::shader_bindings::volumetric_fog_volume_grids, grids));
        march_descriptor.entries.push_back(texture_entry(gpu::shader_bindings::volumetric_fog_fluid, fluid));
        state.march_group = gpu.create_bind_group(march_descriptor);

        gpu::bind_group_descriptor upsample_descriptor{};
        upsample_descriptor.layout = m_upsample_layout;
        upsample_descriptor.entries.push_back(texture_entry(0, state.march.texture()));
        upsample_descriptor.entries.push_back(texture_entry(1, scene_depth));
        upsample_descriptor.entries.push_back(params_entry(2));
        state.upsample_group = gpu.create_bind_group(upsample_descriptor);

        gpu::bind_group_descriptor composite_descriptor{};
        composite_descriptor.layout = m_composite_layout;
        composite_descriptor.entries.push_back(texture_entry(0, state.upsample.texture()));
        state.composite_group = gpu.create_bind_group(composite_descriptor);

        state.bound_depth = scene_depth;
        state.bound_grids = grids;
        state.bound_fluid = fluid;
    }

    void volumetric_fog_pass::upload_params(const frame_context& ctx, bool height_fog, uint32_t volume_count)
    {
        auto& gpu = *m_device;

        // The noise only moves while temporal AA is there to average it;
        // without it a static dither reads better than one that crawls
        // every frame. The projection is the camera's own, unjittered: the
        // upsample only reads its depth rows, which the jitter leaves alone.
        const float frame_offset =
            ctx.post.taa.enabled ? static_cast<float>(ctx.frame_index % noise_frame_period) : 0.0f;
        const core::math::mat4 inverse_projection = core::math::inverse(ctx.active_camera->projection);
        const std::array<float, params_floats> params =
            pack_params(ctx.post.volumetric, height_fog, volume_count, frame_offset, inverse_projection);
        m_params_offset = gpu::upload(gpu, params.data(), params_ubo_size).dynamic_offset();
    }

    void volumetric_fog_pass::prepare(const frame_context& ctx)
    {
        const volumetric_fog_settings& settings = ctx.post.volumetric;

        // No camera, no scene pass to take the view from, no depth to march
        // toward, or no medium to march through: draw nothing, leaving the
        // scene colour exactly as the scene and skybox passes wrote it. The
        // media are the height fog, while the volumetric settings turn it
        // on (off by default) and it has a density, and the sparse volumes
        // in the view, whatever the settings say.
        const scene_view_data* view = ctx.resources->find(frame_resources::scene_view);
        const gpu::texture scene_depth = ctx.resources->get(frame_resources::scene_depth);
        m_draws = m_enabled && ctx.active_camera != nullptr && view != nullptr && scene_depth.valid();
        if (!m_draws)
        {
            return;
        }
        const bool height_fog = volumetric_fog_active(settings) && ctx.fog.height_density > 0.0f;
        m_volume_records.clear();
        const volume_data* volumes = ctx.resources->find(frame_resources::volumes);
        if (volumes != nullptr && volumes->drawn != nullptr && volumes->pack != nullptr && volumes->grids.valid())
        {
            const core::math::mat4& eye = ctx.active_camera->world;
            pack_view_volumes(*volumes->drawn,
                              *volumes->pack,
                              ctx.active_camera->frustum,
                              core::math::vec3{eye.data()[12], eye.data()[13], eye.data()[14]},
                              m_volume_records);
        }
        gpu::texture fluid = m_no_fluid;
        const fluid_data* fluids = ctx.resources->find(frame_resources::fluids);
        if (fluids != nullptr && fluids->entries != nullptr)
        {
            const core::math::mat4& eye = ctx.active_camera->world;
            const int chosen = append_view_fluid(*fluids->entries,
                                                 ctx.active_camera->frustum,
                                                 core::math::vec3{eye.data()[12], eye.data()[13], eye.data()[14]},
                                                 m_volume_records);
            if (chosen >= 0)
            {
                fluid = (*fluids->entries)[static_cast<std::size_t>(chosen)].scalars;
            }
        }
        if (!height_fog && m_volume_records.empty())
        {
            m_draws = false;
            return;
        }
        const gpu::buffer grids = volumes != nullptr && volumes->grids.valid() ? volumes->grids : m_no_volume_grids;
        m_frame_group = view->frame_group;
        m_frame_offsets = view->frame_offsets;
        m_target = ctx.resources->get(frame_resources::scene_color).target;

        // Follow the view's transients: a resize or a change to the list
        // hands the view new ones.
        view_state& state = ctx.view_state<view_state>(this, *m_device);
        if (!state.volumes.valid())
        {
            gpu::buffer_descriptor descriptor{};
            descriptor.size = max_view_volumes * sizeof(gpu_volume);
            descriptor.usage = gpu::buffer_usage_storage;
            descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            state.volumes = m_device->create_buffer(descriptor);
        }
        if (!m_volume_records.empty())
        {
            m_device->write_buffer(
                state.volumes, m_volume_records.data(), m_volume_records.size() * sizeof(gpu_volume));
        }
        const bool march_changed = state.march.follow(*m_device, *ctx.transients, march_transient);
        const bool upsample_changed = state.upsample.follow(*m_device, *ctx.transients, upsample_transient);
        if (!state.march.target().valid() || !state.upsample.target().valid())
        {
            m_draws = false;
            return;
        }

        upload_params(ctx, height_fog, static_cast<uint32_t>(m_volume_records.size()));

        // Rebind when the scene depth or a transient changes (a resize
        // recreates them) — the view's first drawn frame included.
        if (scene_depth != state.bound_depth || grids != state.bound_grids || fluid != state.bound_fluid ||
            march_changed || upsample_changed || !state.march_group.valid())
        {
            rebuild_bind_groups(state, scene_depth, grids, fluid);
        }
        m_march_target = state.march.target();
        m_upsample_target = state.upsample.target();
        m_march_bind_group = state.march_group;
        m_upsample_bind_group = state.upsample_group;
        m_composite_bind_group = state.composite_group;
    }

    void volumetric_fog_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draws)
        {
            return;
        }

        auto draw_fullscreen = [&](gpu::render_pass_encoder& pass_encoder)
        {
            pass_encoder.set_vertex_buffer(0, m_vertex_buffer, 0, 0);
            pass_encoder.draw(3);
        };

        // 1. March the medium at half resolution. The fullscreen triangle
        //    covers every texel; the clear (to no fog: nothing scattered,
        //    full transmittance) only keeps the target in a known state.
        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_march_target;
            descriptor.color[0].load = gpu::load_op::clear;
            descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
            descriptor.use_depth = false;

            auto pass_encoder = encoder.begin_render_pass(descriptor);
            pass_encoder->set_pipeline(m_march_pipeline);
            pass_encoder->set_bind_group(0, m_frame_group, m_frame_offsets);
            pass_encoder->set_bind_group(1, m_march_bind_group, {&m_params_offset, 1});
            draw_fullscreen(*pass_encoder);
            pass_encoder->end();
        }

        // 2. Depth-aware upsample to full resolution.
        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_upsample_target;
            descriptor.color[0].load = gpu::load_op::clear;
            descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
            descriptor.use_depth = false;

            auto pass_encoder = encoder.begin_render_pass(descriptor);
            pass_encoder->set_pipeline(m_upsample_pipeline);
            pass_encoder->set_bind_group(0, m_upsample_bind_group, {&m_params_offset, 1});
            draw_fullscreen(*pass_encoder);
            pass_encoder->end();
        }

        // 3. Blend over the scene colour. Loading (not clearing) keeps the
        //    scene the blend attenuates; depth is off, so the pass leaves
        //    the scene target's depth attachment alone.
        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_target;
            descriptor.color[0].load = gpu::load_op::load;
            descriptor.use_depth = false;

            auto pass_encoder = encoder.begin_render_pass(descriptor);
            pass_encoder->set_pipeline(m_composite_pipeline);
            pass_encoder->set_bind_group(0, m_composite_bind_group);
            draw_fullscreen(*pass_encoder);
            pass_encoder->end();
        }
    }
} // namespace rendering_engine
