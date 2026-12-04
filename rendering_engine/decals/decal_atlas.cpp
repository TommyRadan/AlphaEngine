// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/decals/decal_atlas.hpp>

#include <algorithm>
#include <bit>

#include <core/log.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/resources/texture_asset.hpp>

namespace rendering_engine
{
    namespace
    {
        // The array's format: sRGB, so the albedo filters in linear light
        // and the linear maps round-trip through the encoding.
        constexpr gpu::texture_format array_format = gpu::texture_format::rgba8_srgb;

        // The layers of the array one set of maps takes: albedo, normal,
        // surface.
        constexpr uint32_t layers_per_set = 3;

        // The constant each missing map is drawn as: white of full
        // coverage, a flat tangent-space normal, and a surface map of ones,
        // which leaves the decal's roughness and metalness as they are.
        constexpr std::array<std::array<uint8_t, 4>, 3> constant_texels{std::array<uint8_t, 4>{255, 255, 255, 255},
                                                                        std::array<uint8_t, 4>{128, 128, 255, 255},
                                                                        std::array<uint8_t, 4>{255, 255, 255, 255}};

        uint32_t clamp_layer_size(uint32_t size) noexcept
        {
            const uint32_t clamped = std::clamp(size, decal_atlas::min_layer_size, decal_atlas::max_layer_size);
            return std::bit_floor(clamped);
        }
    } // namespace

    decal_atlas::decal_atlas(gpu::device& device, uint32_t layer_size)
        : m_device(&device), m_layer_size(clamp_layer_size(layer_size)),
          m_mip_count(gpu::full_mip_chain_length(m_layer_size, m_layer_size))
    {
        auto& gpu = *m_device;

        for (size_t map = 0; map < m_constants.size(); ++map)
        {
            gpu::texture_descriptor descriptor{};
            descriptor.format = map == 0 ? gpu::texture_format::rgba8_srgb : gpu::texture_format::rgba8_unorm;
            descriptor.width = 1;
            descriptor.height = 1;
            m_constants[map] = gpu.create_texture(descriptor);
            gpu.write_texture(m_constants[map], constant_texels[map].data(), constant_texels[map].size());
        }

        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_fragment_shader =
            gpu::create_library_shader_module(gpu, "passes/decal_atlas.hlsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vertex_descriptor{};
        vertex_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vertex_descriptor.usage = gpu::buffer_usage_vertex;
        vertex_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vertex_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vertex_descriptor);

        // The source map, read through its own sampling state.
        gpu::bind_group_layout_descriptor layout_descriptor{};
        layout_descriptor.entries.push_back({0, gpu::binding_kind::texture});
        m_layout = gpu.create_bind_group_layout(layout_descriptor);

        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

        gpu::pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.vertex_shader = m_vertex_shader;
        pipeline_descriptor.fragment_shader = m_fragment_shader;
        pipeline_descriptor.vertex_buffers.push_back(vertex_layout);
        pipeline_descriptor.depth.test_enabled = false;
        pipeline_descriptor.depth.write_enabled = false;
        pipeline_descriptor.depth.compare = gpu::compare_function::always;
        pipeline_descriptor.blend.enabled = false;
        pipeline_descriptor.rasterizer.cull = gpu::cull_mode::none;
        pipeline_descriptor.bind_group_layouts.push_back(m_layout);
        gpu::attachment_formats formats{};
        formats.color_count = 1;
        formats.color[0] = array_format;
        pipeline_descriptor.attachments = {formats};
        m_pipeline = gpu.create_pipeline(pipeline_descriptor);
    }

    decal_atlas::~decal_atlas()
    {
        auto& gpu = *m_device;
        release_arrays();
        for (gpu::texture constant : m_constants)
        {
            if (constant.valid())
            {
                gpu.destroy(constant);
            }
        }
        if (m_pipeline.valid())
        {
            gpu.destroy(m_pipeline);
        }
        if (m_layout.valid())
        {
            gpu.destroy(m_layout);
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
        }
        if (m_fragment_shader.valid())
        {
            gpu.destroy(m_fragment_shader);
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
        }
    }

    bool decal_atlas::resolve(const decal_proxy& proxy, uint64_t frame, frame_decal& out)
    {
        const decal_settings& settings = proxy.settings;
        const std::array<const std::shared_ptr<texture_asset>*, 3> maps{
            &settings.albedo_map, &settings.normal_map, &settings.surface_map};
        constexpr std::array<uint32_t, 3> map_bits{decal_map_albedo, decal_map_normal, decal_map_surface};

        decal_atlas_key key{};
        std::array<uint64_t, 3> versions{};
        uint32_t present = 0;
        for (size_t map = 0; map < maps.size(); ++map)
        {
            const texture_asset* asset = maps[map]->get();
            if (asset == nullptr || asset->state == texture_asset::load_state::failed)
            {
                continue;
            }
            if (!asset->is_ready() || !asset->texture.valid())
            {
                return false;
            }
            key.maps[map] = asset;
            versions[map] = asset->generation;
            present |= map_bits[map];
        }

        const uint32_t set = m_layers.acquire(key, versions, frame);
        if (set >= m_held.size())
        {
            m_held.resize(set + 1);
        }
        for (size_t map = 0; map < maps.size(); ++map)
        {
            m_held[set][map] = key.maps[map] != nullptr ? *maps[map] : nullptr;
        }
        out.proxy = &proxy;
        out.layer = set * layers_per_set;
        out.maps = present;
        return true;
    }

    void decal_atlas::update(gpu::command_encoder& encoder, uint64_t frame)
    {
        m_freed.clear();
        m_layers.retire(frame, idle_frames, m_freed);
        for (uint32_t set : m_freed)
        {
            m_held[set] = {};
        }
        m_held.resize(m_layers.layer_count());

        const uint32_t needed = m_layers.layer_count();
        if (needed > m_capacity)
        {
            create_arrays(std::bit_ceil(std::max(needed, 4u)));
            m_layers.mark_all_dirty();
        }

        m_layers.take_dirty(m_dirty);
        if (m_dirty.empty() || m_capacity == 0)
        {
            return;
        }
        encoder.push_debug_group("decal atlas");
        for (uint32_t set : m_dirty)
        {
            draw_set(encoder, set);
        }
        encoder.pop_debug_group();
    }

    void decal_atlas::release_arrays()
    {
        auto& gpu = *m_device;
        for (gpu::render_target target : m_targets)
        {
            if (target.valid())
            {
                gpu.destroy(target);
            }
        }
        m_targets.clear();
        if (m_array.valid())
        {
            gpu.destroy(m_array);
        }
        m_array = {};
        m_capacity = 0;
    }

    void decal_atlas::create_arrays(uint32_t capacity)
    {
        auto& gpu = *m_device;
        release_arrays();
        const uint32_t layers = capacity * layers_per_set;
        gpu::texture_descriptor descriptor{};
        descriptor.dimension = gpu::texture_dimension::d2_array;
        descriptor.format = array_format;
        descriptor.width = m_layer_size;
        descriptor.height = m_layer_size;
        descriptor.array_layers = layers;
        descriptor.mipmaps = true;
        descriptor.mipmap_filter = gpu::mipmap_mode::linear;
        descriptor.address_u = gpu::address_mode::clamp_edge;
        descriptor.address_v = gpu::address_mode::clamp_edge;
        descriptor.address_w = gpu::address_mode::clamp_edge;
        descriptor.anisotropic = true;
        descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_render_attachment;
        m_array = gpu.create_texture(descriptor);
        gpu.set_debug_name(m_array, "decal atlas");

        m_targets.reserve(static_cast<size_t>(layers) * m_mip_count);
        for (uint32_t layer = 0; layer < layers; ++layer)
        {
            for (uint32_t level = 0; level < m_mip_count; ++level)
            {
                gpu::render_target_descriptor target{};
                target.width = std::max(m_layer_size >> level, 1u);
                target.height = target.width;
                target.with_depth = false;
                gpu::attachment_desc attachment{};
                attachment.format = array_format;
                attachment.texture = m_array;
                attachment.mip_level = level;
                attachment.layer = layer;
                target.color.push_back(attachment);
                m_targets.push_back(gpu.create_render_target(target));
            }
        }
        m_capacity = capacity;
        LOG_DBG("Rendering Engine: decal atlas of %u sets of maps of %u x %u", capacity, m_layer_size, m_layer_size);
    }

    void decal_atlas::draw_set(gpu::command_encoder& encoder, uint32_t set)
    {
        auto& gpu = *m_device;
        for (uint32_t map = 0; map < layers_per_set; ++map)
        {
            gpu::bind_group_descriptor group_descriptor{};
            group_descriptor.layout = m_layout;
            const texture_asset* asset = m_held[set][map].get();
            gpu::binding_value value{};
            value.binding = 0;
            value.kind = gpu::binding_kind::texture;
            value.texture_value = m_constants[map];
            if (asset != nullptr)
            {
                value.texture_value = asset->texture;
            }
            group_descriptor.entries.push_back(value);
            const gpu::bind_group group = gpu.create_bind_group(group_descriptor);

            // Each level is drawn from the source: the fullscreen triangle's
            // texture coordinates step one texel of the level per pixel, so
            // the source's own mip chain filters it down to the level's size.
            const uint32_t layer = set * layers_per_set + map;
            for (uint32_t level = 0; level < m_mip_count; ++level)
            {
                gpu::render_pass_descriptor descriptor{};
                descriptor.target = m_targets[static_cast<size_t>(layer) * m_mip_count + level];
                descriptor.use_depth = false;
                descriptor.color[0].load = gpu::load_op::dont_care;
                auto pass = encoder.begin_render_pass(descriptor);
                pass->set_pipeline(m_pipeline);
                pass->set_bind_group(0, group);
                pass->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
                pass->draw(3);
                pass->end();
            }

            // Released once the frame that draws with it has retired.
            gpu.destroy(group);
        }
    }
} // namespace rendering_engine
