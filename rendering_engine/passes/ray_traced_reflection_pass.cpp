// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/ray_traced_reflection_pass.hpp>

#include <algorithm>
#include <array>

#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/passes/projection_jitter.hpp>
#include <rendering_engine/passes/ray_traced_reflections.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/render_world.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // The kernels' workgroup side (numthreads(8, 8, 1)).
    constexpr uint32_t workgroup_side = 8;

    constexpr std::size_t trace_params_size = rendering_engine::ray_traced_reflection_param_floats * sizeof(float);
    constexpr std::size_t temporal_params_size =
        rendering_engine::ray_traced_reflection_temporal_floats * sizeof(float);

    // The trace, the history and the result: radiance in rgb, a share in a.
    constexpr gpu::texture_format radiance_format = gpu::texture_format::rgba16_float;
    // The history's view depth and frames.
    constexpr gpu::texture_format depth_format = gpu::texture_format::rg32_float;

    uint32_t groups(uint32_t texels)
    {
        return (texels + workgroup_side - 1) / workgroup_side;
    }

    gpu::bind_group_layout_entry
    entry_of(uint32_t binding, gpu::binding_kind kind, gpu::texture_format storage = radiance_format)
    {
        gpu::bind_group_layout_entry entry{binding, kind};
        entry.stages = gpu::shader_stages_compute;
        if (kind == gpu::binding_kind::storage_texture)
        {
            entry.storage_format = storage;
            entry.storage_access_mode = gpu::storage_access::write_only;
        }
        if (kind == gpu::binding_kind::uniform_buffer)
        {
            entry.has_dynamic_offset = true;
        }
        if (kind == gpu::binding_kind::texture)
        {
            // Every texture is read texel by texel, through no sampler.
            entry.own_sampler = false;
        }
        return entry;
    }

    gpu::binding_value texture_slot(uint32_t binding, gpu::texture texture)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::texture;
        value.texture_value = texture;
        return value;
    }

    gpu::binding_value storage_slot(uint32_t binding, gpu::texture texture)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::storage_texture;
        value.texture_value = texture;
        return value;
    }

    gpu::binding_value buffer_slot(uint32_t binding, gpu::buffer buffer)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::storage_buffer;
        value.buffer_value = buffer;
        return value;
    }

    gpu::binding_value params_slot(gpu::device& device, std::size_t size)
    {
        gpu::binding_value value{};
        value.binding = 0;
        value.kind = gpu::binding_kind::uniform_buffer;
        value.buffer_value = device.upload_buffer();
        value.size = size;
        return value;
    }

    gpu::shader_module compute_module(gpu::device& device, const char* path)
    {
        gpu::shader_module_descriptor descriptor{};
        descriptor.stage = gpu::shader_stage::compute;
        descriptor.code =
            gpu::compile_library_shader(path, gpu::shader_stage::compute, {}, device.shader_code_target());
        return device.create_shader_module(descriptor);
    }

    gpu::pipeline compute_pipeline(gpu::device& device, gpu::shader_module shader, gpu::bind_group_layout layout)
    {
        gpu::compute_pipeline_descriptor descriptor{};
        descriptor.compute_shader = shader;
        descriptor.bind_group_layouts.push_back(layout);
        return device.create_compute_pipeline(descriptor);
    }
} // namespace

namespace rendering_engine
{
    // What the pass keeps for one view: the trace, the two histories it
    // accumulates into in turn with their depths, the result, and the groups
    // over them and over what the pass was handed.
    struct ray_traced_reflection_pass::view_state final : pass_view_state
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
            const auto destroy_group = [this](gpu::bind_group& group)
            {
                if (group.valid())
                {
                    device->destroy(group);
                    group = {};
                }
            };
            const auto destroy_texture = [this](gpu::texture& texture)
            {
                if (texture.valid())
                {
                    device->destroy(texture);
                    texture = {};
                }
            };
            destroy_group(trace_group);
            for (gpu::bind_group& group : temporal_groups)
            {
                destroy_group(group);
            }
            for (gpu::bind_group& group : spatial_groups)
            {
                destroy_group(group);
            }
            destroy_texture(trace);
            destroy_texture(result);
            for (gpu::texture& texture : histories)
            {
                destroy_texture(texture);
            }
            for (gpu::texture& texture : history_depths)
            {
                destroy_texture(texture);
            }
            bound = {};
            width = 0;
            height = 0;
            history_valid = false;
        }

        // What the groups were built over.
        struct inputs
        {
            gpu::texture depth{};
            gpu::texture surface{};
            gpu::acceleration_structure scene{};
            gpu::buffer surfaces{};
            gpu::buffer normals{};
            gpu::buffer lights{};
            gpu::texture environment{};
            gpu::texture environment_specular{};

            bool operator==(const inputs&) const = default;
        };

        gpu::texture make(gpu::texture_format format, uint32_t view_width, uint32_t view_height, const char* name)
        {
            gpu::texture_descriptor descriptor{};
            descriptor.format = format;
            descriptor.width = view_width;
            descriptor.height = view_height;
            descriptor.min_filter = gpu::filter_mode::nearest;
            descriptor.mag_filter = gpu::filter_mode::nearest;
            descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
            const gpu::texture texture = device->create_texture(descriptor);
            if (texture.valid())
            {
                device->set_debug_name(texture, name);
            }
            return texture;
        }

        bool
        build(const ray_traced_reflection_pass& owner, const inputs& with, uint32_t view_width, uint32_t view_height)
        {
            release();
            trace = make(radiance_format, view_width, view_height, "ray-traced reflection trace");
            result = make(radiance_format, view_width, view_height, "ray-traced reflections");
            for (std::size_t i = 0; i < 2; ++i)
            {
                histories[i] = make(radiance_format, view_width, view_height, "ray-traced reflection history");
                history_depths[i] = make(depth_format, view_width, view_height, "ray-traced reflection depth");
            }
            if (!trace.valid() || !result.valid() || !histories[0].valid() || !histories[1].valid() ||
                !history_depths[0].valid() || !history_depths[1].valid())
            {
                LOG_ERR(
                    "ray-traced reflections: could not create the targets of a %ux%u view", view_width, view_height);
                release();
                return false;
            }

            gpu::bind_group_descriptor trace_descriptor{};
            trace_descriptor.layout = owner.m_trace_layout;
            trace_descriptor.entries.push_back(params_slot(*device, trace_params_size));
            trace_descriptor.entries.push_back(texture_slot(1, with.depth));
            trace_descriptor.entries.push_back(texture_slot(2, with.surface));
            gpu::binding_value scene_slot{};
            scene_slot.binding = 3;
            scene_slot.kind = gpu::binding_kind::acceleration_structure;
            scene_slot.acceleration_structure_value = with.scene;
            trace_descriptor.entries.push_back(scene_slot);
            trace_descriptor.entries.push_back(buffer_slot(4, with.surfaces));
            trace_descriptor.entries.push_back(buffer_slot(5, with.normals));
            trace_descriptor.entries.push_back(buffer_slot(6, with.lights));
            trace_descriptor.entries.push_back(storage_slot(7, trace));
            trace_descriptor.entries.push_back(texture_slot(8, with.environment));
            trace_descriptor.entries.push_back(texture_slot(9, with.environment_specular));
            trace_group = device->create_bind_group(trace_descriptor);

            // Group i writes history i from history 1 - i.
            for (std::size_t i = 0; i < 2; ++i)
            {
                gpu::bind_group_descriptor temporal{};
                temporal.layout = owner.m_temporal_layout;
                temporal.entries.push_back(params_slot(*device, temporal_params_size));
                temporal.entries.push_back(texture_slot(1, with.depth));
                temporal.entries.push_back(texture_slot(2, trace));
                temporal.entries.push_back(texture_slot(3, histories[1 - i]));
                temporal.entries.push_back(texture_slot(4, history_depths[1 - i]));
                temporal.entries.push_back(storage_slot(5, histories[i]));
                temporal.entries.push_back(storage_slot(6, history_depths[i]));
                temporal.entries.push_back(texture_slot(7, with.surface));
                temporal_groups[i] = device->create_bind_group(temporal);

                gpu::bind_group_descriptor spatial{};
                spatial.layout = owner.m_spatial_layout;
                spatial.entries.push_back(texture_slot(0, histories[i]));
                spatial.entries.push_back(texture_slot(1, history_depths[i]));
                spatial.entries.push_back(texture_slot(2, with.surface));
                spatial.entries.push_back(storage_slot(3, result));
                spatial_groups[i] = device->create_bind_group(spatial);
            }
            if (!trace_group.valid() || !temporal_groups[0].valid() || !temporal_groups[1].valid() ||
                !spatial_groups[0].valid() || !spatial_groups[1].valid())
            {
                release();
                return false;
            }
            bound = with;
            width = view_width;
            height = view_height;
            history_valid = false;
            return true;
        }

        gpu::device* device;
        gpu::texture trace{};
        gpu::texture result{};
        std::array<gpu::texture, 2> histories{};
        std::array<gpu::texture, 2> history_depths{};
        gpu::bind_group trace_group{};
        std::array<gpu::bind_group, 2> temporal_groups{};
        std::array<gpu::bind_group, 2> spatial_groups{};
        inputs bound{};
        uint32_t width{0};
        uint32_t height{0};
        // The history the next frame writes, and whether the other holds a
        // frame it may read.
        std::size_t current{0};
        bool history_valid{false};
        uint32_t frame{0};
    };

    ray_traced_reflection_pass::ray_traced_reflection_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;
        if (!plan_render_features(gpu).runs(render_feature::ray_traced_reflections))
        {
            LOG_INF("ray-traced reflections: the device has no ray queries; the pass never runs");
            return;
        }
        m_trace_shader = compute_module(gpu, "passes/ray_traced_reflections.hlsl");
        m_temporal_shader = compute_module(gpu, "passes/ray_traced_reflection_temporal.hlsl");
        m_spatial_shader = compute_module(gpu, "passes/ray_traced_reflection_spatial.hlsl");

        // The environment's irradiance cube, which a hit takes its ambient
        // from, and its prefiltered cube, which it takes what it reflects in
        // turn from, each filtered through a sampler of its own.
        gpu::bind_group_layout_entry environment_entry{8, gpu::binding_kind::texture};
        environment_entry.stages = gpu::shader_stages_compute;
        gpu::bind_group_layout_entry specular_entry{9, gpu::binding_kind::texture};
        specular_entry.stages = gpu::shader_stages_compute;
        gpu::texture_descriptor no_environment{};
        no_environment.dimension = gpu::texture_dimension::cube;
        no_environment.format = gpu::texture_format::rgba8_unorm;
        no_environment.width = 1;
        no_environment.height = 1;
        m_no_environment = gpu.create_texture(no_environment);
        if (m_no_environment.valid())
        {
            const std::array<uint8_t, 4> black{0, 0, 0, 0};
            for (const gpu::cube_face face : {gpu::cube_face::positive_x,
                                              gpu::cube_face::negative_x,
                                              gpu::cube_face::positive_y,
                                              gpu::cube_face::negative_y,
                                              gpu::cube_face::positive_z,
                                              gpu::cube_face::negative_z})
            {
                gpu.write_cube_face(m_no_environment, face, black.data(), black.size());
            }
            gpu.set_debug_name(m_no_environment, "ray-traced reflections no environment");
        }

        gpu::bind_group_layout_descriptor trace_layout{};
        trace_layout.entries = {entry_of(0, gpu::binding_kind::uniform_buffer),
                                entry_of(1, gpu::binding_kind::texture),
                                entry_of(2, gpu::binding_kind::texture),
                                entry_of(3, gpu::binding_kind::acceleration_structure),
                                entry_of(4, gpu::binding_kind::storage_buffer),
                                entry_of(5, gpu::binding_kind::storage_buffer),
                                entry_of(6, gpu::binding_kind::storage_buffer),
                                entry_of(7, gpu::binding_kind::storage_texture),
                                environment_entry,
                                specular_entry};
        m_trace_layout = gpu.create_bind_group_layout(trace_layout);

        gpu::bind_group_layout_descriptor temporal_layout{};
        temporal_layout.entries = {entry_of(0, gpu::binding_kind::uniform_buffer),
                                   entry_of(1, gpu::binding_kind::texture),
                                   entry_of(2, gpu::binding_kind::texture),
                                   entry_of(3, gpu::binding_kind::texture),
                                   entry_of(4, gpu::binding_kind::texture),
                                   entry_of(5, gpu::binding_kind::storage_texture),
                                   entry_of(6, gpu::binding_kind::storage_texture, depth_format),
                                   entry_of(7, gpu::binding_kind::texture)};
        m_temporal_layout = gpu.create_bind_group_layout(temporal_layout);

        gpu::bind_group_layout_descriptor spatial_layout{};
        spatial_layout.entries = {entry_of(0, gpu::binding_kind::texture),
                                  entry_of(1, gpu::binding_kind::texture),
                                  entry_of(2, gpu::binding_kind::texture),
                                  entry_of(3, gpu::binding_kind::storage_texture)};
        m_spatial_layout = gpu.create_bind_group_layout(spatial_layout);

        m_trace_pipeline = compute_pipeline(gpu, m_trace_shader, m_trace_layout);
        m_temporal_pipeline = compute_pipeline(gpu, m_temporal_shader, m_temporal_layout);
        m_spatial_pipeline = compute_pipeline(gpu, m_spatial_shader, m_spatial_layout);
        m_supported = m_trace_pipeline.valid() && m_temporal_pipeline.valid() && m_spatial_pipeline.valid() &&
                      m_no_environment.valid();
    }

    ray_traced_reflection_pass::~ray_traced_reflection_pass()
    {
        auto& gpu = *m_device;
        for (gpu::pipeline pipeline : {m_trace_pipeline, m_temporal_pipeline, m_spatial_pipeline})
        {
            if (pipeline.valid())
            {
                gpu.destroy(pipeline);
            }
        }
        for (gpu::bind_group_layout layout : {m_trace_layout, m_temporal_layout, m_spatial_layout})
        {
            if (layout.valid())
            {
                gpu.destroy(layout);
            }
        }
        for (gpu::shader_module shader : {m_trace_shader, m_temporal_shader, m_spatial_shader})
        {
            if (shader.valid())
            {
                gpu.destroy(shader);
            }
        }
        if (m_light_buffer.valid())
        {
            gpu.destroy(m_light_buffer);
        }
        if (m_no_environment.valid())
        {
            gpu.destroy(m_no_environment);
        }
    }

    void ray_traced_reflection_pass::prepare(const frame_context& ctx)
    {
        m_runs = false;
        const gpu::texture depth = ctx.resources->get(frame_resources::scene_depth);
        const gpu::texture surface = ctx.resources->get(frame_resources::surface);
        const ray_tracing_surface_data* surfaces = ctx.resources->find(frame_resources::ray_tracing_surfaces);
        const gpu::acceleration_structure scene = surfaces != nullptr ? surfaces->scene : gpu::acceleration_structure{};
        if (!m_supported || !scene.valid() || surfaces == nullptr || !surfaces->surfaces.valid() ||
            !surfaces->normals.valid() || ctx.active_camera == nullptr ||
            ctx.resources->find(frame_resources::depth_prepass) == nullptr || !depth.valid() || !surface.valid() ||
            ctx.viewport_width == 0 || ctx.viewport_height == 0)
        {
            return;
        }

        // The frame's lights, as the dynamic irradiance volumes light their
        // hits, written into a buffer of the pass's own.
        m_lights.clear();
        pack_traced_lights(ctx.lights, m_lights);
        if (m_lights.size() > max_ray_traced_reflection_lights)
        {
            m_lights.resize(max_ray_traced_reflection_lights);
        }
        const auto needed = static_cast<uint32_t>(std::max<std::size_t>(m_lights.size(), 1));
        if (needed > m_light_capacity)
        {
            if (m_light_buffer.valid())
            {
                m_device->destroy(m_light_buffer);
            }
            gpu::buffer_descriptor descriptor{};
            descriptor.size = static_cast<std::size_t>(needed) * sizeof(traced_light);
            descriptor.usage = gpu::buffer_usage_storage;
            descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            m_light_buffer = m_device->create_buffer(descriptor);
            m_light_capacity = m_light_buffer.valid() ? needed : 0;
        }
        if (!m_light_buffer.valid())
        {
            return;
        }
        if (!m_lights.empty())
        {
            m_device->write_buffer(m_light_buffer, m_lights.data(), m_lights.size() * sizeof(traced_light));
        }

        view_state& state = ctx.view_state<view_state>(this, *m_device);
        // A hit takes the world's environment as the lit materials take it,
        // its irradiance at the hit's normal, beside the ambient lights.
        const environment_probe* environment = ctx.world != nullptr ? ctx.world->environment() : nullptr;
        const gpu::texture irradiance = environment != nullptr ? environment->irradiance() : gpu::texture{};
        const gpu::texture specular = environment != nullptr ? environment->prefiltered() : gpu::texture{};
        const bool lit_by_environment = irradiance.valid() && specular.valid();
        const view_state::inputs with{depth,
                                      surface,
                                      scene,
                                      surfaces->surfaces,
                                      surfaces->normals,
                                      m_light_buffer,
                                      lit_by_environment ? irradiance : m_no_environment,
                                      lit_by_environment ? specular : m_no_environment};
        if ((!(with == state.bound) || state.width != ctx.viewport_width || state.height != ctx.viewport_height ||
             !state.trace_group.valid()) &&
            !state.build(*this, with, ctx.viewport_width, ctx.viewport_height))
        {
            return;
        }

        // The depth was rasterised through the jittered projection, which
        // the reconstruction inverts.
        const camera_proxy& camera = *ctx.active_camera;
        const core::math::mat4 projection = jitter_projection(camera.projection, ctx.jitter);
        const core::math::mat4 view_to_world = core::math::inverse(camera.view);
        ++state.frame;
        const auto trace = pack_ray_traced_reflection_params(core::math::inverse(projection),
                                                             view_to_world,
                                                             state.frame * 0x9e3779b9u,
                                                             static_cast<uint32_t>(m_lights.size()),
                                                             traced_ambient(ctx.lights),
                                                             lit_by_environment);
        m_trace_offset = gpu::upload(*m_device, trace.data(), trace_params_size).dynamic_offset();
        const bool history = state.history_valid && ctx.has_prev_view_projection && !ctx.camera_cut;
        const auto temporal = pack_ray_traced_reflection_temporal_params(
            core::math::inverse(projection * camera.view), ctx.prev_view_projection, camera.view, history);
        m_temporal_offset = gpu::upload(*m_device, temporal.data(), temporal_params_size).dynamic_offset();

        m_trace_group = state.trace_group;
        m_temporal_group = state.temporal_groups[state.current];
        m_spatial_group = state.spatial_groups[state.current];
        m_width = ctx.viewport_width;
        m_height = ctx.viewport_height;
        m_runs = true;
        ctx.resources->publish(frame_resources::ray_traced_reflections, state.result);
        ctx.resources->publish(frame_resources::ray_traced_reflection_depth, state.history_depths[state.current]);
        // The next frame reads what this one writes.
        state.current = 1 - state.current;
        state.history_valid = true;
    }

    void ray_traced_reflection_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_runs)
        {
            return;
        }
        // A compute pass each, so the device places the barrier between a
        // kernel's writes and the next one's reads.
        const auto dispatch = [&](gpu::pipeline pipeline, gpu::bind_group group, const uint32_t* offset)
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(pipeline);
            if (offset != nullptr)
            {
                pass->set_bind_group(0, group, {offset, 1});
            }
            else
            {
                pass->set_bind_group(0, group);
            }
            pass->dispatch(groups(m_width), groups(m_height), 1);
            pass->end();
        };
        dispatch(m_trace_pipeline, m_trace_group, &m_trace_offset);
        dispatch(m_temporal_pipeline, m_temporal_group, &m_temporal_offset);
        dispatch(m_spatial_pipeline, m_spatial_group, nullptr);
    }
} // namespace rendering_engine
