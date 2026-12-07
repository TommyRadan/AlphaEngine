// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/virtual_texture_residency.hpp>

#include <algorithm>
#include <tuple>
#include <unordered_map>

namespace rendering_engine
{
    void collect_virtual_requests(std::span<const std::uint32_t> texels, std::vector<virtual_page_demand>& out)
    {
        out.clear();
        std::unordered_map<std::uint32_t, std::size_t> index;
        for (const std::uint32_t texel : texels)
        {
            const std::optional<virtual_page_request> request = decode_virtual_feedback(texel);
            if (!request)
            {
                continue;
            }
            const auto [it, inserted] = index.try_emplace(texel, out.size());
            if (inserted)
            {
                out.push_back({*request, 0});
            }
            ++out[it->second].texels;
        }
        std::sort(out.begin(),
                  out.end(),
                  [](const virtual_page_demand& a, const virtual_page_demand& b)
                  {
                      if (a.texels != b.texels)
                      {
                          return a.texels > b.texels;
                      }
                      return std::tie(a.request.texture, a.request.page.level, a.request.page.y, a.request.page.x) <
                             std::tie(b.request.texture, b.request.page.level, b.request.page.y, b.request.page.x);
                  });
    }

    void virtual_texture_residency::init(std::uint32_t slots_across)
    {
        m_slots_across = std::clamp(slots_across, 1u, max_virtual_slots_across);
        m_textures.clear();
        m_slots.assign(std::size_t{m_slots_across} * m_slots_across, slot_state{});
        m_pending.clear();
        m_evictions = 0;
    }

    std::optional<std::uint32_t> virtual_texture_residency::add_texture(const assets::virtual_texture_layout& layout)
    {
        std::uint32_t id = 0;
        while (id < m_textures.size() && m_textures[id].live)
        {
            ++id;
        }
        if (id >= max_virtual_textures)
        {
            return std::nullopt;
        }
        if (id == m_textures.size())
        {
            m_textures.emplace_back();
        }
        texture_state& state = m_textures[id];
        state.live = true;
        state.layout = layout;
        state.slots.assign(layout.level_count, {});
        state.table.assign(layout.level_count, {});
        state.dirty.assign(layout.level_count, {});
        for (std::uint32_t level = 0; level < layout.level_count; ++level)
        {
            const std::size_t across = layout.pages_across(level);
            state.slots[level].assign(across * across, -1);
            state.table[level].assign(across * across, 0u);
            state.dirty[level] = {0, 0, static_cast<std::uint32_t>(across), static_cast<std::uint32_t>(across)};
        }
        return id;
    }

    void virtual_texture_residency::remove_texture(std::uint32_t texture)
    {
        if (!has_texture(texture))
        {
            return;
        }
        for (slot_state& slot : m_slots)
        {
            if (slot.used && slot.page.texture == texture)
            {
                slot = slot_state{};
            }
        }
        std::erase_if(m_pending, [texture](std::uint64_t key) { return (key >> 28) == texture; });
        m_textures[texture] = texture_state{};
    }

    bool virtual_texture_residency::has_texture(std::uint32_t texture) const noexcept
    {
        return texture < m_textures.size() && m_textures[texture].live;
    }

    const assets::virtual_texture_layout& virtual_texture_residency::layout(std::uint32_t texture) const
    {
        return m_textures.at(texture).layout;
    }

    std::uint64_t virtual_texture_residency::key_of(const virtual_page_request& page) noexcept
    {
        return (std::uint64_t{page.texture} << 28) | (std::uint64_t{page.page.level & 0xFu} << 24) |
               (std::uint64_t{page.page.y & 0xFFFu} << 12) | (page.page.x & 0xFFFu);
    }

    std::int32_t& virtual_texture_residency::slot_entry(const virtual_page_request& page)
    {
        texture_state& state = m_textures[page.texture];
        return state.slots[page.page.level]
                          [std::size_t{page.page.y} * state.layout.pages_across(page.page.level) + page.page.x];
    }

    std::int32_t virtual_texture_residency::slot_entry(const virtual_page_request& page) const
    {
        const texture_state& state = m_textures[page.texture];
        return state.slots[page.page.level]
                          [std::size_t{page.page.y} * state.layout.pages_across(page.page.level) + page.page.x];
    }

    bool virtual_texture_residency::pinned(const virtual_page_request& page) const
    {
        return page.page.level + 1 == m_textures[page.texture].layout.level_count;
    }

    void virtual_texture_residency::touch(const virtual_page_request& page, std::uint64_t frame)
    {
        const std::int32_t slot = slot_entry(page);
        if (slot >= 0)
        {
            m_slots[static_cast<std::size_t>(slot)].last_used = frame;
        }
    }

    void virtual_texture_residency::request(std::span<const virtual_page_demand> demands,
                                            std::uint64_t frame,
                                            std::size_t max_loads,
                                            std::vector<virtual_page_request>& loads)
    {
        loads.clear();
        std::unordered_set<std::uint64_t> chosen;
        const auto consider = [&](const virtual_page_request& page)
        {
            const std::uint64_t key = key_of(page);
            if (!m_pending.contains(key) && chosen.insert(key).second)
            {
                loads.push_back(page);
            }
        };
        for (std::uint32_t texture = 0; texture < m_textures.size(); ++texture)
        {
            const texture_state& state = m_textures[texture];
            if (!state.live)
            {
                continue;
            }
            const virtual_page_request root{texture, {state.layout.level_count - 1, 0, 0}};
            if (slot_entry(root) < 0)
            {
                consider(root);
            }
            else
            {
                touch(root, frame);
            }
        }
        const std::size_t roots = loads.size();
        for (const virtual_page_demand& demand : demands)
        {
            const virtual_page_request& wanted = demand.request;
            if (!has_texture(wanted.texture) || !m_textures[wanted.texture].layout.contains(wanted.page))
            {
                continue;
            }
            // Walk from the page up to the texture's last level, touching the
            // resident pages and remembering the coarsest one missing.
            std::optional<virtual_page_request> missing;
            const std::uint32_t levels = m_textures[wanted.texture].layout.level_count;
            virtual_page_request at = wanted;
            while (true)
            {
                if (slot_entry(at) >= 0)
                {
                    touch(at, frame);
                }
                else
                {
                    missing = at;
                }
                if (at.page.level + 1 >= levels)
                {
                    break;
                }
                at.page = assets::parent_page(at.page);
            }
            if (missing && !(missing->page.level + 1 == levels))
            {
                consider(*missing);
            }
        }
        // No more loads than slots can take them: a free slot, or one no
        // page of this frame uses, less those the pending pages will take.
        // A page that does not fit is left to its ancestor, rather than
        // read in to evict a page the frame uses.
        const auto available = static_cast<std::size_t>(
            std::count_if(m_slots.begin(),
                          m_slots.end(),
                          [this, frame](const slot_state& slot)
                          { return !slot.used || (slot.last_used < frame && !pinned(slot.page)); }));
        const std::size_t room = available > m_pending.size() ? available - m_pending.size() : 0;
        max_loads = std::min(max_loads, room);
        std::stable_sort(loads.begin() + static_cast<std::ptrdiff_t>(roots),
                         loads.end(),
                         [](const virtual_page_request& a, const virtual_page_request& b)
                         { return a.page.level > b.page.level; });
        if (loads.size() > max_loads)
        {
            loads.resize(max_loads);
        }
    }

    void virtual_texture_residency::mark_pending(const virtual_page_request& page)
    {
        if (has_texture(page.texture))
        {
            m_pending.insert(key_of(page));
        }
    }

    void virtual_texture_residency::cancel_pending(const virtual_page_request& page)
    {
        m_pending.erase(key_of(page));
    }

    std::optional<virtual_texture_residency::placement>
    virtual_texture_residency::place(const virtual_page_request& page, std::uint64_t frame)
    {
        if (!has_texture(page.texture) || !m_textures[page.texture].layout.contains(page.page))
        {
            return std::nullopt;
        }
        m_pending.erase(key_of(page));
        const std::int32_t existing = slot_entry(page);
        if (existing >= 0)
        {
            m_slots[static_cast<std::size_t>(existing)].last_used = frame;
            return placement{static_cast<std::uint32_t>(existing), std::nullopt};
        }
        std::optional<std::size_t> chosen;
        for (std::size_t i = 0; i < m_slots.size(); ++i)
        {
            const slot_state& slot = m_slots[i];
            if (!slot.used)
            {
                chosen = i;
                break;
            }
            if (slot.last_used >= frame || pinned(slot.page))
            {
                continue;
            }
            if (!chosen || std::tie(slot.last_used, slot.page.page.level) <
                               std::tie(m_slots[*chosen].last_used, m_slots[*chosen].page.page.level))
            {
                chosen = i;
            }
        }
        if (!chosen)
        {
            return std::nullopt;
        }
        placement result{static_cast<std::uint32_t>(*chosen), std::nullopt};
        slot_state& slot = m_slots[*chosen];
        if (slot.used)
        {
            result.evicted = slot.page;
            slot_entry(slot.page) = -1;
            ++m_evictions;
            refresh_table(slot.page);
        }
        slot.used = true;
        slot.page = page;
        slot.last_used = frame;
        slot_entry(page) = static_cast<std::int32_t>(*chosen);
        refresh_table(page);
        return result;
    }

    std::optional<std::uint32_t> virtual_texture_residency::slot_of(const virtual_page_request& page) const
    {
        if (!has_texture(page.texture) || !m_textures[page.texture].layout.contains(page.page))
        {
            return std::nullopt;
        }
        const std::int32_t slot = slot_entry(page);
        if (slot < 0)
        {
            return std::nullopt;
        }
        return static_cast<std::uint32_t>(slot);
    }

    void virtual_texture_residency::refresh_table(const virtual_page_request& page)
    {
        texture_state& state = m_textures[page.texture];
        const std::uint32_t top = page.page.level;
        for (std::uint32_t level = top + 1; level-- > 0;)
        {
            const std::uint32_t scale = 1u << (top - level);
            const std::uint32_t across = state.layout.pages_across(level);
            const virtual_page_rect rect{
                page.page.x * scale, page.page.y * scale, (page.page.x + 1) * scale, (page.page.y + 1) * scale};
            const bool has_parent = level + 1 < state.layout.level_count;
            const std::uint32_t parent_across = has_parent ? state.layout.pages_across(level + 1) : 0;
            for (std::uint32_t y = rect.y0; y < rect.y1; ++y)
            {
                for (std::uint32_t x = rect.x0; x < rect.x1; ++x)
                {
                    const std::size_t index = std::size_t{y} * across + x;
                    const std::int32_t slot = state.slots[level][index];
                    std::uint32_t entry = 0;
                    if (slot >= 0)
                    {
                        entry = virtual_page_table_entry(static_cast<std::uint32_t>(slot) % m_slots_across,
                                                         static_cast<std::uint32_t>(slot) / m_slots_across,
                                                         level);
                    }
                    else if (has_parent)
                    {
                        entry = state.table[level + 1][std::size_t{y / 2} * parent_across + x / 2];
                    }
                    state.table[level][index] = entry;
                }
            }
            virtual_page_rect& dirty = state.dirty[level];
            if (dirty.empty())
            {
                dirty = rect;
            }
            else
            {
                dirty = {std::min(dirty.x0, rect.x0),
                         std::min(dirty.y0, rect.y0),
                         std::max(dirty.x1, rect.x1),
                         std::max(dirty.y1, rect.y1)};
            }
        }
    }

    std::span<const std::uint32_t> virtual_texture_residency::page_table(std::uint32_t texture,
                                                                         std::uint32_t level) const
    {
        if (!has_texture(texture) || level >= m_textures[texture].table.size())
        {
            return {};
        }
        return m_textures[texture].table[level];
    }

    virtual_page_rect virtual_texture_residency::dirty_rect(std::uint32_t texture, std::uint32_t level) const
    {
        if (!has_texture(texture) || level >= m_textures[texture].dirty.size())
        {
            return {};
        }
        return m_textures[texture].dirty[level];
    }

    void virtual_texture_residency::clear_dirty(std::uint32_t texture)
    {
        if (!has_texture(texture))
        {
            return;
        }
        for (virtual_page_rect& rect : m_textures[texture].dirty)
        {
            rect = {};
        }
    }

    virtual_residency_stats virtual_texture_residency::stats() const noexcept
    {
        virtual_residency_stats stats;
        stats.textures = static_cast<std::size_t>(
            std::count_if(m_textures.begin(), m_textures.end(), [](const texture_state& t) { return t.live; }));
        stats.slots = m_slots.size();
        stats.resident_pages = static_cast<std::size_t>(
            std::count_if(m_slots.begin(), m_slots.end(), [](const slot_state& s) { return s.used; }));
        stats.pending_pages = m_pending.size();
        stats.evictions = m_evictions;
        return stats;
    }
} // namespace rendering_engine
