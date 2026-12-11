// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/path_tracing_map_array.hpp>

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
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>

namespace rendering_engine
{
    namespace
    {
        // The array's format: sRGB, so the colour maps filter in linear
        // light and the linear maps round-trip through the encoding.
        constexpr gpu::texture_format array_format = gpu::texture_format::rgba8_srgb;
    } // namespace

    uint32_t path_tracing_map_layers::acquire(uint64_t key, uint64_t frame)
    {
        if (const auto found = m_layer_of.find(key); found != m_layer_of.end())
        {
            m_entries[found->second].last_used = frame;
            return found->second;
        }
        uint32_t layer = 0;
        while (layer < m_entries.size() && m_entries[layer].key != 0)
        {
            ++layer;
        }
        if (layer >= m_max_layers)
        {
            return no_layer;
        }
        if (layer == m_entries.size())
        {
            m_entries.emplace_back();
        }
        m_entries[layer] = entry{key, frame, true};
        m_layer_of.emplace(key, layer);
        return layer;
    }

    void path_tracing_map_layers::retire(uint64_t frame, uint64_t max_idle, std::vector<uint32_t>& freed)
    {
        for (uint32_t layer = 0; layer < m_entries.size(); ++layer)
        {
            entry& held = m_entries[layer];
            if (held.key != 0 && frame > held.last_used && frame - held.last_used > max_idle)
            {
                m_layer_of.erase(held.key);
                held = entry{};
                freed.push_back(layer);
            }
        }
        while (!m_entries.empty() && m_entries.back().key == 0)
        {
            m_entries.pop_back();
        }
    }

    void path_tracing_map_layers::mark_all_dirty() noexcept
    {
        for (entry& held : m_entries)
        {
            held.dirty = held.key != 0;
        }
    }

    void path_tracing_map_layers::take_dirty(std::vector<uint32_t>& out)
    {
        out.clear();
        for (uint32_t layer = 0; layer < m_entries.size(); ++layer)
        {
            if (m_entries[layer].dirty)
            {
                out.push_back(layer);
                m_entries[layer].dirty = false;
            }
        }
    }

    uint32_t path_tracing_map_layers::layer_count() const noexcept
    {
        return static_cast<uint32_t>(m_entries.size());
    }

    uint64_t path_tracing_map_layers::key(uint32_t layer) const noexcept
    {
        return layer < m_entries.size() ? m_entries[layer].key : 0;
    }

    uint64_t path_tracing_map_key(gpu::texture texture, const assets::texture_sampler& sampling) noexcept
    {
        // FNV-1a over the handle and the sampling's fields; never 0, which
        // marks a free layer.
        uint64_t hash = 14695981039346656037ull;
        const auto mix = [&hash](uint64_t value)
        {
            for (int byte = 0; byte < 8; ++byte)
            {
                hash ^= (value >> (8 * byte)) & 0xffu;
                hash *= 1099511628211ull;
            }
        };
        mix(texture.id);
        mix(static_cast<uint64_t>(sampling.wrap_u) | (static_cast<uint64_t>(sampling.wrap_v) << 8u) |
            (static_cast<uint64_t>(sampling.mag_filter) << 16u) | (static_cast<uint64_t>(sampling.min_filter) << 24u) |
            (static_cast<uint64_t>(sampling.mip_filter) << 32u));
        return hash != 0 ? hash : 1;
    }

    path_tracing_map_array::path_tracing_map_array(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;
        // The decal atlas's resampling draw, which reads the source through
        // the sampler its group binds over the fullscreen triangle.
        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_fragment_shader =
            gpu::create_library_shader_module(gpu, "passes/decal_atlas.hlsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vertex_descriptor{};
        vertex_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vertex_descriptor.usage = gpu::buffer_usage_vertex;
        vertex_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vertex_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vertex_descriptor);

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
        if (m_vertex_shader.valid() && m_fragment_shader.valid() && m_vertex_buffer.valid() && m_layout.valid())
        {
            m_pipeline = gpu.create_pipeline(pipeline_descriptor);
        }
        // An array before any map needs one, so the tracer always has one to
        // bind: its layers are read only once a map is drawn into them.
        create_array(min_capacity);
    }

    path_tracing_map_array::~path_tracing_map_array()
    {
        auto& gpu = *m_device;
        release_targets();
        if (m_array.valid())
        {
            gpu.destroy(m_array);
        }
        for (const auto& [sampling, sampler] : m_samplers)
        {
            gpu.destroy(sampler);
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
        for (gpu::shader_module shader : {m_fragment_shader, m_vertex_shader})
        {
            if (shader.valid())
            {
                gpu.destroy(shader);
            }
        }
    }

    uint32_t
    path_tracing_map_array::resolve(gpu::texture texture, const assets::texture_sampler& sampling, uint64_t frame)
    {
        const uint32_t layer = m_layers.acquire(path_tracing_map_key(texture, sampling), frame);
        if (layer == path_tracing_map_layers::no_layer)
        {
            if (!m_full_logged)
            {
                LOG_WRN("path tracer: the map array holds at most %u maps; the hits read the factors of the rest",
                        max_layers);
                m_full_logged = true;
            }
            return layer;
        }
        if (layer >= m_sources.size())
        {
            m_sources.resize(layer + 1);
        }
        m_sources[layer] = source{texture, sampling};
        // A layer past an array the device would not grow to is never drawn.
        return m_grow_failed && layer >= m_capacity ? path_tracing_map_layers::no_layer : layer;
    }

    void path_tracing_map_array::update(uint64_t frame)
    {
        m_freed.clear();
        m_layers.retire(frame, idle_frames, m_freed);
        if (m_layers.layer_count() > m_capacity && !m_grow_failed)
        {
            // A new array draws every live layer again, so it keeps only the
            // layers this frame asked for: another's texture may be gone.
            m_layers.retire(frame, 0, m_freed);
            const uint32_t needed = m_layers.layer_count();
            if (create_array(std::min(std::bit_ceil(std::max(needed, min_capacity)), max_layers)))
            {
                m_layers.mark_all_dirty();
            }
        }
    }

    gpu::sampler path_tracing_map_array::sampler_for(const assets::texture_sampler& sampling)
    {
        for (const auto& [held, sampler] : m_samplers)
        {
            if (held == sampling)
            {
                return sampler;
            }
        }
        // The map's own filtering and wrap at the layer's single level, with
        // no anisotropy or bias, which a draw of one texel per pixel needs
        // neither of.
        const gpu::sampler sampler =
            m_device->create_sampler(standard_material::map_sampler_descriptor(sampling, 1.0f, 0.0f));
        if (sampler.valid())
        {
            m_samplers.emplace_back(sampling, sampler);
        }
        return sampler;
    }

    void path_tracing_map_array::draw(gpu::command_encoder& encoder)
    {
        m_layers.take_dirty(m_dirty);
        if (m_dirty.empty() || m_capacity == 0 || !m_pipeline.valid())
        {
            return;
        }
        auto& gpu = *m_device;
        encoder.push_debug_group("path tracer map array");
        for (const uint32_t layer : m_dirty)
        {
            if (layer >= m_capacity || layer >= m_sources.size())
            {
                continue;
            }
            const source& from = m_sources[layer];
            gpu::bind_group_descriptor group_descriptor{};
            group_descriptor.layout = m_layout;
            gpu::binding_value texture_value{};
            texture_value.binding = 0;
            texture_value.kind = gpu::binding_kind::texture;
            texture_value.texture_value = from.texture;
            group_descriptor.entries.push_back(texture_value);
            // Read through the map's own sampling, in place of the texture's.
            if (const gpu::sampler sampler = sampler_for(from.sampling); sampler.valid())
            {
                gpu::binding_value sampler_value{};
                sampler_value.binding = 0;
                sampler_value.kind = gpu::binding_kind::sampler;
                sampler_value.sampler_value = sampler;
                group_descriptor.entries.push_back(sampler_value);
            }
            const gpu::bind_group group = gpu.create_bind_group(group_descriptor);
            if (!group.valid())
            {
                continue;
            }
            // The fullscreen triangle's texture coordinates step one texel
            // of the layer per pixel, so the source's own mip chain filters
            // it down to the layer's size.
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_targets[layer];
            descriptor.use_depth = false;
            descriptor.color[0].load = gpu::load_op::dont_care;
            auto pass = encoder.begin_render_pass(descriptor);
            pass->set_pipeline(m_pipeline);
            pass->set_bind_group(0, group);
            pass->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
            pass->draw(3);
            pass->end();
            // Released once the frame that draws with it has retired.
            gpu.destroy(group);
        }
        encoder.pop_debug_group();
    }

    void path_tracing_map_array::release_targets()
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
    }

    bool path_tracing_map_array::create_array(uint32_t capacity)
    {
        auto& gpu = *m_device;
        gpu::texture_descriptor descriptor{};
        descriptor.dimension = gpu::texture_dimension::d2_array;
        descriptor.format = array_format;
        descriptor.width = layer_size;
        descriptor.height = layer_size;
        descriptor.array_layers = capacity;
        // Read at the nearest texel: the kernel wraps the coordinates itself.
        descriptor.min_filter = gpu::filter_mode::nearest;
        descriptor.mag_filter = gpu::filter_mode::nearest;
        descriptor.address_u = gpu::address_mode::clamp_edge;
        descriptor.address_v = gpu::address_mode::clamp_edge;
        descriptor.address_w = gpu::address_mode::clamp_edge;
        descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_render_attachment;
        const gpu::texture array = gpu.create_texture(descriptor);
        if (!array.valid())
        {
            // The array held before stays; the maps past it read as unbound.
            LOG_ERR("path tracer: could not create a map array of %u layers; the maps past %u read as unbound",
                    capacity,
                    m_capacity);
            m_grow_failed = true;
            return false;
        }
        release_targets();
        if (m_array.valid())
        {
            gpu.destroy(m_array);
        }
        m_array = array;
        gpu.set_debug_name(m_array, "path tracer map array");
        m_targets.reserve(capacity);
        for (uint32_t layer = 0; layer < capacity; ++layer)
        {
            gpu::render_target_descriptor target{};
            target.width = layer_size;
            target.height = layer_size;
            target.with_depth = false;
            gpu::attachment_desc attachment{};
            attachment.format = array_format;
            attachment.texture = m_array;
            attachment.layer = layer;
            target.color.push_back(attachment);
            m_targets.push_back(gpu.create_render_target(target));
        }
        m_capacity = capacity;
        LOG_DBG("path tracer: map array of %u layers of %u x %u", capacity, layer_size, layer_size);
        return true;
    }
} // namespace rendering_engine
