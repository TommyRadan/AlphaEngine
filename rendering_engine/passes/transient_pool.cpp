// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/transient_pool.hpp>

#include <algorithm>
#include <numeric>

#include <core/log.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/passes/transient_aliasing.hpp>

namespace rendering_engine
{
    namespace
    {
        // The texture of a transient: a single-level 2D image that can be
        // attached and sampled, sampled as a render target's own
        // attachment is (linear, clamped edges).
        gpu::texture_descriptor transient_descriptor(const transient_texture_desc& desc,
                                                     uint32_t render_width,
                                                     uint32_t render_height,
                                                     uint32_t output_width,
                                                     uint32_t output_height)
        {
            const uint32_t width = desc.output ? output_width : render_width;
            const uint32_t height = desc.output ? output_height : render_height;
            gpu::texture_descriptor td{};
            td.dimension = gpu::texture_dimension::d2;
            td.format = desc.format;
            td.width = desc.extent(width);
            td.height = desc.extent(height);
            td.mipmaps = false;
            td.usage = gpu::texture_usage_default | gpu::texture_usage_render_attachment;
            td.min_filter = gpu::filter_mode::linear;
            td.mag_filter = gpu::filter_mode::linear;
            td.mipmap_filter = gpu::mipmap_mode::none;
            td.address_u = gpu::address_mode::clamp_edge;
            td.address_v = gpu::address_mode::clamp_edge;
            td.address_w = gpu::address_mode::clamp_edge;
            return td;
        }
    } // namespace

    bool transient_pool::update(gpu::device& device,
                                std::span<const graph_transient> transients,
                                uint32_t render_width,
                                uint32_t render_height,
                                uint32_t output_width,
                                uint32_t output_height)
    {
        if (render_width == m_render_width && render_height == m_render_height && output_width == m_output_width &&
            output_height == m_output_height &&
            std::equal(transients.begin(), transients.end(), m_declared.begin(), m_declared.end()))
        {
            return false;
        }
        release(device);
        m_declared.assign(transients.begin(), transients.end());
        m_render_width = render_width;
        m_render_height = render_height;
        m_output_width = output_width;
        m_output_height = output_height;
        if (render_width == 0 || render_height == 0 || output_width == 0 || output_height == 0 || transients.empty())
        {
            return true;
        }

        std::vector<gpu::texture_descriptor> descriptors;
        std::vector<alias_request> requests;
        descriptors.reserve(transients.size());
        requests.reserve(transients.size());
        for (const graph_transient& t : transients)
        {
            descriptors.push_back(
                transient_descriptor(t.desc, render_width, render_height, output_width, output_height));
            const gpu::texture_memory_requirements memory = device.texture_memory(descriptors.back());
            requests.push_back(
                {t.first, t.last, memory.size, std::max<uint64_t>(memory.alignment, 1), memory.memory_type_bits});
        }
        const alias_plan plan = plan_aliasing(requests);

        for (const alias_heap& heap : plan.heaps)
        {
            m_heaps.push_back(device.create_memory_heap({heap.size, heap.alignment, heap.memory_type_bits}));
            m_heap_sizes.push_back(heap.size);
        }
        for (size_t i = 0; i < transients.size(); ++i)
        {
            const alias_placement& place = plan.placements[i];
            gpu::texture_descriptor td = descriptors[i];
            // A heap that could not be allocated leaves its textures with
            // memory of their own.
            if (requests[i].size != 0 && m_heaps[place.heap].valid())
            {
                td.heap = m_heaps[place.heap];
                td.heap_offset = place.offset;
            }
            entry e{};
            e.name = transients[i].name;
            e.desc = transients[i].desc;
            e.first = transients[i].first;
            e.last = transients[i].last;
            e.width = td.width;
            e.height = td.height;
            e.texture = device.create_texture(td);
            e.heap = place.heap;
            e.offset = place.offset;
            e.size = requests[i].size;
            if (e.texture.valid())
            {
                device.set_debug_name(e.texture, e.name.c_str());
            }
            else
            {
                LOG_ERR(
                    "transient_pool: transient '%s' (%ux%u) could not be created", e.name.c_str(), td.width, td.height);
            }
            m_entries.push_back(std::move(e));
        }
        LOG_INF("transient_pool: %zu transients at %ux%u (output %ux%u) in %zu heaps, %.2f MiB (%.2f MiB without "
                "aliasing)",
                m_entries.size(),
                render_width,
                render_height,
                output_width,
                output_height,
                m_heaps.size(),
                static_cast<double>(allocated_bytes()) / (1024.0 * 1024.0),
                static_cast<double>(unaliased_bytes()) / (1024.0 * 1024.0));
        return true;
    }

    gpu::texture transient_pool::texture(std::string_view name) const noexcept
    {
        for (const entry& e : m_entries)
        {
            if (e.name == name)
            {
                return e.texture;
            }
        }
        return {};
    }

    const transient_pool::entry* transient_pool::find(std::string_view name) const noexcept
    {
        for (const entry& e : m_entries)
        {
            if (e.name == name)
            {
                return &e;
            }
        }
        return nullptr;
    }

    void transient_pool::release(gpu::device& device)
    {
        // Textures first: they live in the heaps.
        for (const entry& e : m_entries)
        {
            if (e.texture.valid())
            {
                device.destroy(e.texture);
            }
        }
        for (const gpu::memory_heap heap : m_heaps)
        {
            if (heap.valid())
            {
                device.destroy(heap);
            }
        }
        m_entries.clear();
        m_heaps.clear();
        m_heap_sizes.clear();
        m_declared.clear();
        m_render_width = 0;
        m_render_height = 0;
        m_output_width = 0;
        m_output_height = 0;
    }

    uint64_t transient_pool::unaliased_bytes() const noexcept
    {
        return std::accumulate(
            m_entries.begin(), m_entries.end(), uint64_t{0}, [](uint64_t sum, const entry& e) { return sum + e.size; });
    }

    uint64_t transient_pool::allocated_bytes() const noexcept
    {
        return std::accumulate(m_heap_sizes.begin(), m_heap_sizes.end(), uint64_t{0});
    }

    bool transient_target::follow(gpu::device& device, const transient_pool& pool, std::string_view name)
    {
        const transient_pool::entry* e = pool.find(name);
        const gpu::texture texture = e != nullptr ? e->texture : gpu::texture{};
        if (texture == m_texture)
        {
            return false;
        }
        release(device);
        if (!texture.valid())
        {
            return true;
        }
        gpu::render_target_descriptor descriptor{};
        descriptor.color.push_back({e->desc.format, texture});
        descriptor.width = e->width;
        descriptor.height = e->height;
        descriptor.with_depth = false;
        m_target = device.create_render_target(descriptor);
        m_texture = texture;
        m_width = e->width;
        m_height = e->height;
        return true;
    }

    void transient_target::release(gpu::device& device)
    {
        if (m_target.valid())
        {
            device.destroy(m_target);
        }
        m_target = {};
        m_texture = {};
        m_width = 0;
        m_height = 0;
    }
} // namespace rendering_engine
