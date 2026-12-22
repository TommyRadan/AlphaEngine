// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/particles/particle_system.hpp>

#include <algorithm>
#include <bit>
#include <numeric>

#include <assets/vertex.hpp>
#include <core/log.hpp>
#include <core/math/frustum.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <rendering_engine/view.hpp>

namespace rendering_engine
{
    namespace
    {
        namespace bindings = gpu::shader_bindings;

        // Bytes of one indexed-indirect record (VkDrawIndexedIndirectCommand).
        constexpr size_t args_size = 20;

        // Frames a cached group outlives its last use.
        constexpr uint64_t idle_frames = 8;

        gpu::binding_value buffer_slot(uint32_t binding, gpu::buffer buffer, size_t size = 0)
        {
            gpu::binding_value value{};
            value.binding = binding;
            value.kind = gpu::binding_kind::storage_buffer;
            value.buffer_value = buffer;
            value.size = size;
            return value;
        }

        gpu::binding_value params_slot(gpu::device& device)
        {
            gpu::binding_value value{};
            value.binding = bindings::particle_params;
            value.kind = gpu::binding_kind::uniform_buffer;
            value.buffer_value = device.upload_buffer();
            value.size = sizeof(gpu_particle_params);
            return value;
        }

        gpu::binding_value wind_slot(gpu::device& device)
        {
            gpu::binding_value value{};
            value.binding = bindings::particle_wind;
            value.kind = gpu::binding_kind::uniform_buffer;
            value.buffer_value = device.upload_buffer();
            value.size = sizeof(wind_block);
            return value;
        }

        gpu::binding_value texture_slot(uint32_t binding, gpu::texture texture)
        {
            gpu::binding_value value{};
            value.binding = binding;
            value.kind = gpu::binding_kind::texture;
            value.texture_value = texture;
            return value;
        }

        gpu::bind_group_layout_entry entry(uint32_t binding, gpu::binding_kind kind, gpu::shader_stages stages)
        {
            gpu::bind_group_layout_entry value{binding, kind};
            value.stages = stages;
            return value;
        }

        gpu::blend_state blend_for(assets::particle_blend blend)
        {
            gpu::blend_state state{};
            state.enabled = true;
            state.op = gpu::blend_op::add;
            // The scene colour's alpha stays as the scene pass left it.
            state.write_mask = gpu::color_write_red | gpu::color_write_green | gpu::color_write_blue;
            switch (blend)
            {
            case assets::particle_blend::additive:
                state.src = gpu::blend_factor::one;
                state.dst = gpu::blend_factor::one;
                break;
            case assets::particle_blend::alpha:
                state.src = gpu::blend_factor::src_alpha;
                state.dst = gpu::blend_factor::one_minus_src_alpha;
                break;
            case assets::particle_blend::premultiplied:
                state.src = gpu::blend_factor::one;
                state.dst = gpu::blend_factor::one_minus_src_alpha;
                break;
            }
            return state;
        }

        // The position (location 0) and normal (location 1) of a mesh
        // record of @p format, at their offsets in it; the stride is the
        // mesh's own, set where it is bound.
        gpu::vertex_buffer_layout mesh_layout(assets::vertex_format format)
        {
            gpu::vertex_buffer_layout layout{};
            uint32_t offset = 0;
            for (const assets::detail::vertex_channel channel : assets::detail::vertex_format_channels(format))
            {
                uint32_t components = 0;
                switch (channel)
                {
                case assets::detail::vertex_channel::position:
                    layout.attributes.push_back({0, 3, gpu::scalar_type::float32, offset});
                    components = 3;
                    break;
                case assets::detail::vertex_channel::normal:
                    layout.attributes.push_back({1, 3, gpu::scalar_type::float32, offset});
                    components = 3;
                    break;
                case assets::detail::vertex_channel::color:
                    components = 3;
                    break;
                case assets::detail::vertex_channel::uv:
                    components = 2;
                    break;
                case assets::detail::vertex_channel::tangent:
                    components = 4;
                    break;
                case assets::detail::vertex_channel::none:
                case assets::detail::vertex_channel::joints:
                case assets::detail::vertex_channel::weights:
                    break;
                }
                offset += components * static_cast<uint32_t>(sizeof(float));
            }
            return layout;
        }

        template<typename T>
        void destroy_handle(gpu::device& device, T& handle)
        {
            if (handle.valid())
            {
                device.destroy(handle);
                handle = {};
            }
        }
    } // namespace

    particle_system::particle_system(gpu::device& device, gpu::bind_group_layout frame_layout, uint32_t budget)
        : m_device(&device), m_pool(budget), m_frame_layout(frame_layout)
    {
        m_stats.budget = m_pool.capacity();
        const render_feature_plan plan = plan_render_features(device);
        if (!plan.runs(render_feature::particles))
        {
            LOG_INF("particles: off, the device lacks %s", plan.entry(render_feature::particles).missing.c_str());
            return;
        }
        if (m_pool.capacity() == 0 || !frame_layout.valid())
        {
            return;
        }

        // The particles start dead: every emitter's first frame kills
        // its range before it spawns, so the buffer needs no clearing.
        gpu::buffer_descriptor particles{};
        particles.size = static_cast<size_t>(m_pool.capacity()) * sizeof(gpu_particle);
        particles.usage = gpu::buffer_usage_storage;
        particles.hint = gpu::buffer_usage_hint::static_data;
        m_particles = device.create_buffer(particles);
        device.set_debug_name(m_particles, "particles");

        gpu::buffer_descriptor collision{};
        collision.size = static_cast<size_t>(particle_collision_width) * particle_collision_height * sizeof(float);
        collision.usage = gpu::buffer_usage_storage;
        collision.hint = gpu::buffer_usage_hint::static_data;
        m_collision = device.create_buffer(collision);
        device.set_debug_name(m_collision, "particle collision depth");

        gpu::buffer_descriptor entries{};
        entries.size = static_cast<size_t>(m_pool.capacity()) * 2 * sizeof(uint32_t);
        entries.usage = gpu::buffer_usage_storage;
        entries.hint = gpu::buffer_usage_hint::static_data;
        m_entries = device.create_buffer(entries);
        device.set_debug_name(m_entries, "particle entries");

        // The quad's corners, 0 to 3 as x and y bits, in two triangles.
        static constexpr std::array<uint32_t, 6> quad = {0, 1, 2, 2, 1, 3};
        gpu::buffer_descriptor indices{};
        indices.size = sizeof(quad);
        indices.usage = gpu::buffer_usage_index;
        indices.hint = gpu::buffer_usage_hint::static_data;
        indices.initial_data = quad.data();
        m_quad_indices = device.create_buffer(indices);
        device.set_debug_name(m_quad_indices, "particle quad");

        gpu::texture_descriptor white{};
        white.dimension = gpu::texture_dimension::d2;
        white.format = gpu::texture_format::rgba8_unorm;
        white.width = 1;
        white.height = 1;
        white.min_filter = gpu::filter_mode::nearest;
        white.mag_filter = gpu::filter_mode::nearest;
        m_white = device.create_texture(white);
        const std::array<uint8_t, 4> texel = {255, 255, 255, 255};
        device.write_texture(m_white, texel.data(), texel.size());

        create_pipelines();
        m_supported = m_particles.valid() && m_collision.valid() && m_entries.valid() && m_quad_indices.valid() &&
                      m_white.valid() && m_simulate_pipeline.valid() && m_count_pipeline.valid() &&
                      m_scan_pipeline.valid() && m_scatter_pipeline.valid() && m_sort_pipeline.valid() &&
                      m_depth_pipeline.valid() &&
                      std::all_of(m_draw_pipelines.begin(),
                                  m_draw_pipelines.end(),
                                  [](const gpu::pipeline& pipeline) { return pipeline.valid(); });
        if (!m_supported)
        {
            LOG_ERR("particles: the GPU resources could not be made; no particle is drawn");
        }
    }

    particle_system::~particle_system()
    {
        release();
    }

    void particle_system::create_pipelines()
    {
        auto& device = *m_device;
        const gpu::shader_stages compute = gpu::shader_stages_compute;

        auto dynamic_params = [&]()
        {
            gpu::bind_group_layout_entry value =
                entry(bindings::particle_params, gpu::binding_kind::uniform_buffer, compute);
            value.has_dynamic_offset = true;
            return value;
        };
        auto storage_layout = [&](std::initializer_list<uint32_t> buffers)
        {
            gpu::bind_group_layout_descriptor layout{};
            layout.entries.push_back(dynamic_params());
            for (const uint32_t binding : buffers)
            {
                layout.entries.push_back(entry(binding, gpu::binding_kind::storage_buffer, compute));
            }
            return layout;
        };

        gpu::bind_group_layout_descriptor simulate_layout = storage_layout({bindings::particle_particles,
                                                                            bindings::particle_emitters,
                                                                            bindings::particle_blocks,
                                                                            bindings::particle_alive,
                                                                            bindings::particle_collision,
                                                                            bindings::particle_curves});
        gpu::bind_group_layout_entry wind = entry(bindings::particle_wind, gpu::binding_kind::uniform_buffer, compute);
        wind.has_dynamic_offset = true;
        simulate_layout.entries.push_back(wind);
        m_simulate_layout = device.create_bind_group_layout(simulate_layout);
        m_view_layout = device.create_bind_group_layout(storage_layout({bindings::particle_particles,
                                                                        bindings::particle_emitters,
                                                                        bindings::particle_blocks,
                                                                        bindings::particle_block_counts,
                                                                        bindings::particle_block_offsets,
                                                                        bindings::particle_entries,
                                                                        bindings::particle_args,
                                                                        bindings::particle_sort_chunks}));
        gpu::bind_group_layout_descriptor depth_layout = storage_layout({bindings::particle_collision});
        depth_layout.entries.push_back(entry(bindings::particle_scene_depth, gpu::binding_kind::texture, compute));
        m_depth_layout = device.create_bind_group_layout(depth_layout);

        auto kernel = [&](gpu::shader_module& shader, const gpu::shader_variant& variant, gpu::bind_group_layout layout)
        {
            shader = gpu::create_library_shader_module(device, variant, gpu::shader_stage::compute);
            gpu::compute_pipeline_descriptor descriptor{};
            descriptor.compute_shader = shader;
            descriptor.bind_group_layouts.push_back(layout);
            return device.create_compute_pipeline(descriptor);
        };
        m_simulate_pipeline = kernel(m_simulate_shader, {"passes/particle_simulate.hlsl"}, m_simulate_layout);
        m_count_pipeline = kernel(m_count_shader, {"passes/particle_cull.hlsl"}, m_view_layout);
        m_scan_pipeline = kernel(m_scan_shader, {"passes/particle_scan.hlsl"}, m_view_layout);
        m_scatter_pipeline =
            kernel(m_scatter_shader, {"passes/particle_cull.hlsl", {{"PARTICLE_SCATTER", ""}}}, m_view_layout);
        m_sort_pipeline = kernel(m_sort_shader, {"passes/particle_sort.hlsl"}, m_view_layout);
        m_depth_pipeline = kernel(m_depth_shader, {"passes/particle_depth.hlsl"}, m_depth_layout);

        // The field collision: its block of the field's levels in place of
        // the parameters, the buffers it moves particles in and reads their
        // sizes from, and the levels.
        gpu::bind_group_layout_descriptor field_layout{};
        gpu::bind_group_layout_entry field_params =
            entry(bindings::particle_params, gpu::binding_kind::uniform_buffer, compute);
        field_params.has_dynamic_offset = true;
        field_layout.entries.push_back(field_params);
        for (const uint32_t binding : {bindings::particle_particles,
                                       bindings::particle_emitters,
                                       bindings::particle_blocks,
                                       bindings::particle_curves})
        {
            field_layout.entries.push_back(entry(binding, gpu::binding_kind::storage_buffer, compute));
        }
        for (const uint32_t binding : {bindings::particle_field_level0,
                                       bindings::particle_field_level1,
                                       bindings::particle_field_level2,
                                       bindings::particle_field_level3})
        {
            gpu::bind_group_layout_entry level = entry(binding, gpu::binding_kind::texture, compute);
            level.dimension = gpu::texture_dimension::d3;
            field_layout.entries.push_back(level);
        }
        m_field_layout = device.create_bind_group_layout(field_layout);
        m_field_pipeline = kernel(m_field_shader, {"passes/particle_field_collision.hlsl"}, m_field_layout);

        // The draw: set 0 the scene pass's per-frame group, set 1 the
        // particles and the scene depth, set 2 the emitter's texture.
        gpu::bind_group_layout_descriptor draw_layout{};
        for (const uint32_t binding : {bindings::particle_draw_particles,
                                       bindings::particle_draw_emitters,
                                       bindings::particle_draw_entries,
                                       bindings::particle_draw_curves})
        {
            draw_layout.entries.push_back(
                entry(binding, gpu::binding_kind::storage_buffer, gpu::shader_stages_default));
        }
        draw_layout.entries.push_back(
            entry(bindings::particle_draw_depth, gpu::binding_kind::texture, gpu::shader_stages_default));
        m_draw_layout = device.create_bind_group_layout(draw_layout);
        gpu::bind_group_layout_descriptor texture_layout{};
        texture_layout.entries.push_back(
            entry(bindings::particle_draw_texture, gpu::binding_kind::texture, gpu::shader_stages_default));
        m_texture_layout = device.create_bind_group_layout(texture_layout);

        m_draw_vertex_shader =
            gpu::create_library_shader_module(device, "passes/particle_draw.hlsl", gpu::shader_stage::vertex);
        m_draw_mesh_vertex_shader = gpu::create_library_shader_module(
            device, {"passes/particle_draw.hlsl", {{"PARTICLE_MESH", ""}}}, gpu::shader_stage::vertex);
        m_draw_fragment_shader =
            gpu::create_library_shader_module(device, "passes/particle_draw.hlsl", gpu::shader_stage::fragment);
        for (const assets::particle_blend blend :
             {assets::particle_blend::additive, assets::particle_blend::alpha, assets::particle_blend::premultiplied})
        {
            gpu::pipeline_descriptor descriptor{};
            descriptor.vertex_shader = m_draw_vertex_shader;
            descriptor.fragment_shader = m_draw_fragment_shader;
            descriptor.blend = blend_for(blend);
            descriptor.depth.test_enabled = false;
            descriptor.depth.write_enabled = false;
            descriptor.depth.compare = gpu::compare_function::always;
            descriptor.rasterizer.cull = gpu::cull_mode::none;
            descriptor.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float)};
            descriptor.bind_group_layouts = {m_frame_layout, m_draw_layout, m_texture_layout};
            descriptor.push_constant_ranges.push_back({gpu::shader_stages_vertex, 0, sizeof(uint32_t)});
            m_draw_pipelines[static_cast<size_t>(blend)] = device.create_pipeline(descriptor);
        }
    }

    gpu::pipeline particle_system::mesh_pipeline(const particle_draw& draw)
    {
        const mesh_pipeline_key key{static_cast<uint32_t>(draw.mesh->format), static_cast<uint32_t>(draw.blend)};
        for (const auto& [existing, pipeline] : m_mesh_pipelines)
        {
            if (existing == key)
            {
                return pipeline;
            }
        }
        gpu::pipeline_descriptor descriptor{};
        descriptor.vertex_shader = m_draw_mesh_vertex_shader;
        descriptor.fragment_shader = m_draw_fragment_shader;
        descriptor.vertex_buffers.push_back(mesh_layout(draw.mesh->format));
        descriptor.blend = blend_for(draw.blend);
        descriptor.depth.test_enabled = false;
        descriptor.depth.write_enabled = false;
        descriptor.depth.compare = gpu::compare_function::always;
        descriptor.rasterizer.cull = gpu::cull_mode::none;
        descriptor.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float)};
        descriptor.bind_group_layouts = {m_frame_layout, m_draw_layout, m_texture_layout};
        descriptor.push_constant_ranges.push_back({gpu::shader_stages_vertex, 0, sizeof(uint32_t)});
        const gpu::pipeline pipeline = m_device->create_pipeline(descriptor);
        m_mesh_pipelines.emplace_back(key, pipeline);
        return pipeline;
    }

    void particle_system::release()
    {
        auto& device = *m_device;
        for (auto* cache : {&m_draw_groups, &m_depth_groups, &m_texture_groups})
        {
            for (auto& [key, cached_entry] : *cache)
            {
                destroy_handle(device, cached_entry.group);
            }
            cache->clear();
        }
        destroy_handle(device, m_simulate_group);
        destroy_handle(device, m_view_group);
        destroy_handle(device, m_field_group);
        for (auto& [key, pipeline] : m_mesh_pipelines)
        {
            destroy_handle(device, pipeline);
        }
        m_mesh_pipelines.clear();
        for (gpu::pipeline& pipeline : m_draw_pipelines)
        {
            destroy_handle(device, pipeline);
        }
        for (gpu::pipeline* pipeline : {&m_simulate_pipeline,
                                        &m_count_pipeline,
                                        &m_scan_pipeline,
                                        &m_scatter_pipeline,
                                        &m_sort_pipeline,
                                        &m_depth_pipeline,
                                        &m_field_pipeline})
        {
            destroy_handle(device, *pipeline);
        }
        for (gpu::shader_module* shader : {&m_simulate_shader,
                                           &m_count_shader,
                                           &m_scan_shader,
                                           &m_scatter_shader,
                                           &m_sort_shader,
                                           &m_depth_shader,
                                           &m_field_shader,
                                           &m_draw_vertex_shader,
                                           &m_draw_mesh_vertex_shader,
                                           &m_draw_fragment_shader})
        {
            destroy_handle(device, *shader);
        }
        for (gpu::bind_group_layout* layout :
             {&m_simulate_layout, &m_view_layout, &m_depth_layout, &m_field_layout, &m_draw_layout, &m_texture_layout})
        {
            destroy_handle(device, *layout);
        }
        for (readback_slot& slot : m_readback)
        {
            destroy_handle(device, slot.buffer);
        }
        m_readback.clear();
        for (gpu::buffer* buffer : {&m_particles,
                                    &m_collision,
                                    &m_emitters,
                                    &m_blocks,
                                    &m_curves,
                                    &m_sort_chunks,
                                    &m_alive,
                                    &m_block_counts,
                                    &m_block_offsets,
                                    &m_args,
                                    &m_entries,
                                    &m_quad_indices})
        {
            destroy_handle(device, *buffer);
        }
        destroy_handle(device, m_white);
    }

    bool particle_system::grow(gpu::buffer& buffer,
                               uint32_t& capacity,
                               size_t needed,
                               size_t element,
                               gpu::buffer_usage usage,
                               bool dynamic,
                               const char* name)
    {
        needed = std::max<size_t>(needed, 1);
        if (buffer.valid() && capacity >= needed)
        {
            return false;
        }
        destroy_handle(*m_device, buffer);
        capacity = std::max(std::bit_ceil(static_cast<uint32_t>(needed)), 16u);
        gpu::buffer_descriptor descriptor{};
        descriptor.size = static_cast<size_t>(capacity) * element;
        descriptor.usage = usage;
        descriptor.hint = dynamic ? gpu::buffer_usage_hint::dynamic_data : gpu::buffer_usage_hint::static_data;
        buffer = m_device->create_buffer(descriptor);
        m_device->set_debug_name(buffer, name);
        return true;
    }

    void particle_system::rebuild_groups()
    {
        auto& device = *m_device;
        destroy_handle(device, m_simulate_group);
        destroy_handle(device, m_view_group);

        gpu::bind_group_descriptor simulate{};
        simulate.layout = m_simulate_layout;
        simulate.entries = {params_slot(device),
                            buffer_slot(bindings::particle_particles, m_particles),
                            buffer_slot(bindings::particle_emitters, m_emitters),
                            buffer_slot(bindings::particle_blocks, m_blocks),
                            buffer_slot(bindings::particle_alive, m_alive),
                            buffer_slot(bindings::particle_collision, m_collision),
                            buffer_slot(bindings::particle_curves, m_curves),
                            wind_slot(device)};
        m_simulate_group = device.create_bind_group(simulate);

        gpu::bind_group_descriptor view{};
        view.layout = m_view_layout;
        view.entries = {params_slot(device),
                        buffer_slot(bindings::particle_particles, m_particles),
                        buffer_slot(bindings::particle_emitters, m_emitters),
                        buffer_slot(bindings::particle_blocks, m_blocks),
                        buffer_slot(bindings::particle_block_counts, m_block_counts),
                        buffer_slot(bindings::particle_block_offsets, m_block_offsets),
                        buffer_slot(bindings::particle_entries, m_entries),
                        buffer_slot(bindings::particle_args, m_args),
                        buffer_slot(bindings::particle_sort_chunks, m_sort_chunks)};
        m_view_group = device.create_bind_group(view);
    }

    gpu::bind_group particle_system::cached(group_kind kind, gpu::texture texture)
    {
        auto& device = *m_device;
        std::unordered_map<uint64_t, cached_group>& cache = kind == group_kind::draw    ? m_draw_groups
                                                            : kind == group_kind::depth ? m_depth_groups
                                                                                        : m_texture_groups;
        cached_group& slot = cache[texture.id];
        slot.last_frame = m_frame_counter;
        if (slot.group.valid() && slot.generation == m_generation)
        {
            return slot.group;
        }
        destroy_handle(device, slot.group);
        gpu::bind_group_descriptor descriptor{};
        switch (kind)
        {
        case group_kind::draw:
            descriptor.layout = m_draw_layout;
            descriptor.entries = {buffer_slot(bindings::particle_draw_particles, m_particles),
                                  buffer_slot(bindings::particle_draw_emitters, m_emitters),
                                  buffer_slot(bindings::particle_draw_entries, m_entries),
                                  buffer_slot(bindings::particle_draw_curves, m_curves),
                                  texture_slot(bindings::particle_draw_depth, texture)};
            break;
        case group_kind::depth:
            descriptor.layout = m_depth_layout;
            descriptor.entries = {params_slot(device),
                                  buffer_slot(bindings::particle_collision, m_collision),
                                  texture_slot(bindings::particle_scene_depth, texture)};
            break;
        case group_kind::texture:
            descriptor.layout = m_texture_layout;
            descriptor.entries = {texture_slot(bindings::particle_draw_texture, texture)};
            break;
        }
        slot.group = device.create_bind_group(descriptor);
        slot.generation = m_generation;
        return slot.group;
    }

    void particle_system::prune(std::unordered_map<uint64_t, cached_group>& cache)
    {
        for (auto it = cache.begin(); it != cache.end();)
        {
            if (m_frame_counter - it->second.last_frame > idle_frames)
            {
                destroy_handle(*m_device, it->second.group);
                it = cache.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void particle_system::shift_origin(const core::math::vec3& shift)
    {
        m_origin_shift += shift;
        // The collision depth was kept in the render space of its frame.
        m_collision_view_projection = m_collision_view_projection * core::math::translate(shift);
        m_collision_inverse_view_projection = core::math::translate(-shift) * m_collision_inverse_view_projection;
    }

    void particle_system::update(const render_world& world)
    {
        ++m_frame_counter;
        const std::span<const particle_proxy> proxies = world.particle_effects();
        m_stats = particle_stats{};
        m_stats.effects = static_cast<uint32_t>(proxies.size());
        m_stats.budget = m_pool.capacity();
        m_frame.clear();
        if (!m_supported)
        {
            return;
        }
        auto& device = *m_device;

        // The live counts the frame that last used this slot copied back.
        if (m_readback.size() < device.frames_in_flight())
        {
            m_readback.resize(device.frames_in_flight());
        }
        readback_slot& slot = m_readback[device.frame_slot()];
        uint32_t alive = 0;
        if (slot.count != 0)
        {
            m_readback_scratch.assign(slot.count, 0);
            if (device.read_buffer(slot.buffer, m_readback_scratch.data(), slot.count * sizeof(uint32_t)))
            {
                alive = std::accumulate(m_readback_scratch.begin(), m_readback_scratch.end(), 0u);
            }
            slot.count = 0;
        }

        m_pool.build(proxies, m_frame);
        m_stats.simulated = m_frame.effects;
        m_stats.without_room = m_frame.effects_without_room;
        m_stats.emitters = static_cast<uint32_t>(m_frame.emitters.size());
        m_stats.reserved = m_pool.used();
        m_stats.alive = m_frame.emitters.empty() ? 0u : alive;

        if (!m_frame.emitters.empty())
        {
            const size_t emitters = m_frame.emitters.size();
            const size_t blocks = m_frame.blocks.size();
            bool grown = false;
            grown |= grow(m_emitters,
                          m_emitters_capacity,
                          emitters,
                          sizeof(gpu_particle_emitter),
                          gpu::buffer_usage_storage,
                          true,
                          "particle emitters");
            grown |= grow(m_args,
                          m_args_capacity,
                          emitters,
                          args_size,
                          gpu::buffer_usage_storage | gpu::buffer_usage_indirect,
                          false,
                          "particle draws");
            grown |= grow(m_curves,
                          m_curves_capacity,
                          m_frame.curves.size(),
                          sizeof(core::math::vec4),
                          gpu::buffer_usage_storage,
                          true,
                          "particle curves");
            grown |= grow(m_sort_chunks,
                          m_sort_chunks_capacity,
                          m_frame.sort_chunks.size(),
                          2 * sizeof(uint32_t),
                          gpu::buffer_usage_storage,
                          true,
                          "particle sort chunks");
            const uint32_t block_capacity = m_blocks_capacity;
            grown |= grow(m_blocks,
                          m_blocks_capacity,
                          blocks,
                          2 * sizeof(uint32_t),
                          gpu::buffer_usage_storage,
                          true,
                          "particle blocks");
            if (m_blocks_capacity != block_capacity || !m_alive.valid())
            {
                // The per-block buffers the kernels write follow the block list.
                for (gpu::buffer* buffer : {&m_alive, &m_block_counts, &m_block_offsets})
                {
                    uint32_t capacity = 0;
                    grow(*buffer,
                         capacity,
                         m_blocks_capacity,
                         sizeof(uint32_t),
                         gpu::buffer_usage_storage | gpu::buffer_usage_copy_src,
                         false,
                         buffer == &m_alive ? "particle live counts" : "particle block counts");
                }
                m_block_buffers_capacity = m_blocks_capacity;
                grown = true;
            }
            if (grown)
            {
                ++m_generation;
                rebuild_groups();
            }
            device.write_buffer(m_emitters, m_frame.emitters.data(), emitters * sizeof(gpu_particle_emitter));
            device.write_buffer(m_blocks, m_frame.blocks.data(), blocks * 2 * sizeof(uint32_t));
            device.write_buffer(m_curves, m_frame.curves.data(), m_frame.curves.size() * sizeof(core::math::vec4));
            if (!m_frame.sort_chunks.empty())
            {
                device.write_buffer(
                    m_sort_chunks, m_frame.sort_chunks.data(), m_frame.sort_chunks.size() * 2 * sizeof(uint32_t));
            }
            m_sort = plan_particle_sort(m_frame.largest_sort);
        }

        prune(m_draw_groups);
        prune(m_depth_groups);
        prune(m_texture_groups);
    }

    bool particle_system::begin_simulation(uint64_t frame_index,
                                           const global_distance_field_data* field,
                                           const wind_block& wind)
    {
        if (!m_supported || m_frame.blocks.empty() || m_simulated_frame == frame_index || !m_simulate_group.valid())
        {
            return false;
        }
        auto& device = *m_device;

        // The field collision runs after the simulation this frame when
        // the field holds a ready level and an emitter collides with it.
        m_field_collides = false;
        if (field != nullptr && field->ready != 0 && m_field_pipeline.valid())
        {
            constexpr uint32_t wanted = particle_flag_collision | particle_flag_distance_field_collision;
            m_field_collides =
                std::any_of(m_frame.emitters.begin(),
                            m_frame.emitters.end(),
                            [](const gpu_particle_emitter& emitter) { return (emitter.info[2] & wanted) == wanted; });
            m_field = *field;
        }

        gpu_particle_params params{};
        params.collision_view_projection = m_collision_view_projection;
        params.collision_inverse_view_projection = m_collision_inverse_view_projection;
        params.counts = {static_cast<uint32_t>(m_frame.blocks.size()),
                         static_cast<uint32_t>(m_frame.emitters.size()),
                         m_collision_valid ? particle_collision_width : 0u,
                         m_collision_valid ? particle_collision_height : 0u};
        params.origin_shift = core::math::vec4{m_origin_shift, m_field_collides ? 1.0f : 0.0f};
        const gpu::upload_allocation uploaded = gpu::upload(device, &params, sizeof(params));
        const gpu::upload_allocation uploaded_wind = gpu::upload(device, &wind, sizeof(wind));
        if (!uploaded.valid() || !uploaded_wind.valid())
        {
            m_field_collides = false;
            return false;
        }
        m_simulate_offsets = {uploaded.dynamic_offset(), uploaded_wind.dynamic_offset()};
        m_origin_shift = core::math::vec3{};

        // This frame slot's read-back buffer, for the live counts.
        readback_slot& slot = m_readback[device.frame_slot()];
        const auto blocks = static_cast<uint32_t>(m_frame.blocks.size());
        if (!slot.buffer.valid() || slot.capacity < blocks)
        {
            destroy_handle(device, slot.buffer);
            slot.capacity = m_block_buffers_capacity;
            gpu::buffer_descriptor descriptor{};
            descriptor.size = static_cast<size_t>(slot.capacity) * sizeof(uint32_t);
            descriptor.usage = gpu::buffer_usage_copy_dst;
            descriptor.hint = gpu::buffer_usage_hint::stream_data;
            slot.buffer = device.create_buffer(descriptor);
            device.set_debug_name(slot.buffer, "particle live count readback");
        }
        slot.count = slot.buffer.valid() ? blocks : 0u;
        m_simulated_frame = frame_index;
        return true;
    }

    void particle_system::record_simulation(gpu::command_encoder& encoder)
    {
        const auto blocks = static_cast<uint32_t>(m_frame.blocks.size());
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_simulate_pipeline);
        pass->set_bind_group(0, m_simulate_group, m_simulate_offsets);
        pass->dispatch(blocks, 1, 1);
        pass->end();

        const readback_slot& slot = m_readback[m_device->frame_slot()];
        if (slot.count != 0)
        {
            encoder.copy_buffer_to_buffer(
                m_alive, 0, slot.buffer, 0, static_cast<size_t>(slot.count) * sizeof(uint32_t));
        }
    }

    bool particle_system::begin_field_collision(uint64_t frame_index)
    {
        if (!m_field_collides || m_simulated_frame != frame_index || m_field_frame == frame_index)
        {
            return false;
        }
        auto& device = *m_device;
        if (!m_field_group.valid() || m_field_group_generation != m_generation || m_field_levels != m_field.levels)
        {
            destroy_handle(device, m_field_group);
            gpu::binding_value params{};
            params.binding = bindings::particle_params;
            params.kind = gpu::binding_kind::uniform_buffer;
            params.buffer_value = device.upload_buffer();
            params.size = global_distance_field_param_floats * sizeof(float);
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_field_layout;
            descriptor.entries = {params,
                                  buffer_slot(bindings::particle_particles, m_particles),
                                  buffer_slot(bindings::particle_emitters, m_emitters),
                                  buffer_slot(bindings::particle_blocks, m_blocks),
                                  buffer_slot(bindings::particle_curves, m_curves),
                                  texture_slot(bindings::particle_field_level0, m_field.levels[0]),
                                  texture_slot(bindings::particle_field_level1, m_field.levels[1]),
                                  texture_slot(bindings::particle_field_level2, m_field.levels[2]),
                                  texture_slot(bindings::particle_field_level3, m_field.levels[3])};
            m_field_group = device.create_bind_group(descriptor);
            m_field_group_generation = m_generation;
            m_field_levels = m_field.levels;
        }
        const auto block = pack_global_distance_field_params(m_field);
        const gpu::upload_allocation uploaded = gpu::upload(device, block.data(), sizeof(block));
        if (!m_field_group.valid() || !uploaded.valid())
        {
            return false;
        }
        m_field_offset = uploaded.dynamic_offset();
        m_field_frame = frame_index;
        return true;
    }

    void particle_system::record_field_collision(gpu::command_encoder& encoder)
    {
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_field_pipeline);
        pass->set_bind_group(0, m_field_group, {&m_field_offset, 1});
        pass->dispatch(static_cast<uint32_t>(m_frame.blocks.size()), 1, 1);
        pass->end();
    }

    bool particle_system::prepare_view(const frame_context& ctx)
    {
        m_view.draws = false;
        m_view.copies_depth = false;
        if (!m_supported || m_frame.draws.empty() || ctx.active_camera == nullptr || ctx.resources == nullptr ||
            (ctx.current_view != nullptr && ctx.current_view->capture) || !m_view_group.valid())
        {
            return false;
        }
        const scene_view_data* scene_view = ctx.resources->find(frame_resources::scene_view);
        const gpu::texture depth = ctx.resources->get(frame_resources::scene_depth);
        const color_target color = ctx.resources->get(frame_resources::scene_color);
        if (scene_view == nullptr || !depth.valid() || !color.target.valid())
        {
            return false;
        }
        auto& device = *m_device;

        const camera_proxy& camera = *ctx.active_camera;
        gpu_particle_params params{};
        params.collision_view_projection = m_collision_view_projection;
        params.collision_inverse_view_projection = m_collision_inverse_view_projection;
        params.view = camera.view;
        for (size_t plane = 0; plane < params.planes.size(); ++plane)
        {
            params.planes[plane] = camera.frustum.planes[plane];
        }
        params.counts = {static_cast<uint32_t>(m_frame.blocks.size()),
                         static_cast<uint32_t>(m_frame.emitters.size()),
                         particle_collision_width,
                         particle_collision_height};
        const gpu::upload_allocation uploaded = gpu::upload(device, &params, sizeof(params));
        if (!uploaded.valid())
        {
            return false;
        }
        m_view.params_offset = uploaded.dynamic_offset();
        m_view.sort_offsets.clear();
        for (const particle_sort_step& step : m_sort)
        {
            params.mode = {static_cast<uint32_t>(step.mode), step.k, step.j, 0u};
            const gpu::upload_allocation sort = gpu::upload(device, &params, sizeof(params));
            if (!sort.valid())
            {
                return false;
            }
            m_view.sort_offsets.push_back(sort.dynamic_offset());
        }

        m_view.draw_group = cached(group_kind::draw, depth);
        m_view.texture_groups.clear();
        m_view.pipelines.clear();
        for (const particle_draw& draw : m_frame.draws)
        {
            const gpu::texture texture = draw.texture != nullptr ? draw.texture->texture : m_white;
            m_view.texture_groups.push_back(cached(group_kind::texture, texture));
            m_view.pipelines.push_back(draw.mode == assets::particle_render_mode::mesh
                                           ? mesh_pipeline(draw)
                                           : m_draw_pipelines[static_cast<size_t>(draw.blend)]);
        }

        // The primary view keeps its depth for the next frame's collisions.
        if (ctx.primary_view)
        {
            m_view.depth_group = cached(group_kind::depth, depth);
            m_view.copies_depth = m_view.depth_group.valid();
            if (m_view.copies_depth)
            {
                m_collision_view_projection = camera.projection * camera.view;
                m_collision_inverse_view_projection = core::math::inverse(m_collision_view_projection);
                m_collision_valid = true;
            }
        }

        m_view.target = color.target;
        m_view.frame_group = scene_view->frame_group;
        m_view.frame_offsets = scene_view->frame_offsets;
        m_view.draws = m_view.draw_group.valid();
        return m_view.draws;
    }

    void particle_system::record_view(gpu::command_encoder& encoder)
    {
        if (!m_view.draws)
        {
            return;
        }
        const auto blocks = static_cast<uint32_t>(m_frame.blocks.size());
        const auto emitters = static_cast<uint32_t>(m_frame.emitters.size());
        const uint32_t* params = &m_view.params_offset;

        // Count each block's drawn particles, number the blocks and write
        // the draws, then write the entries: each step reads what the one
        // before wrote, so each is a compute pass of its own.
        auto dispatch = [&](gpu::pipeline pipeline, const uint32_t* offset, uint32_t groups)
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(pipeline);
            pass->set_bind_group(0, m_view_group, {offset, 1});
            pass->dispatch(groups, 1, 1);
            pass->end();
        };
        dispatch(m_count_pipeline, params, blocks);
        dispatch(m_scan_pipeline, params, emitters);
        dispatch(m_scatter_pipeline, params, blocks);
        const auto chunks = static_cast<uint32_t>(m_frame.sort_chunks.size());
        for (const uint32_t& offset : m_view.sort_offsets)
        {
            dispatch(m_sort_pipeline, &offset, chunks);
        }

        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_view.target;
            descriptor.color[0].load = gpu::load_op::load;
            descriptor.use_depth = false;
            auto pass = encoder.begin_render_pass(descriptor);
            for (size_t i = 0; pass != nullptr && i < m_frame.draws.size(); ++i)
            {
                const particle_draw& draw = m_frame.draws[i];
                if (!m_view.pipelines[i].valid())
                {
                    continue;
                }
                pass->set_pipeline(m_view.pipelines[i]);
                pass->set_bind_group(0, m_view.frame_group, m_view.frame_offsets);
                pass->set_bind_group(1, m_view.draw_group);
                pass->set_bind_group(2, m_view.texture_groups[i]);
                if (draw.mode == assets::particle_render_mode::mesh)
                {
                    pass->set_vertex_buffer(0, draw.mesh->vertex_buffer, 0, draw.mesh->vertex_stride);
                    pass->set_index_buffer(draw.mesh->index_buffer, gpu::index_format::uint32);
                }
                else
                {
                    pass->set_index_buffer(m_quad_indices, gpu::index_format::uint32);
                }
                pass->push_constants(gpu::shader_stages_vertex, 0, sizeof(uint32_t), &draw.emitter);
                pass->draw_indexed_indirect(m_args, static_cast<size_t>(draw.emitter) * args_size);
            }
            if (pass != nullptr)
            {
                pass->end();
            }
        }

        if (m_view.copies_depth)
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(m_depth_pipeline);
            pass->set_bind_group(0, m_view.depth_group, {params, 1});
            pass->dispatch((particle_collision_width + 7) / 8, (particle_collision_height + 7) / 8, 1);
            pass->end();
        }
    }
} // namespace rendering_engine
