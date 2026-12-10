// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/volumes/volume_grids.hpp>

#include <algorithm>
#include <cstdint>

#include <assets/volume_grid.hpp>
#include <core/log.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/render_world.hpp>

namespace rendering_engine
{
    volume_grid_buffer::volume_grid_buffer(gpu::device& device) : m_device(&device) {}

    volume_grid_buffer::~volume_grid_buffer()
    {
        if (m_buffer.valid())
        {
            m_device->destroy(m_buffer);
            m_buffer = {};
        }
    }

    void volume_grid_buffer::update(const render_world& world)
    {
        world.collect_drawn_volumes(m_drawn);
        volume_grid_pack pack = plan_volume_grids(m_drawn, max_volume_grid_bytes);
        if (pack.grids == m_pack.grids && pack.offsets == m_pack.offsets)
        {
            return;
        }

        if (pack.dropped != 0 && !m_warned)
        {
            LOG_WRN("volumes: %zu grid(s) left out, past the %zu MiB the volume grid buffer holds",
                    pack.dropped,
                    max_volume_grid_bytes >> 20u);
        }
        m_warned = pack.dropped != 0;

        if (m_buffer.valid())
        {
            m_device->destroy(m_buffer);
            m_buffer = {};
        }
        m_held.clear();
        if (pack.words != 0)
        {
            std::vector<std::uint32_t> words(pack.words);
            write_volume_grids(pack, words);
            gpu::buffer_descriptor descriptor{};
            descriptor.size = words.size() * sizeof(std::uint32_t);
            descriptor.usage = gpu::buffer_usage_storage;
            descriptor.hint = gpu::buffer_usage_hint::static_data;
            descriptor.initial_data = words.data();
            m_buffer = m_device->create_buffer(descriptor);
            for (const volume_proxy* volume : m_drawn)
            {
                if (std::find(m_held.begin(), m_held.end(), volume->settings.asset) == m_held.end())
                {
                    m_held.push_back(volume->settings.asset);
                }
            }
        }
        m_pack = std::move(pack);
    }
} // namespace rendering_engine
