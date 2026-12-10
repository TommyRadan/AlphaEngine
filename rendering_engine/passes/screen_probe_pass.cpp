// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/passes/screen_probe_pass.hpp>

#include <array>

#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/global_distance_field_volume.hpp>
#include <rendering_engine/lighting/screen_probes.hpp>
#include <rendering_engine/lighting/surface_cache.hpp>
#include <rendering_engine/lighting/traced_lights.hpp>
#include <rendering_engine/passes/projection_jitter.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/render_world.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // The gather's workgroup side (numthreads(8, 8, 1)).
    constexpr uint32_t workgroup_side = 8;

    // A probe: its harmonics per channel and its depth, four float4s.
    constexpr std::size_t probe_size = 4 * 4 * sizeof(float);

    constexpr gpu::texture_format irradiance_format = gpu::texture_format::rgba16_float;

    // Where the trace through the field binds the levels and their instance
    // textures (shaders/passes/screen_probe_trace.hlsl, AE_SCREEN_PROBE_FIELD).
    constexpr uint32_t field_level_binding = 13;
    constexpr uint32_t field_instance_binding = 17;

    uint32_t groups(uint32_t texels)
    {
        return (texels + workgroup_side - 1) / workgroup_side;
    }

    gpu::bind_group_layout_entry entry_of(uint32_t binding, gpu::binding_kind kind)
    {
        gpu::bind_group_layout_entry entry{binding, kind};
        entry.stages = gpu::shader_stages_compute;
        if (kind == gpu::binding_kind::storage_texture)
        {
            entry.storage_format = irradiance_format;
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

    gpu::binding_value params_slot(gpu::device& device)
    {
        gpu::binding_value value{};
        value.binding = 0;
        value.kind = gpu::binding_kind::uniform_buffer;
        value.buffer_value = device.upload_buffer();
        value.size = sizeof(rendering_engine::gpu_screen_probe_params);
        return value;
    }

    gpu::shader_module compute_module(gpu::device& device, const char* path, const gpu::shader_defines& defines = {})
    {
        gpu::shader_module_descriptor descriptor{};
        descriptor.stage = gpu::shader_stage::compute;
        descriptor.code =
            gpu::compile_library_shader(path, gpu::shader_stage::compute, defines, device.shader_code_target());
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
    // What the pass keeps for one view: the probes of this frame and the
    // frame before, in turn, the gathered irradiance, and the groups over
    // them and over what the pass was handed.
    struct screen_probe_pass::view_state final : pass_view_state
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
            for (gpu::bind_group& group : trace_groups)
            {
                if (group.valid())
                {
                    device->destroy(group);
                    group = {};
                }
            }
            for (gpu::bind_group& group : gather_groups)
            {
                if (group.valid())
                {
                    device->destroy(group);
                    group = {};
                }
            }
            for (gpu::buffer& buffer : probes)
            {
                if (buffer.valid())
                {
                    device->destroy(buffer);
                    buffer = {};
                }
            }
            if (irradiance.valid())
            {
                device->destroy(irradiance);
                irradiance = {};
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
            gpu::buffer instances{};
            gpu::buffer cards{};
            gpu::texture cache_normal_depth{};
            gpu::texture cache_radiance{};
            gpu::texture environment{};
            // The global distance field's levels and instance textures,
            // traced in place of the scene while @c field is set.
            bool field{false};
            std::array<gpu::texture, global_distance_field_levels> field_levels{};
            std::array<gpu::texture, global_distance_field_levels> field_instances{};

            bool operator==(const inputs&) const = default;
        };

        bool build(const screen_probe_pass& owner, const inputs& with, uint32_t view_width, uint32_t view_height)
        {
            release();
            const screen_probe_grid grid = screen_probe_grid::of(view_width, view_height);
            for (gpu::buffer& buffer : probes)
            {
                gpu::buffer_descriptor descriptor{};
                descriptor.size = static_cast<std::size_t>(grid.count()) * probe_size;
                descriptor.usage = gpu::buffer_usage_storage;
                buffer = device->create_buffer(descriptor);
                if (buffer.valid())
                {
                    device->set_debug_name(buffer, "screen probes");
                }
            }
            gpu::texture_descriptor descriptor{};
            descriptor.format = irradiance_format;
            descriptor.width = view_width;
            descriptor.height = view_height;
            descriptor.min_filter = gpu::filter_mode::nearest;
            descriptor.mag_filter = gpu::filter_mode::nearest;
            descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
            irradiance = device->create_texture(descriptor);
            if (irradiance.valid())
            {
                device->set_debug_name(irradiance, "screen probe irradiance");
            }
            if (!probes[0].valid() || !probes[1].valid() || !irradiance.valid())
            {
                LOG_ERR("screen probes: could not create the probes of a %ux%u view", view_width, view_height);
                release();
                return false;
            }

            // Group i writes probes i from probes 1 - i, and the gather
            // reads probes i.
            for (std::size_t i = 0; i < 2; ++i)
            {
                gpu::bind_group_descriptor trace{};
                trace.layout = with.field ? owner.m_field_layout : owner.m_trace_layout;
                trace.entries.push_back(params_slot(*device));
                trace.entries.push_back(texture_slot(1, with.depth));
                trace.entries.push_back(texture_slot(2, with.surface));
                if (with.field)
                {
                    for (uint32_t level = 0; level < global_distance_field_levels; ++level)
                    {
                        trace.entries.push_back(texture_slot(field_level_binding + level, with.field_levels[level]));
                        trace.entries.push_back(
                            texture_slot(field_instance_binding + level, with.field_instances[level]));
                    }
                }
                else
                {
                    gpu::binding_value scene_slot{};
                    scene_slot.binding = 3;
                    scene_slot.kind = gpu::binding_kind::acceleration_structure;
                    scene_slot.acceleration_structure_value = with.scene;
                    trace.entries.push_back(scene_slot);
                    trace.entries.push_back(buffer_slot(4, with.surfaces));
                    trace.entries.push_back(buffer_slot(5, with.normals));
                }
                trace.entries.push_back(buffer_slot(6, with.instances));
                trace.entries.push_back(buffer_slot(7, with.cards));
                trace.entries.push_back(texture_slot(8, with.cache_normal_depth));
                trace.entries.push_back(texture_slot(9, with.cache_radiance));
                trace.entries.push_back(buffer_slot(10, probes[1 - i]));
                trace.entries.push_back(buffer_slot(11, probes[i]));
                trace.entries.push_back(texture_slot(12, with.environment));
                trace_groups[i] = device->create_bind_group(trace);

                gpu::bind_group_descriptor gather{};
                gather.layout = owner.m_gather_layout;
                gather.entries.push_back(params_slot(*device));
                gather.entries.push_back(texture_slot(1, with.depth));
                gather.entries.push_back(texture_slot(2, with.surface));
                gather.entries.push_back(buffer_slot(3, probes[i]));
                gather.entries.push_back(storage_slot(4, irradiance));
                gather_groups[i] = device->create_bind_group(gather);
            }
            if (!trace_groups[0].valid() || !trace_groups[1].valid() || !gather_groups[0].valid() ||
                !gather_groups[1].valid())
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
        std::array<gpu::buffer, 2> probes{};
        gpu::texture irradiance{};
        std::array<gpu::bind_group, 2> trace_groups{};
        std::array<gpu::bind_group, 2> gather_groups{};
        inputs bound{};
        uint32_t width{0};
        uint32_t height{0};
        // The probes the next frame writes, and whether the other holds a
        // frame it may read.
        std::size_t current{0};
        bool history_valid{false};
        uint64_t frame{0};
    };

    screen_probe_pass::screen_probe_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;
        const render_feature_plan plan = plan_render_features(gpu);
        if (!plan.runs(render_feature::surface_cache))
        {
            LOG_INF("screen probes: the device has no compute; the pass never runs");
            return;
        }
        // The trace through the scene where the device has ray queries; the
        // trace through the global distance field everywhere.
        if (plan.runs(render_feature::screen_probes))
        {
            m_trace_shader = compute_module(gpu, "passes/screen_probe_trace.hlsl");
        }
        m_field_shader = compute_module(gpu, "passes/screen_probe_trace.hlsl", {{"AE_SCREEN_PROBE_FIELD", "1"}});
        m_gather_shader = compute_module(gpu, "passes/screen_probe_gather.hlsl");

        // The environment's irradiance cube, filtered through a sampler of
        // its own, which a ray that hits nothing brings back.
        gpu::bind_group_layout_entry environment_entry{12, gpu::binding_kind::texture};
        environment_entry.stages = gpu::shader_stages_compute;
        environment_entry.dimension = gpu::texture_dimension::cube;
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
            gpu.set_debug_name(m_no_environment, "screen probes no environment");
        }

        gpu::bind_group_layout_descriptor trace_layout{};
        trace_layout.entries = {entry_of(0, gpu::binding_kind::uniform_buffer),
                                entry_of(1, gpu::binding_kind::texture),
                                entry_of(2, gpu::binding_kind::texture),
                                entry_of(3, gpu::binding_kind::acceleration_structure),
                                entry_of(4, gpu::binding_kind::storage_buffer),
                                entry_of(5, gpu::binding_kind::storage_buffer),
                                entry_of(6, gpu::binding_kind::storage_buffer),
                                entry_of(7, gpu::binding_kind::storage_buffer),
                                entry_of(8, gpu::binding_kind::texture),
                                entry_of(9, gpu::binding_kind::texture),
                                entry_of(10, gpu::binding_kind::storage_buffer),
                                entry_of(11, gpu::binding_kind::storage_buffer),
                                environment_entry};
        if (m_trace_shader.valid())
        {
            m_trace_layout = gpu.create_bind_group_layout(trace_layout);
        }

        // The trace through the field binds the levels and their instance
        // textures in place of the scene, its surfaces and normals.
        gpu::bind_group_layout_descriptor field_layout{};
        for (const gpu::bind_group_layout_entry& entry : trace_layout.entries)
        {
            if (entry.binding < 3 || entry.binding > 5)
            {
                field_layout.entries.push_back(entry);
            }
        }
        for (uint32_t level = 0; level < global_distance_field_levels; ++level)
        {
            for (const uint32_t binding : {field_level_binding + level, field_instance_binding + level})
            {
                gpu::bind_group_layout_entry entry = entry_of(binding, gpu::binding_kind::texture);
                entry.dimension = gpu::texture_dimension::d3;
                field_layout.entries.push_back(entry);
            }
        }
        m_field_layout = gpu.create_bind_group_layout(field_layout);

        gpu::bind_group_layout_descriptor gather_layout{};
        gather_layout.entries = {entry_of(0, gpu::binding_kind::uniform_buffer),
                                 entry_of(1, gpu::binding_kind::texture),
                                 entry_of(2, gpu::binding_kind::texture),
                                 entry_of(3, gpu::binding_kind::storage_buffer),
                                 entry_of(4, gpu::binding_kind::storage_texture)};
        m_gather_layout = gpu.create_bind_group_layout(gather_layout);

        if (m_trace_shader.valid())
        {
            m_trace_pipeline = compute_pipeline(gpu, m_trace_shader, m_trace_layout);
        }
        m_field_pipeline = compute_pipeline(gpu, m_field_shader, m_field_layout);
        m_gather_pipeline = compute_pipeline(gpu, m_gather_shader, m_gather_layout);
        m_supported = m_gather_pipeline.valid() && m_no_environment.valid();
    }

    screen_probe_pass::~screen_probe_pass()
    {
        auto& gpu = *m_device;
        for (gpu::pipeline pipeline : {m_trace_pipeline, m_field_pipeline, m_gather_pipeline})
        {
            if (pipeline.valid())
            {
                gpu.destroy(pipeline);
            }
        }
        for (gpu::bind_group_layout layout : {m_trace_layout, m_field_layout, m_gather_layout})
        {
            if (layout.valid())
            {
                gpu.destroy(layout);
            }
        }
        for (gpu::shader_module shader : {m_trace_shader, m_field_shader, m_gather_shader})
        {
            if (shader.valid())
            {
                gpu.destroy(shader);
            }
        }
        if (m_no_environment.valid())
        {
            gpu.destroy(m_no_environment);
        }
    }

    void screen_probe_pass::prepare(const frame_context& ctx)
    {
        m_runs = false;
        const gpu::texture depth = ctx.resources->get(frame_resources::scene_depth);
        const gpu::texture surface = ctx.resources->get(frame_resources::surface);
        const screen_probe_scene_data* traced = ctx.resources->find(frame_resources::screen_probe_scene);
        if (!m_supported || traced == nullptr || traced->cache == nullptr ||
            !traced->cache->instance_records().valid() || !traced->cache->card_records().valid() ||
            ctx.active_camera == nullptr || ctx.resources->find(frame_resources::depth_prepass) == nullptr ||
            !depth.valid() || !surface.valid() || ctx.viewport_width == 0 || ctx.viewport_height == 0)
        {
            return;
        }
        // The rays go through the scene where it is published with its
        // surfaces, else through the global distance field.
        const global_distance_field_data* field = ctx.resources->find(frame_resources::global_distance_field);
        const bool through_field = traced->field;
        if (through_field ? (field == nullptr || !m_field_pipeline.valid())
                          : (!m_trace_pipeline.valid() || !traced->scene.scene.valid() ||
                             !traced->scene.surfaces.valid() || !traced->scene.normals.valid()))
        {
            return;
        }

        view_state& state = ctx.view_state<view_state>(this, *m_device);
        // A ray that hits nothing takes the world's environment as the lit
        // materials take it, its irradiance along the ray, beside the
        // ambient lights.
        const environment_probe* environment = ctx.world != nullptr ? ctx.world->environment() : nullptr;
        const gpu::texture irradiance = environment != nullptr ? environment->irradiance() : gpu::texture{};
        view_state::inputs with{};
        with.depth = depth;
        with.surface = surface;
        with.instances = traced->cache->instance_records();
        with.cards = traced->cache->card_records();
        with.cache_normal_depth = traced->cache->atlas_texture(1);
        with.cache_radiance = traced->cache->radiance_texture();
        with.environment = irradiance.valid() ? irradiance : m_no_environment;
        with.field = through_field;
        if (through_field)
        {
            with.field_levels = field->levels;
            with.field_instances = field->instances;
        }
        else
        {
            with.scene = traced->scene.scene;
            with.surfaces = traced->scene.surfaces;
            with.normals = traced->scene.normals;
        }
        if ((!(with == state.bound) || state.width != ctx.viewport_width || state.height != ctx.viewport_height ||
             !state.trace_groups[0].valid()) &&
            !state.build(*this, with, ctx.viewport_width, ctx.viewport_height))
        {
            return;
        }

        // The depth was rasterised through the jittered projection, which
        // the reconstruction inverts.
        const camera_proxy& camera = *ctx.active_camera;
        const core::math::mat4 projection = jitter_projection(camera.projection, ctx.jitter);
        const screen_probe_grid grid = screen_probe_grid::of(ctx.viewport_width, ctx.viewport_height);
        const core::math::vec3 ambient = traced_ambient(ctx.lights);
        gpu_screen_probe_params params{};
        params.inverse_view_projection = core::math::inverse(projection * camera.view);
        params.view = camera.view;
        params.rotation = screen_probe_rotation(state.frame++);
        params.grid = {grid.columns, grid.rows, ctx.viewport_width, ctx.viewport_height};
        params.sky = {ambient.x, ambient.y, ambient.z, irradiance.valid() ? 1.0f : 0.0f};
        const bool history = state.history_valid && !ctx.camera_cut;
        params.history = {
            history ? 1.0f : 0.0f, static_cast<float>(traced->cache->instance_record_count()), 0.0f, 0.0f};
        if (through_field)
        {
            params.field = pack_global_distance_field_params(*field);
        }
        m_offset = gpu::upload(*m_device, &params, sizeof(params)).dynamic_offset();

        m_trace = through_field ? m_field_pipeline : m_trace_pipeline;
        m_trace_group = state.trace_groups[state.current];
        m_gather_group = state.gather_groups[state.current];
        m_columns = grid.columns;
        m_rows = grid.rows;
        m_width = ctx.viewport_width;
        m_height = ctx.viewport_height;
        m_runs = true;
        ctx.resources->publish(frame_resources::screen_probe_irradiance, state.irradiance);
        // The next frame reads what this one writes.
        state.current = 1 - state.current;
        state.history_valid = true;
    }

    void screen_probe_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_runs)
        {
            return;
        }
        // A compute pass each, so the device places the barrier between the
        // trace's writes and the gather's reads.
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(m_trace);
            pass->set_bind_group(0, m_trace_group, {&m_offset, 1});
            pass->dispatch(m_columns, m_rows, 1);
            pass->end();
        }
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(m_gather_pipeline);
            pass->set_bind_group(0, m_gather_group, {&m_offset, 1});
            pass->dispatch(groups(m_width), groups(m_height), 1);
            pass->end();
        }
    }
} // namespace rendering_engine
