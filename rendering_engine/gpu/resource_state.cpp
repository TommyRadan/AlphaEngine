// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file resource_state.cpp
 * @brief @c resource_state_tracker: per-subresource states, coalesced
 *        transitions and ownership transfers.
 */

#include <rendering_engine/gpu/resource_state.hpp>

#include <algorithm>
#include <tuple>

namespace rendering_engine::gpu
{
    resource_state_tracker::resource_state_tracker(queue_kind queue) noexcept : m_queue{queue} {}

    resource_state_tracker::texture_entry& resource_state_tracker::texture_for(uint64_t key,
                                                                               const texture_track_desc& desc)
    {
        auto [it, inserted] = m_textures.try_emplace(key);
        texture_entry& entry = it->second;
        if (inserted)
        {
            entry.desc = desc;
            entry.desc.mip_levels = std::max(1u, desc.mip_levels);
            entry.desc.array_layers = std::max(1u, desc.array_layers);
            sub_state initial{};
            initial.state = desc.initial;
            initial.owner = m_queue;
            entry.subs.assign(static_cast<size_t>(entry.desc.mip_levels) * entry.desc.array_layers, initial);
        }
        return entry;
    }

    resource_state_tracker::buffer_entry&
    resource_state_tracker::buffer_for(uint64_t key, resource_state initial, resource_state resting)
    {
        auto [it, inserted] = m_buffers.try_emplace(key);
        buffer_entry& entry = it->second;
        if (inserted)
        {
            entry.resting = resting;
            entry.sub.state = initial;
            entry.sub.owner = m_queue;
        }
        return entry;
    }

    bool resource_state_tracker::resolve(const texture_entry& entry, subresource_range& range)
    {
        const uint32_t mips = entry.desc.mip_levels;
        const uint32_t layers = entry.desc.array_layers;
        if (range.base_mip >= mips || range.base_layer >= layers)
        {
            return false;
        }
        if (range.mip_count == subresource_range::remaining)
        {
            range.mip_count = mips - range.base_mip;
        }
        if (range.layer_count == subresource_range::remaining)
        {
            range.layer_count = layers - range.base_layer;
        }
        return range.mip_count != 0 && range.layer_count != 0 && range.mip_count <= mips - range.base_mip &&
               range.layer_count <= layers - range.base_layer;
    }

    void resource_state_tracker::change(
        uint64_t key, uint32_t sub_index, bool is_buffer, sub_state& sub, resource_state state, bool discard)
    {
        if (sub.record_batch == m_batch && m_records[sub.record].ownership)
        {
            // The subresource changes ownership in this batch: a further
            // change has to come after that barrier, in the next one.
            ++m_batch;
        }
        if (sub.record_batch != m_batch)
        {
            record r{};
            r.key = key;
            r.sub_index = sub_index;
            r.batch = m_batch;
            r.before = sub.state;
            r.is_buffer = is_buffer;
            r.src_queue = m_queue;
            r.dst_queue = m_queue;
            sub.record = static_cast<uint32_t>(m_records.size());
            sub.record_batch = m_batch;
            m_records.push_back(r);
        }
        record& r = m_records[sub.record];
        r.after = state;
        r.discard = r.discard || discard;
        sub.state = state;
    }

    void resource_state_tracker::transfer(
        uint64_t key, uint32_t sub_index, bool is_buffer, sub_state& sub, queue_kind src, queue_kind dst)
    {
        if (sub.record_batch == m_batch)
        {
            // A state change of this subresource is already pending: the
            // transfer goes into a barrier after it.
            ++m_batch;
        }
        record r{};
        r.key = key;
        r.sub_index = sub_index;
        r.batch = m_batch;
        r.before = sub.state;
        r.after = sub.state;
        r.is_buffer = is_buffer;
        r.ownership = true;
        r.src_queue = src;
        r.dst_queue = dst;
        sub.record = static_cast<uint32_t>(m_records.size());
        sub.record_batch = m_batch;
        m_records.push_back(r);
        sub.owner = dst;
    }

    bool resource_state_tracker::use_texture(
        uint64_t key, const texture_track_desc& desc, subresource_range range, resource_state state, bool discard)
    {
        texture_entry& entry = texture_for(key, desc);
        if (!resolve(entry, range))
        {
            return false;
        }
        const uint32_t mips = entry.desc.mip_levels;
        for (uint32_t layer = range.base_layer; layer < range.base_layer + range.layer_count; ++layer)
        {
            for (uint32_t mip = range.base_mip; mip < range.base_mip + range.mip_count; ++mip)
            {
                if (entry.subs[static_cast<size_t>(layer) * mips + mip].owner != m_queue)
                {
                    return false;
                }
            }
        }
        for (uint32_t layer = range.base_layer; layer < range.base_layer + range.layer_count; ++layer)
        {
            for (uint32_t mip = range.base_mip; mip < range.base_mip + range.mip_count; ++mip)
            {
                const uint32_t index = layer * mips + mip;
                sub_state& sub = entry.subs[index];
                // A read in the state the subresource is already in
                // orders nothing; a write always orders against the
                // previous use, even in the same state.
                if (sub.state == state && !is_write_state(state) && !discard)
                {
                    continue;
                }
                change(key, index, false, sub, state, discard);
            }
        }
        entry.dirty = true;
        return true;
    }

    bool resource_state_tracker::use_buffer(uint64_t key,
                                            resource_state initial,
                                            resource_state resting,
                                            resource_state state)
    {
        buffer_entry& entry = buffer_for(key, initial, resting);
        sub_state& sub = entry.sub;
        if (sub.owner != m_queue)
        {
            return false;
        }
        if (!is_write_state(state))
        {
            if (!is_write_state(sub.state) && sub.state != resource_state::undefined &&
                state_contains(sub.state, state))
            {
                return true;
            }
            // After a write, make the buffer readable by every read its
            // resting state allows at once, so the reads that follow are
            // free.
            if (state_contains(entry.resting, state) && !is_write_state(entry.resting))
            {
                state = entry.resting;
            }
        }
        change(key, 0, true, sub, state, false);
        entry.dirty = true;
        return true;
    }

    bool resource_state_tracker::release_texture(uint64_t key,
                                                 const texture_track_desc& desc,
                                                 subresource_range range,
                                                 queue_kind to)
    {
        texture_entry& entry = texture_for(key, desc);
        if (to == m_queue || !resolve(entry, range))
        {
            return false;
        }
        const uint32_t mips = entry.desc.mip_levels;
        for (uint32_t layer = range.base_layer; layer < range.base_layer + range.layer_count; ++layer)
        {
            for (uint32_t mip = range.base_mip; mip < range.base_mip + range.mip_count; ++mip)
            {
                if (entry.subs[static_cast<size_t>(layer) * mips + mip].owner != m_queue)
                {
                    return false;
                }
            }
        }
        for (uint32_t layer = range.base_layer; layer < range.base_layer + range.layer_count; ++layer)
        {
            for (uint32_t mip = range.base_mip; mip < range.base_mip + range.mip_count; ++mip)
            {
                const uint32_t index = layer * mips + mip;
                transfer(key, index, false, entry.subs[index], m_queue, to);
            }
        }
        entry.dirty = true;
        return true;
    }

    bool resource_state_tracker::acquire_texture(
        uint64_t key, const texture_track_desc& desc, subresource_range range, queue_kind from, resource_state state)
    {
        const bool first_use = m_textures.find(key) == m_textures.end();
        texture_entry& entry = texture_for(key, desc);
        if (from == m_queue || !resolve(entry, range))
        {
            return false;
        }
        const uint32_t mips = entry.desc.mip_levels;
        for (uint32_t layer = range.base_layer; layer < range.base_layer + range.layer_count; ++layer)
        {
            for (uint32_t mip = range.base_mip; mip < range.base_mip + range.mip_count; ++mip)
            {
                sub_state& sub = entry.subs[static_cast<size_t>(layer) * mips + mip];
                // A subresource this tracker has never seen starts out
                // owned by its queue; one it has seen must have been
                // released by it.
                if (sub.owner == m_queue && !first_use)
                {
                    return false;
                }
            }
        }
        for (uint32_t layer = range.base_layer; layer < range.base_layer + range.layer_count; ++layer)
        {
            for (uint32_t mip = range.base_mip; mip < range.base_mip + range.mip_count; ++mip)
            {
                const uint32_t index = layer * mips + mip;
                sub_state& sub = entry.subs[index];
                sub.state = state;
                transfer(key, index, false, sub, from, m_queue);
            }
        }
        entry.dirty = true;
        return true;
    }

    bool
    resource_state_tracker::release_buffer(uint64_t key, resource_state initial, resource_state resting, queue_kind to)
    {
        buffer_entry& entry = buffer_for(key, initial, resting);
        if (to == m_queue || entry.sub.owner != m_queue)
        {
            return false;
        }
        transfer(key, 0, true, entry.sub, m_queue, to);
        entry.dirty = true;
        return true;
    }

    bool resource_state_tracker::acquire_buffer(
        uint64_t key, resource_state initial, resource_state resting, queue_kind from, resource_state state)
    {
        const bool first_use = m_buffers.find(key) == m_buffers.end();
        buffer_entry& entry = buffer_for(key, initial, resting);
        if (from == m_queue || (entry.sub.owner == m_queue && !first_use))
        {
            return false;
        }
        entry.sub.state = state;
        transfer(key, 0, true, entry.sub, from, m_queue);
        entry.dirty = true;
        return true;
    }

    bool resource_state_tracker::hold_texture(uint64_t key, const texture_track_desc& desc, subresource_range range)
    {
        texture_entry& entry = texture_for(key, desc);
        if (!resolve(entry, range))
        {
            return false;
        }
        const uint32_t mips = entry.desc.mip_levels;
        for (uint32_t layer = range.base_layer; layer < range.base_layer + range.layer_count; ++layer)
        {
            for (uint32_t mip = range.base_mip; mip < range.base_mip + range.mip_count; ++mip)
            {
                const uint32_t index = layer * mips + mip;
                if (!entry.subs[index].held)
                {
                    entry.subs[index].held = true;
                    m_held.emplace_back(key, index);
                }
            }
        }
        return true;
    }

    void resource_state_tracker::release_holds() noexcept
    {
        for (const auto& [key, index] : m_held)
        {
            if (const auto it = m_textures.find(key); it != m_textures.end())
            {
                it->second.subs[index].held = false;
            }
        }
        m_held.clear();
    }

    void resource_state_tracker::rest_all()
    {
        for (auto& [key, entry] : m_textures)
        {
            if (!entry.dirty)
            {
                continue;
            }
            // Released and held subresources stay out of rest, so the
            // texture stays dirty for a later rest_all.
            bool kept = false;
            for (uint32_t index = 0; index < entry.subs.size(); ++index)
            {
                sub_state& sub = entry.subs[index];
                if (sub.owner != m_queue || sub.held)
                {
                    kept = true;
                    continue;
                }
                if (sub.state != entry.desc.resting)
                {
                    change(key, index, false, sub, entry.desc.resting, false);
                }
            }
            entry.dirty = kept;
        }
        for (auto& [key, entry] : m_buffers)
        {
            if (!entry.dirty || entry.sub.owner != m_queue)
            {
                continue;
            }
            if (entry.sub.state != entry.resting)
            {
                change(key, 0, true, entry.sub, entry.resting, false);
            }
            entry.dirty = false;
        }
    }

    bool resource_state_tracker::orders(const record& r) noexcept
    {
        return r.ownership || r.discard || r.before != r.after || is_write_state(r.after);
    }

    bool resource_state_tracker::has_pending() const noexcept
    {
        return std::any_of(m_records.begin(), m_records.end(), orders);
    }

    std::vector<transition_batch> resource_state_tracker::take()
    {
        release_holds();
        std::vector<transition_batch> batches;
        if (m_records.empty())
        {
            return batches;
        }
        // In batch order, then by resource, layer and mip, so adjacent
        // subresources with equal transitions sit next to each other.
        std::vector<record> records;
        records.reserve(m_records.size());
        for (const record& r : m_records)
        {
            if (orders(r))
            {
                records.push_back(r);
            }
        }
        const auto mips_of = [this](const record& r) -> uint32_t
        {
            if (r.is_buffer)
            {
                return 1;
            }
            const auto it = m_textures.find(r.key);
            return it != m_textures.end() ? it->second.desc.mip_levels : 1u;
        };
        std::sort(records.begin(),
                  records.end(),
                  [](const record& a, const record& b) {
                      return std::tie(a.batch, a.is_buffer, a.key, a.sub_index) <
                             std::tie(b.batch, b.is_buffer, b.key, b.sub_index);
                  });

        const auto same_transition = [](const texture_transition& t, const record& r)
        {
            return t.key == r.key && t.before == r.before && t.after == r.after && t.discard == r.discard &&
                   t.src_queue == r.src_queue && t.dst_queue == r.dst_queue;
        };

        uint32_t current_batch = UINT32_MAX;
        for (const record& r : records)
        {
            if (r.batch != current_batch || batches.empty())
            {
                batches.emplace_back();
                current_batch = r.batch;
            }
            transition_batch& batch = batches.back();
            if (r.is_buffer)
            {
                batch.buffers.push_back({r.key, r.before, r.after, r.src_queue, r.dst_queue});
                continue;
            }
            const uint32_t mips = mips_of(r);
            const uint32_t mip = r.sub_index % mips;
            const uint32_t layer = r.sub_index / mips;
            // Extend the previous transition by the next mip of the same layer.
            if (!batch.textures.empty())
            {
                texture_transition& last = batch.textures.back();
                if (same_transition(last, r) && last.range.layer_count == 1 && last.range.base_layer == layer &&
                    last.range.base_mip + last.range.mip_count == mip)
                {
                    ++last.range.mip_count;
                    continue;
                }
            }
            texture_transition t{};
            t.key = r.key;
            t.range = single_subresource(mip, layer);
            t.before = r.before;
            t.after = r.after;
            t.discard = r.discard;
            t.src_queue = r.src_queue;
            t.dst_queue = r.dst_queue;
            batch.textures.push_back(t);
        }

        // Merge equal mip runs of adjacent layers into one range.
        for (transition_batch& batch : batches)
        {
            std::vector<texture_transition> merged;
            merged.reserve(batch.textures.size());
            for (const texture_transition& t : batch.textures)
            {
                if (!merged.empty())
                {
                    texture_transition& last = merged.back();
                    if (last.key == t.key && last.before == t.before && last.after == t.after &&
                        last.discard == t.discard && last.src_queue == t.src_queue && last.dst_queue == t.dst_queue &&
                        last.range.base_mip == t.range.base_mip && last.range.mip_count == t.range.mip_count &&
                        last.range.base_layer + last.range.layer_count == t.range.base_layer)
                    {
                        last.range.layer_count += t.range.layer_count;
                        continue;
                    }
                }
                merged.push_back(t);
            }
            batch.textures = std::move(merged);
        }

        m_records.clear();
        ++m_batch;
        return batches;
    }

    resource_state resource_state_tracker::texture_state(uint64_t key, uint32_t mip, uint32_t layer) const
    {
        const auto it = m_textures.find(key);
        if (it == m_textures.end() || mip >= it->second.desc.mip_levels || layer >= it->second.desc.array_layers)
        {
            return resource_state::undefined;
        }
        return it->second.subs[static_cast<size_t>(layer) * it->second.desc.mip_levels + mip].state;
    }

    resource_state resource_state_tracker::buffer_state(uint64_t key) const
    {
        const auto it = m_buffers.find(key);
        return it != m_buffers.end() ? it->second.sub.state : resource_state::undefined;
    }

    void resource_state_tracker::reset()
    {
        m_textures.clear();
        m_buffers.clear();
        m_records.clear();
        m_held.clear();
        m_batch = 0;
    }
} // namespace rendering_engine::gpu
