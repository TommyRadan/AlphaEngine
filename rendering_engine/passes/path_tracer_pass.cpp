// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/path_tracer_pass.hpp>

#include <array>
#include <cstring>

#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/path_tracing_map_array.hpp>
#include <rendering_engine/lighting/ray_tracing_scene.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/view_resources.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // The kernel's parameter block (shaders/passes/path_trace.hlsl's Params).
    struct trace_params
    {
        core::math::mat4 inverse_view_projection{1.0f};
        uint32_t width{0};
        uint32_t height{0};
        uint32_t sample_base{0};
        uint32_t samples_per_frame{1};
        uint32_t seed{1};
        uint32_t bounces{0};
        uint32_t light_count{0};
        uint32_t node_count{0};
        std::array<float, 4> sky{};
        std::array<float, 4> ray{};
    };
    static_assert(sizeof(trace_params) == 128, "the parameters mirror the kernel's std140 block");

    constexpr std::size_t resolve_params_size = 4 * sizeof(uint32_t);

    // FNV-1a over raw bytes.
    void mix_bytes(uint64_t& hash, const void* data, std::size_t size) noexcept
    {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i)
        {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
    }

    gpu::bind_group_layout_entry compute_entry(uint32_t binding, gpu::binding_kind kind)
    {
        gpu::bind_group_layout_entry entry{binding, kind};
        entry.stages = gpu::shader_stages_compute;
        if (kind == gpu::binding_kind::uniform_buffer)
        {
            entry.has_dynamic_offset = true;
        }
        return entry;
    }

    gpu::binding_value buffer_slot(uint32_t binding, gpu::binding_kind kind, gpu::buffer buffer, std::size_t size = 0)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = kind;
        value.buffer_value = buffer;
        value.size = size;
        return value;
    }
} // namespace

namespace rendering_engine
{
    // What the tracer keeps for one view: its sum of paths per pixel, how
    // many paths a pixel holds, what the sum was traced of, and the groups
    // over it.
    struct path_tracer_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            release_groups();
            if (accumulation.valid())
            {
                device->destroy(accumulation);
            }
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        void release_groups()
        {
            for (gpu::bind_group* group : {&trace_group, &resolve_group})
            {
                if (group->valid())
                {
                    device->destroy(*group);
                    *group = {};
                }
            }
        }

        gpu::device* device;
        gpu::buffer accumulation{};
        uint32_t width{0};
        uint32_t height{0};
        uint32_t samples{0};
        uint64_t signature{0};
        gpu::bind_group trace_group{};
        gpu::bind_group resolve_group{};
        uint64_t bound_scene{0};
        gpu::buffer bound_lights{};
        gpu::texture bound_sky{};
        gpu::texture bound_maps{};
    };

    path_tracer_pass::path_tracer_pass(gpu::device& device,
                                       const render_world& world,
                                       const path_tracer_settings& settings,
                                       bool hardware)
        : m_device(&device), m_world(&world), m_settings(settings)
    {
        if (!plan_render_features(device).runs(render_feature::path_tracer))
        {
            return;
        }
        auto& gpu = *m_device;
        // The maps are read through the bindless tables, at their group,
        // with empty groups below it, or from the array they are resampled
        // into, on a device without the tables or when the settings ask.
        const bool bindless = plan_render_features(gpu).runs(render_feature::path_tracer_maps) &&
                              gpu.bindless_bind_group_layout().valid();
        if (bindless && !m_settings.map_array)
        {
            m_empty_layout = gpu.create_bind_group_layout({});
            m_maps = make_kernel(false, true, m_software_kernel);
            if (!m_maps)
            {
                m_software_kernel.release(gpu);
            }
        }
        if (!m_maps)
        {
            m_map_array = std::make_unique<path_tracing_map_array>(gpu);
            m_maps = m_map_array->supported() && make_kernel(false, true, m_software_kernel);
            if (m_maps)
            {
                LOG_INF("path tracer: the hits read their materials' maps from a texture array they are resampled "
                        "into");
            }
            else
            {
                m_software_kernel.release(gpu);
                m_map_array.reset();
                LOG_WRN("path tracer: no kernel that reads the materials' maps could be built; the hits read their "
                        "factors alone");
            }
        }
        if (!m_maps)
        {
            make_kernel(false, false, m_software_kernel);
        }

        m_resolve_vertex = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_resolve_fragment =
            gpu::create_library_shader_module(gpu, "passes/path_trace_resolve.hlsl", gpu::shader_stage::fragment);
        gpu::buffer_descriptor vertex_descriptor{};
        vertex_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vertex_descriptor.usage = gpu::buffer_usage_vertex;
        vertex_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vertex_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_resolve_vertices = gpu.create_buffer(vertex_descriptor);

        gpu::bind_group_layout_descriptor resolve_layout{};
        gpu::bind_group_layout_entry resolve_params{0, gpu::binding_kind::uniform_buffer};
        resolve_params.has_dynamic_offset = true;
        resolve_layout.entries.push_back(resolve_params);
        resolve_layout.entries.push_back({1, gpu::binding_kind::storage_buffer});
        m_resolve_layout = gpu.create_bind_group_layout(resolve_layout);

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
        gpu::pipeline_descriptor resolve_pipeline{};
        resolve_pipeline.vertex_shader = m_resolve_vertex;
        resolve_pipeline.fragment_shader = m_resolve_fragment;
        resolve_pipeline.vertex_buffers.push_back(vertex_layout);
        resolve_pipeline.depth = depth;
        resolve_pipeline.rasterizer = rasterizer;
        resolve_pipeline.bind_group_layouts.push_back(m_resolve_layout);
        resolve_pipeline.attachments = {gpu::attachment_formats::single_color(view_scene_color_format)};
        m_resolve_pipeline = gpu.create_pipeline(resolve_pipeline);

        m_supported = m_software_kernel.pipeline.valid() && m_resolve_pipeline.valid() && m_resolve_vertices.valid();

        // The hardware traversal reads its triangles' texture coordinates
        // from the scene, which keeps them only when made to.
        if (hardware && plan_render_features(gpu).runs(render_feature::path_tracer_hardware))
        {
            make_kernel(true, m_maps, m_hardware_kernel);
        }
        if (hardware && !m_hardware_kernel.pipeline.valid())
        {
            LOG_WRN("path tracer: the hardware traversal could not be built; the rays walk the software hierarchy");
        }
    }

    void path_tracer_pass::set_hardware_scene(const ray_tracing_scene* scene) noexcept
    {
        m_hardware = can_use_hardware() ? scene : nullptr;
    }

    void path_tracer_pass::kernel::release(gpu::device& device)
    {
        if (pipeline.valid())
        {
            device.destroy(pipeline);
        }
        if (layout.valid())
        {
            device.destroy(layout);
        }
        if (shader.valid())
        {
            device.destroy(shader);
        }
        *this = {};
    }

    bool path_tracer_pass::make_kernel(bool hardware, bool maps, kernel& out)
    {
        auto& gpu = *m_device;
        gpu::shader_defines defines;
        if (hardware)
        {
            defines.push_back({"PATH_TRACE_RAY_QUERY", "1"});
        }
        const bool array = maps && m_map_array != nullptr;
        if (maps)
        {
            defines.push_back({"PATH_TRACE_MAPS", "1"});
        }
        if (array)
        {
            defines.push_back({"PATH_TRACE_MAP_ARRAY", "1"});
        }
        gpu::shader_module_descriptor shader_descriptor{};
        shader_descriptor.stage = gpu::shader_stage::compute;
        shader_descriptor.code = gpu::compile_library_shader(
            "passes/path_trace.hlsl", gpu::shader_stage::compute, defines, gpu.shader_code_target());
        out.shader = gpu.create_shader_module(shader_descriptor);

        gpu::bind_group_layout_descriptor layout{};
        layout.entries.push_back(compute_entry(0, gpu::binding_kind::uniform_buffer));
        for (const uint32_t binding : {1u, 2u, 3u, 4u, 5u})
        {
            layout.entries.push_back(compute_entry(binding, gpu::binding_kind::storage_buffer));
        }
        gpu::bind_group_layout_entry sky = compute_entry(6, gpu::binding_kind::texture);
        sky.dimension = gpu::texture_dimension::cube;
        layout.entries.push_back(sky);
        if (hardware)
        {
            layout.entries.push_back(compute_entry(7, gpu::binding_kind::acceleration_structure));
        }
        if (maps)
        {
            layout.entries.push_back(compute_entry(8, gpu::binding_kind::storage_buffer));
        }
        if (array)
        {
            gpu::bind_group_layout_entry maps_entry = compute_entry(9, gpu::binding_kind::texture);
            maps_entry.dimension = gpu::texture_dimension::d2_array;
            layout.entries.push_back(maps_entry);
        }
        out.layout = gpu.create_bind_group_layout(layout);

        gpu::compute_pipeline_descriptor pipeline{};
        pipeline.compute_shader = out.shader;
        pipeline.bind_group_layouts.push_back(out.layout);
        if (maps && !array)
        {
            while (pipeline.bind_group_layouts.size() < gpu::bindless_group)
            {
                pipeline.bind_group_layouts.push_back(m_empty_layout);
            }
            pipeline.bind_group_layouts.push_back(gpu.bindless_bind_group_layout());
        }
        out.pipeline = gpu.create_compute_pipeline(pipeline);
        return out.pipeline.valid();
    }

    path_tracer_pass::~path_tracer_pass()
    {
        auto& gpu = *m_device;
        for (gpu::buffer* buffer : {&m_triangles,
                                    &m_nodes,
                                    &m_materials,
                                    &m_texcoords,
                                    &m_lights,
                                    &m_resolve_vertices,
                                    &m_instance_materials})
        {
            if (buffer->valid())
            {
                gpu.destroy(*buffer);
            }
        }
        m_software_kernel.release(gpu);
        m_hardware_kernel.release(gpu);
        if (m_resolve_pipeline.valid())
        {
            gpu.destroy(m_resolve_pipeline);
        }
        for (gpu::bind_group_layout* layout : {&m_resolve_layout, &m_empty_layout})
        {
            if (layout->valid())
            {
                gpu.destroy(*layout);
            }
        }
        for (gpu::shader_module* shader : {&m_resolve_vertex, &m_resolve_fragment})
        {
            if (shader->valid())
            {
                gpu.destroy(*shader);
            }
        }
    }

    path_tracing_map_resolver path_tracer_pass::map_resolver() const
    {
        path_tracing_map_resolver resolver{};
        if (m_map_array != nullptr)
        {
            path_tracing_map_array* array = m_map_array.get();
            const uint64_t frame = m_frame;
            resolver.texture = [array, frame](gpu::texture texture, const assets::texture_sampler& sampling)
            { return array->resolve(texture, sampling, frame); };
            resolver.sampler = [](gpu::texture, gpu::sampler, const assets::texture_sampler& sampling)
            { return path_tracing_wrap_word(sampling); };
            return resolver;
        }
        gpu::device* device = m_device;
        resolver.texture = [device](gpu::texture texture, const assets::texture_sampler&)
        { return device->texture_bindless_index(texture); };
        resolver.sampler = [device](gpu::texture texture, gpu::sampler sampler, const assets::texture_sampler&) {
            return sampler.valid() ? device->sampler_bindless_index(sampler)
                                   : device->texture_sampler_bindless_index(texture);
        };
        return resolver;
    }

    gpu::buffer path_tracer_pass::storage_buffer(const void* data, size_t size, const char* debug_name)
    {
        // A buffer of nothing still binds: one zeroed record in its place.
        static constexpr std::array<float, 32> empty{};
        gpu::buffer_descriptor descriptor{};
        descriptor.size = size > 0 ? size : sizeof(empty);
        descriptor.usage = gpu::buffer_usage_storage;
        descriptor.hint = gpu::buffer_usage_hint::static_data;
        descriptor.initial_data = size > 0 ? data : empty.data();
        const gpu::buffer buffer = m_device->create_buffer(descriptor);
        if (buffer.valid())
        {
            m_device->set_debug_name(buffer, debug_name);
        }
        return buffer;
    }

    void path_tracer_pass::replace(gpu::buffer& held, gpu::buffer next)
    {
        if (held.valid())
        {
            m_device->destroy(held);
        }
        held = next;
    }

    void path_tracer_pass::update_scene(bool build)
    {
        m_instances.clear();
        uint32_t skipped = 0;
        uint32_t untraced = 0;
        const path_tracing_map_resolver resolver = map_resolver();
        for (const mesh_proxy& proxy : m_world->meshes())
        {
            path_tracing_instance instance{};
            if (path_tracing_instance_of(proxy, instance, skipped, build, m_maps ? &resolver : nullptr))
            {
                m_instances.push_back(instance);
            }
            else if (uint32_t counted = 0; build && path_tracing_instance_of(proxy, instance, counted, false))
            {
                // One the hardware scene would hold whose geometry kept no
                // triangles: uploaded before the tracer ran.
                ++untraced;
            }
        }
        if (untraced != m_untraced)
        {
            if (untraced != 0)
            {
                LOG_WRN("path tracer: %u meshes kept no triangles for the software hierarchy and are left out of the "
                        "traced scene",
                        untraced);
            }
            m_untraced = untraced;
        }
        const uint64_t signature = path_tracing_signature(m_instances);
        if (m_scene_built && signature == m_scene_signature)
        {
            return;
        }
        if (skipped != 0 && skipped != m_skipped)
        {
            LOG_WRN("path tracer: %u skinned or morphed meshes are left out of the traced scene", skipped);
        }
        m_skipped = skipped;
        m_scene_signature = signature;
        m_scene_built = true;
        ++m_scene_version;
        if (!build)
        {
            return;
        }
        const path_tracing_scene_data scene = build_path_tracing_scene(m_instances);
        replace(m_triangles,
                storage_buffer(scene.triangles.data(),
                               scene.triangles.size() * sizeof(path_tracing_triangle),
                               "path tracer triangles"));
        replace(m_nodes,
                storage_buffer(
                    scene.nodes.data(), scene.nodes.size() * sizeof(path_tracing_node), "path tracer hierarchy"));
        replace(m_materials,
                storage_buffer(scene.materials.data(),
                               scene.materials.size() * sizeof(path_tracing_material_record),
                               "path tracer materials"));
        if (m_maps)
        {
            replace(m_texcoords,
                    storage_buffer(scene.texcoords.data(),
                                   scene.texcoords.size() * sizeof(path_tracing_texcoord),
                                   "path tracer texture coordinates"));
        }
        m_node_count = static_cast<uint32_t>(scene.nodes.size());
        LOG_DBG("path tracer: traced scene of %zu triangles in %zu nodes, %zu materials",
                scene.triangles.size(),
                scene.nodes.size(),
                scene.materials.size());
    }

    bool path_tracer_pass::update_instance_materials()
    {
        m_instance_records.clear();
        const path_tracing_map_resolver resolver = map_resolver();
        for (const material* m : m_hardware->instance_materials())
        {
            m_instance_records.push_back(pack_path_tracing_material(m, m_maps ? &resolver : nullptr));
        }
        uint64_t signature = 14695981039346656037ull;
        mix_bytes(
            signature, m_instance_records.data(), m_instance_records.size() * sizeof(path_tracing_material_record));
        const uint64_t count = m_instance_records.size();
        mix_bytes(signature, &count, sizeof(count));
        if (!m_instance_materials.valid() || signature != m_instance_signature)
        {
            replace(m_instance_materials,
                    storage_buffer(m_instance_records.data(),
                                   m_instance_records.size() * sizeof(path_tracing_material_record),
                                   "path tracer instance materials"));
            m_instance_signature = signature;
            ++m_scene_version;
        }
        return m_instance_materials.valid();
    }

    void path_tracer_pass::update_lights(const frame_context& ctx)
    {
        m_light_records.clear();
        pack_traced_lights(ctx.lights, m_light_records);
        uint64_t signature = 14695981039346656037ull;
        mix_bytes(signature, m_light_records.data(), m_light_records.size() * sizeof(traced_light));
        const uint64_t count = m_light_records.size();
        mix_bytes(signature, &count, sizeof(count));
        if (m_lights.valid() && signature == m_light_signature)
        {
            return;
        }
        replace(m_lights,
                storage_buffer(
                    m_light_records.data(), m_light_records.size() * sizeof(traced_light), "path tracer lights"));
        m_light_signature = signature;
        m_light_count = static_cast<uint32_t>(m_light_records.size());
    }

    void path_tracer_pass::prepare(const frame_context& ctx)
    {
        m_runs = false;
        m_trace = false;
        m_restart = false;
        m_state = nullptr;
        const color_target* scene_color = ctx.resources->find(frame_resources::scene_color);
        if (!m_supported || ctx.active_camera == nullptr || scene_color == nullptr || !scene_color->target.valid() ||
            ctx.viewport_width == 0 || ctx.viewport_height == 0)
        {
            return;
        }
        auto& gpu = *m_device;
        // The hardware scene is built at the head of the frame; without its
        // top level this frame (nothing traceable yet) the tracer waits.
        const bool hardware = m_hardware != nullptr;
        m_frame = ctx.frame_index;
        update_scene(!hardware);
        update_lights(ctx);
        if (hardware)
        {
            if (!m_hardware->top_level().valid() || !m_hardware->surfaces().valid() || !m_hardware->normals().valid() ||
                (m_maps && !m_hardware->texcoords().valid()) || !update_instance_materials())
            {
                return;
            }
        }
        else if (!m_triangles.valid() || !m_nodes.valid() || !m_materials.valid() || (m_maps && !m_texcoords.valid()))
        {
            return;
        }
        // The array grows to the layers the records just named.
        if (m_map_array != nullptr)
        {
            m_map_array->update(m_frame);
            if (!m_map_array->texture().valid())
            {
                return;
            }
        }
        if (!m_lights.valid())
        {
            return;
        }

        const environment_probe* environment = m_world->environment();
        const gpu::texture skybox = environment != nullptr ? environment->skybox() : gpu::texture{};
        const gpu::texture sky = skybox.valid() ? skybox : gpu.placeholder_texture(gpu::texture_dimension::cube);
        const gpu::texture map_array = m_map_array != nullptr ? m_map_array->texture() : gpu::texture{};
        const core::math::vec3 ambient = traced_ambient(ctx.lights);

        trace_params params{};
        params.inverse_view_projection = core::math::inverse(ctx.active_camera->projection * ctx.active_camera->view);
        params.width = ctx.viewport_width;
        params.height = ctx.viewport_height;
        params.samples_per_frame = std::max(m_settings.samples_per_frame, 1u);
        params.seed = m_settings.seed;
        params.bounces = m_settings.bounces;
        params.light_count = m_light_count;
        params.node_count = m_node_count;
        params.sky = {ambient.x, ambient.y, ambient.z, skybox.valid() ? 1.0f : 0.0f};
        params.ray = {m_settings.ray_bias, 0.0f, 0.0f, 0.0f};

        // Everything the image depends on: when it moves, the sum restarts.
        uint64_t signature = 14695981039346656037ull;
        mix_bytes(signature, &m_scene_signature, sizeof(m_scene_signature));
        mix_bytes(signature, &m_light_signature, sizeof(m_light_signature));
        mix_bytes(signature, &params.inverse_view_projection, sizeof(params.inverse_view_projection));
        mix_bytes(signature, &params.sky, sizeof(params.sky));
        mix_bytes(signature, &sky, sizeof(sky));

        view_state& state = ctx.view_state<view_state>(this, gpu);
        if (state.width != ctx.viewport_width || state.height != ctx.viewport_height || !state.accumulation.valid())
        {
            state.release_groups();
            if (state.accumulation.valid())
            {
                gpu.destroy(state.accumulation);
            }
            gpu::buffer_descriptor descriptor{};
            descriptor.size = static_cast<size_t>(ctx.viewport_width) * ctx.viewport_height * 4 * sizeof(float);
            descriptor.usage = gpu::buffer_usage_storage;
            descriptor.hint = gpu::buffer_usage_hint::static_data;
            state.accumulation = gpu.create_buffer(descriptor);
            state.width = ctx.viewport_width;
            state.height = ctx.viewport_height;
            state.signature = signature ^ 1u;
            if (!state.accumulation.valid())
            {
                LOG_ERR(
                    "path tracer: could not create the sum of a %ux%u view", ctx.viewport_width, ctx.viewport_height);
                return;
            }
            gpu.set_debug_name(state.accumulation, "path tracer accumulation");
        }
        if (state.signature != signature)
        {
            state.signature = signature;
            state.samples = 0;
            m_restart = true;
        }
        // The hardware scene's top level and buffers may be made again any
        // frame, so its group is too.
        if (hardware || state.bound_scene != m_scene_version || state.bound_lights != m_lights ||
            state.bound_sky != sky || state.bound_maps != map_array || !state.trace_group.valid() ||
            !state.resolve_group.valid())
        {
            state.release_groups();
            gpu::bind_group_descriptor trace_group{};
            trace_group.layout = hardware ? m_hardware_kernel.layout : m_software_kernel.layout;
            trace_group.entries.push_back(
                buffer_slot(0, gpu::binding_kind::uniform_buffer, gpu.upload_buffer(), sizeof(trace_params)));
            if (hardware)
            {
                trace_group.entries.push_back(
                    buffer_slot(1, gpu::binding_kind::storage_buffer, m_hardware->surfaces()));
                trace_group.entries.push_back(buffer_slot(2, gpu::binding_kind::storage_buffer, m_hardware->normals()));
                trace_group.entries.push_back(buffer_slot(3, gpu::binding_kind::storage_buffer, m_instance_materials));
                gpu::binding_value scene{};
                scene.binding = 7;
                scene.kind = gpu::binding_kind::acceleration_structure;
                scene.acceleration_structure_value = m_hardware->top_level();
                trace_group.entries.push_back(scene);
            }
            else
            {
                trace_group.entries.push_back(buffer_slot(1, gpu::binding_kind::storage_buffer, m_triangles));
                trace_group.entries.push_back(buffer_slot(2, gpu::binding_kind::storage_buffer, m_nodes));
                trace_group.entries.push_back(buffer_slot(3, gpu::binding_kind::storage_buffer, m_materials));
            }
            trace_group.entries.push_back(buffer_slot(4, gpu::binding_kind::storage_buffer, m_lights));
            trace_group.entries.push_back(buffer_slot(5, gpu::binding_kind::storage_buffer, state.accumulation));
            gpu::binding_value sky_value{};
            sky_value.binding = 6;
            sky_value.kind = gpu::binding_kind::texture;
            sky_value.texture_value = sky;
            trace_group.entries.push_back(sky_value);
            if (m_maps)
            {
                trace_group.entries.push_back(buffer_slot(
                    8, gpu::binding_kind::storage_buffer, hardware ? m_hardware->texcoords() : m_texcoords));
            }
            if (map_array.valid())
            {
                gpu::binding_value maps_value{};
                maps_value.binding = 9;
                maps_value.kind = gpu::binding_kind::texture;
                maps_value.texture_value = map_array;
                trace_group.entries.push_back(maps_value);
            }
            state.trace_group = gpu.create_bind_group(trace_group);

            gpu::bind_group_descriptor resolve_group{};
            resolve_group.layout = m_resolve_layout;
            resolve_group.entries.push_back(
                buffer_slot(0, gpu::binding_kind::uniform_buffer, gpu.upload_buffer(), resolve_params_size));
            resolve_group.entries.push_back(buffer_slot(1, gpu::binding_kind::storage_buffer, state.accumulation));
            state.resolve_group = gpu.create_bind_group(resolve_group);
            state.bound_scene = m_scene_version;
            state.bound_lights = m_lights;
            state.bound_sky = sky;
            state.bound_maps = map_array;
            if (!state.trace_group.valid() || !state.resolve_group.valid())
            {
                state.release_groups();
                return;
            }
        }

        m_trace = state.samples < m_settings.samples;
        params.sample_base = state.samples;
        m_trace_offset = gpu::upload(gpu, &params, sizeof(params)).dynamic_offset();
        const std::array<uint32_t, 4> resolve{ctx.viewport_width, ctx.viewport_height, 0u, 0u};
        m_resolve_offset = gpu::upload(gpu, resolve.data(), resolve_params_size).dynamic_offset();
        m_target = scene_color->target;
        m_state = &state;
        m_runs = true;
    }

    void path_tracer_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_runs || m_state == nullptr)
        {
            return;
        }
        view_state& state = *m_state;
        if (m_restart)
        {
            encoder.clear_buffer(
                state.accumulation, 0, static_cast<size_t>(state.width) * state.height * 4 * sizeof(float), 0);
        }
        // The layers the materials' maps were given this frame, before the
        // tracer reads them.
        if (m_map_array != nullptr)
        {
            m_map_array->draw(encoder);
        }
        if (m_trace)
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(m_hardware != nullptr ? m_hardware_kernel.pipeline : m_software_kernel.pipeline);
            pass->set_bind_group(0, state.trace_group, {&m_trace_offset, 1});
            if (m_maps && m_map_array == nullptr)
            {
                pass->set_bind_group(gpu::bindless_group, m_device->bindless_bind_group(), {});
            }
            pass->dispatch((state.width + 7) / 8, (state.height + 7) / 8, 1);
            pass->end();
            state.samples += std::max(m_settings.samples_per_frame, 1u);
        }
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        descriptor.color[0].load = gpu::load_op::dont_care;
        descriptor.use_depth = false;
        auto pass_encoder = encoder.begin_render_pass(descriptor);
        pass_encoder->set_pipeline(m_resolve_pipeline);
        pass_encoder->set_bind_group(0, state.resolve_group, {&m_resolve_offset, 1});
        pass_encoder->set_vertex_buffer(0, m_resolve_vertices, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }

    uint32_t path_tracer_pass::samples(const frame_context& ctx) const
    {
        if (ctx.view_states == nullptr)
        {
            return 0;
        }
        const view_state* state = ctx.view_states->find<view_state>(this);
        return state != nullptr ? state->samples : 0;
    }
} // namespace rendering_engine
