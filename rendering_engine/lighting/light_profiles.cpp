// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/light_profiles.hpp>

#include <algorithm>

#include <assets/ies_profile.hpp>
#include <core/log.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    light_profile_layers::light_profile_layers(uint32_t capacity) : m_slots(capacity) {}

    void light_profile_layers::update(std::span<const light_proxy* const> lights)
    {
        m_added.clear();
        m_overflowed = false;
        std::vector<bool> named(m_slots.size(), false);
        // The tables named this frame that hold no layer yet, in the order
        // the lights name them, so the same lights fill the same layers.
        std::vector<std::shared_ptr<const assets::ies_table>> fresh;
        for (const light_proxy* light : lights)
        {
            if (light == nullptr || light->ies_profile == nullptr)
            {
                continue;
            }
            const auto held = std::find(m_slots.begin(), m_slots.end(), light->ies_profile);
            if (held != m_slots.end())
            {
                named[static_cast<size_t>(held - m_slots.begin())] = true;
            }
            else if (std::find(fresh.begin(), fresh.end(), light->ies_profile) == fresh.end())
            {
                fresh.push_back(light->ies_profile);
            }
        }
        for (size_t slot = 0; slot < m_slots.size(); ++slot)
        {
            if (!named[slot])
            {
                m_slots[slot] = nullptr;
            }
        }
        size_t next = 0;
        for (std::shared_ptr<const assets::ies_table>& table : fresh)
        {
            while (next < m_slots.size() && m_slots[next] != nullptr)
            {
                ++next;
            }
            if (next >= m_slots.size())
            {
                m_overflowed = true;
                break;
            }
            m_slots[next] = table;
            m_added.push_back(added_table{std::move(table), static_cast<uint32_t>(next)});
        }
    }

    int32_t light_profile_layers::layer_of(const assets::ies_table* table) const noexcept
    {
        if (table == nullptr)
        {
            return -1;
        }
        for (size_t slot = 0; slot < m_slots.size(); ++slot)
        {
            if (m_slots[slot].get() == table)
            {
                return static_cast<int32_t>(slot);
            }
        }
        return -1;
    }

    uint32_t light_profile_layers::used() const noexcept
    {
        return static_cast<uint32_t>(
            std::count_if(m_slots.begin(), m_slots.end(), [](const auto& table) { return table != nullptr; }));
    }

    light_profile_atlas::light_profile_atlas(gpu::device& device) : m_device(&device) {}

    light_profile_atlas::~light_profile_atlas()
    {
        if (m_texture.valid())
        {
            m_device->destroy(m_texture);
        }
    }

    void light_profile_atlas::update(std::span<const light_proxy* const> lights)
    {
        m_layers.update(lights);
        if (m_layers.overflowed() && !m_warned)
        {
            LOG_WRN("light profiles: the lights name more than %u IES profiles; the rest are drawn without theirs",
                    m_layers.capacity());
            m_warned = true;
        }
        if (m_layers.added().empty())
        {
            return;
        }
        if (!m_texture.valid())
        {
            gpu::texture_descriptor descriptor{};
            descriptor.dimension = gpu::texture_dimension::d2_array;
            descriptor.format = gpu::texture_format::r32_float;
            descriptor.width = assets::ies_table_width;
            descriptor.height = assets::ies_table_height;
            descriptor.array_layers = m_layers.capacity();
            descriptor.min_filter = gpu::filter_mode::nearest;
            descriptor.mag_filter = gpu::filter_mode::nearest;
            m_texture = m_device->create_texture(descriptor);
            m_device->set_debug_name(m_texture, "light profiles");
        }
        for (const light_profile_layers::added_table& added : m_layers.added())
        {
            const assets::ies_table& table = *added.table;
            if (table.width != assets::ies_table_width || table.height != assets::ies_table_height ||
                table.values.size() != static_cast<size_t>(table.width) * table.height)
            {
                continue;
            }
            gpu::texture_write_region region{};
            region.layer = added.layer;
            region.width = table.width;
            region.height = table.height;
            m_device->write_texture_region(m_texture, region, table.values.data(), table.values.size() * sizeof(float));
        }
    }
} // namespace rendering_engine
