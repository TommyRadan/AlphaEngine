// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/decals/decal_atlas_layers.hpp>

namespace rendering_engine
{
    uint32_t
    decal_atlas_layers::acquire(const decal_atlas_key& key, const std::array<uint64_t, 3>& versions, uint64_t frame)
    {
        uint32_t free_layer = no_layer;
        for (uint32_t layer = 0; layer < m_entries.size(); ++layer)
        {
            entry& candidate = m_entries[layer];
            if (candidate.live && candidate.key == key)
            {
                if (candidate.versions != versions)
                {
                    candidate.versions = versions;
                    candidate.dirty = true;
                }
                candidate.last_used = frame;
                return layer;
            }
            if (!candidate.live && free_layer == no_layer)
            {
                free_layer = layer;
            }
        }
        if (free_layer == no_layer)
        {
            free_layer = static_cast<uint32_t>(m_entries.size());
            m_entries.emplace_back();
        }
        entry& given = m_entries[free_layer];
        given.key = key;
        given.versions = versions;
        given.last_used = frame;
        given.live = true;
        given.dirty = true;
        return free_layer;
    }

    void decal_atlas_layers::retire(uint64_t frame, uint64_t max_idle, std::vector<uint32_t>& freed)
    {
        for (uint32_t layer = 0; layer < m_entries.size(); ++layer)
        {
            entry& candidate = m_entries[layer];
            if (candidate.live && frame > candidate.last_used && frame - candidate.last_used > max_idle)
            {
                candidate = entry{};
                freed.push_back(layer);
            }
        }
        while (!m_entries.empty() && !m_entries.back().live)
        {
            m_entries.pop_back();
        }
    }

    void decal_atlas_layers::mark_all_dirty() noexcept
    {
        for (entry& candidate : m_entries)
        {
            candidate.dirty = candidate.live;
        }
    }

    void decal_atlas_layers::take_dirty(std::vector<uint32_t>& out)
    {
        out.clear();
        for (uint32_t layer = 0; layer < m_entries.size(); ++layer)
        {
            if (m_entries[layer].dirty)
            {
                m_entries[layer].dirty = false;
                out.push_back(layer);
            }
        }
    }

    uint32_t decal_atlas_layers::layer_count() const noexcept
    {
        return static_cast<uint32_t>(m_entries.size());
    }

    uint32_t decal_atlas_layers::live_count() const noexcept
    {
        uint32_t count = 0;
        for (const entry& candidate : m_entries)
        {
            count += candidate.live ? 1u : 0u;
        }
        return count;
    }

    decal_atlas_key decal_atlas_layers::key(uint32_t layer) const noexcept
    {
        return layer < m_entries.size() && m_entries[layer].live ? m_entries[layer].key : decal_atlas_key{};
    }
} // namespace rendering_engine
