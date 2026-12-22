// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/reflection_probe_atlas.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>

#include <core/log.hpp>
#include <core/math/constants.hpp>
#include <core/math/frustum.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/camera/camera.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/render_world.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    using core::math::vec3;

    // The kernels' workgroup side (numthreads(8, 8, 1)).
    constexpr uint32_t workgroup_side = 8;

    // The atlas's mips stop here: the last holds roughness 1 at 1/32 of the
    // resolution, as blurred as a reflection gets.
    constexpr uint32_t max_atlas_mips = 6;

    // GGX samples per prefiltered texel. The mip-biased lookup into the
    // capture cube's chain keeps this few from aliasing.
    constexpr float prefilter_samples = 128.0f;

    // The capture's near and far planes: near enough for a probe placed
    // against a wall, far enough for an open level.
    constexpr float capture_near = 0.05f;
    constexpr float capture_far = 1000.0f;

    // The store's std140 parameters: the face's view-projection and the
    // face, 80 bytes; the prefilter's: roughness, layer, samples and the
    // cube's size, 16 bytes.
    constexpr std::size_t store_params_size = 16 * sizeof(float) + 4 * sizeof(uint32_t);
    constexpr std::size_t prefilter_params_size = 4 * sizeof(float);

    uint32_t groups(uint32_t texels)
    {
        return (texels + workgroup_side - 1) / workgroup_side;
    }

    uint32_t full_chain(uint32_t size)
    {
        uint32_t levels = 1;
        while ((size >> levels) > 0)
        {
            ++levels;
        }
        return levels;
    }

    gpu::bind_group_layout_entry compute_entry(uint32_t binding,
                                               gpu::binding_kind kind,
                                               gpu::storage_access access = gpu::storage_access::write_only)
    {
        gpu::bind_group_layout_entry entry{binding, kind};
        entry.stages = gpu::shader_stages_compute;
        if (kind == gpu::binding_kind::storage_texture)
        {
            entry.storage_format = gpu::texture_format::rgba16_float;
            entry.storage_access_mode = access;
            entry.dimension = gpu::texture_dimension::d2_array;
        }
        if (kind == gpu::binding_kind::uniform_buffer)
        {
            entry.has_dynamic_offset = true;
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

    gpu::binding_value storage_slot(uint32_t binding, gpu::texture texture, uint32_t level)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::storage_texture;
        value.texture_value = texture;
        value.storage_level = level;
        return value;
    }

    gpu::binding_value params_slot(gpu::device& device, uint32_t binding, std::size_t size)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::uniform_buffer;
        value.buffer_value = device.upload_buffer();
        value.size = size;
        return value;
    }

    // The direction each cube face looks along and the up the capture view
    // is rendered with, in gpu::cube_face order. The store reorients the
    // image by direction, so any up across the face does.
    struct face_frame
    {
        vec3 forward;
        vec3 up;
    };

    constexpr std::array<face_frame, rendering_engine::reflection_probe_faces> face_frames{{
        {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
        {{-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
        {{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
        {{0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
        {{0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
        {{0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f}},
    }};
} // namespace

namespace rendering_engine
{
    reflection_probe_atlas::reflection_probe_atlas(gpu::device& device, uint32_t resolution, uint32_t layers)
        : m_device(&device), m_resolution(std::max(resolution, 8u)), m_schedule(std::max(layers, 2u))
    {
        auto& gpu = *m_device;
        m_atlas_mips = std::min(full_chain(m_resolution), max_atlas_mips);
        m_cube_mips = full_chain(m_resolution);

        // The records buffer exists on every device, so the passes always
        // have one to bind.
        gpu::buffer_descriptor probes_descriptor{};
        probes_descriptor.size = static_cast<std::size_t>(m_schedule.layers()) * sizeof(gpu_reflection_probe);
        probes_descriptor.usage = gpu::buffer_usage_storage;
        probes_descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
        m_probes = gpu.create_buffer(probes_descriptor);
        gpu.set_debug_name(m_probes, "reflection probes");

        const auto make_texture =
            [&](gpu::texture_dimension dimension, uint32_t array_layers, uint32_t mips, gpu::texture_usage usage)
        {
            gpu::texture_descriptor descriptor{};
            descriptor.dimension = dimension;
            descriptor.format = gpu::texture_format::rgba16_float;
            descriptor.width = m_resolution;
            descriptor.height = m_resolution;
            descriptor.array_layers = array_layers;
            descriptor.mip_level_count = mips;
            descriptor.usage = usage;
            descriptor.min_filter = gpu::filter_mode::linear;
            descriptor.mag_filter = gpu::filter_mode::linear;
            descriptor.mipmap_filter = gpu::mipmap_mode::linear;
            descriptor.address_u = gpu::address_mode::clamp_edge;
            descriptor.address_v = gpu::address_mode::clamp_edge;
            descriptor.address_w = gpu::address_mode::clamp_edge;
            return gpu.create_texture(descriptor);
        };
        // The atlas also takes baked captures by upload and gives captures
        // back to a tool by readback.
        m_atlas = make_texture(gpu::texture_dimension::d2_array,
                               m_schedule.layers(),
                               m_atlas_mips,
                               gpu::texture_usage_sampled | gpu::texture_usage_storage | gpu::texture_usage_copy_src |
                                   gpu::texture_usage_copy_dst);
        m_layer_captures.resize(m_schedule.layers());
        if (m_atlas.valid())
        {
            gpu.set_debug_name(m_atlas, "reflection probe atlas");
        }

        if (!plan_render_features(gpu).runs(render_feature::reflection_probes))
        {
            LOG_INF("reflection probes: the device has no compute; no probe is captured");
            return;
        }
        m_cube = make_texture(
            gpu::texture_dimension::cube, 6, m_cube_mips, gpu::texture_usage_sampled | gpu::texture_usage_storage);
        if (!m_atlas.valid() || !m_cube.valid())
        {
            LOG_ERR("reflection probes: could not create the %ux%u atlas and capture cube", m_resolution, m_resolution);
            return;
        }
        gpu.set_debug_name(m_cube, "reflection probe capture");

        const auto make =
            [&](pipeline_set& set, const char* path, std::initializer_list<gpu::bind_group_layout_entry> entries)
        {
            gpu::shader_module_descriptor shader_descriptor{};
            shader_descriptor.stage = gpu::shader_stage::compute;
            shader_descriptor.code =
                gpu::compile_library_shader(path, gpu::shader_stage::compute, {}, gpu.shader_code_target());
            set.shader = gpu.create_shader_module(shader_descriptor);
            gpu::bind_group_layout_descriptor layout_descriptor{};
            layout_descriptor.entries.assign(entries.begin(), entries.end());
            set.layout = gpu.create_bind_group_layout(layout_descriptor);
            gpu::compute_pipeline_descriptor pipeline_descriptor{};
            pipeline_descriptor.compute_shader = set.shader;
            pipeline_descriptor.bind_group_layouts.push_back(set.layout);
            set.pipeline = gpu.create_compute_pipeline(pipeline_descriptor);
            return set.pipeline.valid();
        };

        gpu::bind_group_layout_entry cube_source = compute_entry(0, gpu::binding_kind::texture);
        cube_source.dimension = gpu::texture_dimension::cube;
        const bool built = make(m_store,
                                "passes/reflection_probe_store.hlsl",
                                {compute_entry(0, gpu::binding_kind::uniform_buffer),
                                 compute_entry(1, gpu::binding_kind::texture),
                                 compute_entry(2, gpu::binding_kind::storage_texture)}) &&
                           make(m_downsample,
                                "passes/reflection_probe_downsample.hlsl",
                                {compute_entry(0, gpu::binding_kind::storage_texture, gpu::storage_access::read_only),
                                 compute_entry(1, gpu::binding_kind::storage_texture)}) &&
                           make(m_prefilter,
                                "passes/reflection_probe_prefilter.hlsl",
                                {cube_source,
                                 compute_entry(1, gpu::binding_kind::storage_texture),
                                 compute_entry(2, gpu::binding_kind::uniform_buffer)});
        if (!built)
        {
            LOG_ERR("reflection probes: could not build the capture pipelines; no probe is captured");
            return;
        }

        // The downsample and prefilter groups depend on nothing that
        // changes: build them once.
        for (uint32_t level = 1; level < m_cube_mips; ++level)
        {
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_downsample.layout;
            descriptor.entries.push_back(storage_slot(0, m_cube, level - 1));
            descriptor.entries.push_back(storage_slot(1, m_cube, level));
            m_downsample_groups.push_back(gpu.create_bind_group(descriptor));
        }
        for (uint32_t level = 0; level < m_atlas_mips; ++level)
        {
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_prefilter.layout;
            descriptor.entries.push_back(texture_slot(0, m_cube));
            descriptor.entries.push_back(storage_slot(1, m_atlas, level));
            descriptor.entries.push_back(params_slot(gpu, 2, prefilter_params_size));
            m_prefilter_groups.push_back(gpu.create_bind_group(descriptor));
        }
        m_supported = true;
    }

    reflection_probe_atlas::~reflection_probe_atlas()
    {
        auto& gpu = *m_device;
        release_store_group();
        for (std::vector<gpu::bind_group>* groups : {&m_downsample_groups, &m_prefilter_groups})
        {
            for (const gpu::bind_group group : *groups)
            {
                if (group.valid())
                {
                    gpu.destroy(group);
                }
            }
            groups->clear();
        }
        release_pipeline(m_prefilter);
        release_pipeline(m_downsample);
        release_pipeline(m_store);
        for (gpu::texture* texture : {&m_cube, &m_atlas})
        {
            if (texture->valid())
            {
                gpu.destroy(*texture);
                *texture = {};
            }
        }
        if (m_probes.valid())
        {
            gpu.destroy(m_probes);
            m_probes = {};
        }
    }

    void reflection_probe_atlas::release_pipeline(pipeline_set& set)
    {
        auto& gpu = *m_device;
        if (set.pipeline.valid())
        {
            gpu.destroy(set.pipeline);
        }
        if (set.layout.valid())
        {
            gpu.destroy(set.layout);
        }
        if (set.shader.valid())
        {
            gpu.destroy(set.shader);
        }
        set = pipeline_set{};
    }

    void reflection_probe_atlas::release_store_group()
    {
        if (m_store_group.valid())
        {
            m_device->destroy(m_store_group);
        }
        m_store_group = {};
        m_store_source = {};
    }

    void reflection_probe_atlas::update(const render_world& world)
    {
        // The schedule follows every probe the world holds; the ones with a
        // captured layer are packed for the frame.
        std::vector<reflection_probe_state> states;
        const std::span<const reflection_probe_proxy> probes = world.reflection_probes();
        states.reserve(probes.size());
        for (std::size_t position = 0; position < probes.size(); ++position)
        {
            states.push_back({world.reflection_probe_at(position),
                              probes[position].revision,
                              probes[position].enabled,
                              takes_capture(probes[position])});
        }
        m_schedule.update(states);
        upload_baked(world);

        m_entries.clear();
        for (std::size_t position = 0; position < probes.size(); ++position)
        {
            const reflection_probe_proxy_handle handle = world.reflection_probe_at(position);
            const std::optional<uint32_t> layer = m_schedule.layer_of(handle);
            if (layer.has_value() && m_schedule.ready(handle))
            {
                m_entries.push_back({&probes[position], *layer});
            }
        }
        pack_reflection_probes(m_entries, m_packed);
        m_entries.clear();

        m_capture = m_supported ? m_schedule.next() : std::nullopt;
        if (!m_capture.has_value())
        {
            return;
        }
        const reflection_probe_proxy* probe = world.reflection_probe(m_capture->probe);
        if (probe == nullptr)
        {
            m_capture.reset();
            return;
        }

        // The capture camera: at the probe's centre, its forward the face's
        // direction and its up across the face (the camera looks along its
        // world +X with +Z up, view_matrix_from_world).
        const float* pose = probe->world.data();
        const vec3 centre{pose[12], pose[13], pose[14]};
        const face_frame& frame = face_frames[m_capture->face];
        const vec3 side = core::math::cross(frame.up, frame.forward);
        core::math::mat4 camera_world{1.0f};
        float* m = camera_world.data();
        const vec3 columns[4] = {frame.forward, side, frame.up, centre};
        for (int column = 0; column < 4; ++column)
        {
            m[column * 4 + 0] = columns[column].x;
            m[column * 4 + 1] = columns[column].y;
            m[column * 4 + 2] = columns[column].z;
        }

        camera_proxy camera{};
        camera.world = camera_world;
        camera.view = view_matrix_from_world(camera_world);
        camera.projection = core::math::perspective_reversed(core::math::pi * 0.5f, 1.0f, capture_near, capture_far);
        m_capture_view_projection = camera.projection * camera.view;
        camera.frustum = core::math::frustum::from_view_projection(m_capture_view_projection);
        camera.culling_mask = layer_all & ~layer_editor;
        m_capture_camera = camera;
    }

    bool reflection_probe_atlas::takes_capture(const reflection_probe_proxy& probe)
    {
        if (probe.capture == nullptr || !m_atlas.valid())
        {
            return false;
        }
        if (probe.capture->base_level_for(m_resolution, m_atlas_mips).has_value())
        {
            return true;
        }
        if (m_misfits.insert(probe.capture.get()).second)
        {
            LOG_WRN("reflection probes: a baked capture %u texels across with %zu levels does not fit an atlas of "
                    "%u texels and %u levels; the probe is captured at run time",
                    probe.capture->resolution(),
                    probe.capture->levels.size(),
                    m_resolution,
                    m_atlas_mips);
        }
        return false;
    }

    void reflection_probe_atlas::upload_baked(const render_world& world)
    {
        const std::span<const reflection_probe_proxy> probes = world.reflection_probes();
        for (std::size_t position = 0; position < probes.size(); ++position)
        {
            const reflection_probe_proxy& probe = probes[position];
            const reflection_probe_proxy_handle handle = world.reflection_probe_at(position);
            const std::optional<uint32_t> layer = m_schedule.layer_of(handle);
            if (!layer.has_value() || !takes_capture(probe))
            {
                continue;
            }
            // A layer already holding this capture keeps it.
            if (m_layer_captures[*layer] == probe.capture && m_schedule.ready(handle))
            {
                continue;
            }
            const std::size_t base = *probe.capture->base_level_for(m_resolution, m_atlas_mips);
            bool written = true;
            for (uint32_t mip = 0; mip < m_atlas_mips && written; ++mip)
            {
                const assets::reflection_capture_level& level = probe.capture->levels[base + mip];
                gpu::texture_write_region region{};
                region.mip_level = mip;
                region.layer = *layer;
                region.width = level.size;
                region.height = level.size;
                written = m_device->write_texture_region(
                    m_atlas, region, level.texels.data(), level.texels.size() * sizeof(std::uint16_t));
            }
            if (!written)
            {
                LOG_ERR("reflection probes: could not upload a baked capture into layer %u", *layer);
                continue;
            }
            m_layer_captures[*layer] = probe.capture;
            m_schedule.baked_uploaded(handle);
        }
    }

    std::optional<assets::reflection_capture>
    reflection_probe_atlas::read_capture(reflection_probe_proxy_handle probe) const
    {
        const std::optional<uint32_t> layer = m_schedule.layer_of(probe);
        if (!layer.has_value() || !m_schedule.ready(probe) || !m_atlas.valid())
        {
            return std::nullopt;
        }
        assets::reflection_capture capture;
        for (uint32_t mip = 0; mip < m_atlas_mips; ++mip)
        {
            assets::reflection_capture_level level;
            level.size = std::max(m_resolution >> mip, 1u);
            level.texels.resize(static_cast<std::size_t>(level.size) * level.size * 4);
            gpu::texture_copy_region region{};
            region.mip_level = mip;
            region.layer = *layer;
            region.width = level.size;
            region.height = level.size;
            if (!m_device->read_texture(
                    m_atlas, region, level.texels.data(), level.texels.size() * sizeof(std::uint16_t)))
            {
                return std::nullopt;
            }
            capture.levels.push_back(std::move(level));
        }
        return capture;
    }

    void reflection_probe_atlas::upload()
    {
        m_probe_count = static_cast<uint32_t>(m_packed.size());
        if (m_probe_count != 0 && m_probes.valid())
        {
            m_device->write_buffer(m_probes, m_packed.data(), m_packed.size() * sizeof(gpu_reflection_probe));
        }
    }

    void reflection_probe_atlas::record_capture(gpu::command_encoder& encoder, gpu::texture scene_color)
    {
        if (!m_capture.has_value() || !m_supported || !scene_color.valid())
        {
            return;
        }
        auto& gpu = *m_device;
        const reflection_probe_capture capture = *m_capture;

        if (scene_color != m_store_source || !m_store_group.valid())
        {
            release_store_group();
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_store.layout;
            descriptor.entries.push_back(params_slot(gpu, 0, store_params_size));
            descriptor.entries.push_back(texture_slot(1, scene_color));
            descriptor.entries.push_back(storage_slot(2, m_cube, 0));
            m_store_group = gpu.create_bind_group(descriptor);
            m_store_source = scene_color;
        }

        std::array<uint8_t, store_params_size> store_params{};
        std::memcpy(store_params.data(), m_capture_view_projection.data(), sizeof(core::math::mat4));
        const uint32_t face = capture.face;
        std::memcpy(store_params.data() + sizeof(core::math::mat4), &face, sizeof(face));
        const uint32_t store_offset = gpu::upload(gpu, store_params.data(), store_params.size()).dynamic_offset();

        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(m_store.pipeline);
            pass->set_bind_group(0, m_store_group, {&store_offset, 1});
            pass->dispatch(groups(m_resolution), groups(m_resolution), 1);
            pass->end();
        }

        if (capture.last_face())
        {
            // The cube's chain, each level from the one above it.
            for (uint32_t level = 1; level < m_cube_mips; ++level)
            {
                const uint32_t size = std::max(m_resolution >> level, 1u);
                auto pass = encoder.begin_compute_pass();
                pass->set_pipeline(m_downsample.pipeline);
                pass->set_bind_group(0, m_downsample_groups[level - 1]);
                pass->dispatch(groups(size), groups(size), reflection_probe_faces);
                pass->end();
            }
            // The probe's layer, each mip for its roughness.
            for (uint32_t level = 0; level < m_atlas_mips; ++level)
            {
                const float roughness =
                    m_atlas_mips > 1 ? static_cast<float>(level) / static_cast<float>(m_atlas_mips - 1) : 0.0f;
                const std::array<float, 4> params{
                    roughness, static_cast<float>(capture.layer), prefilter_samples, static_cast<float>(m_resolution)};
                const uint32_t offset = gpu::upload(gpu, params.data(), sizeof(params)).dynamic_offset();
                const uint32_t size = std::max(m_resolution >> level, 1u);
                auto pass = encoder.begin_compute_pass();
                pass->set_pipeline(m_prefilter.pipeline);
                pass->set_bind_group(0, m_prefilter_groups[level], {&offset, 1});
                pass->dispatch(groups(size), groups(size), 1);
                pass->end();
            }
        }
        m_schedule.captured(capture);
        m_capture.reset();
    }

    reflection_probe_data reflection_probe_atlas::data() const noexcept
    {
        reflection_probe_data probes{};
        probes.atlas = m_atlas;
        probes.probes = m_probes;
        probes.count = m_probe_count;
        probes.mips = m_atlas_mips;
        return probes;
    }
} // namespace rendering_engine
