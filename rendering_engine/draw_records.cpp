// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/draw_records.hpp>

#include <algorithm>

namespace
{
    // Whether @p a and @p b would upload as the same record. The matrices
    // compare by value, so a sign flip of a zero leaves a record clean:
    // the two draw the same.
    bool same_record(const rendering_engine::gpu_draw_data& a, const rendering_engine::gpu_draw_data& b) noexcept
    {
        return a.model == b.model && a.normal == b.normal && a.previous_model == b.previous_model &&
               a.first_joint == b.first_joint && a.previous_first_joint == b.previous_first_joint &&
               a.joint_count == b.joint_count && a.flags == b.flags;
    }
} // namespace

namespace rendering_engine
{
    void draw_record_table::reserve_slots(std::size_t slots)
    {
        const std::size_t first = m_records.size();
        if (slots <= first)
        {
            return;
        }
        m_records.resize(slots, gpu_draw_data{});
        m_dirty.resize(slots, 1);
        for (std::size_t slot = first; slot < slots; ++slot)
        {
            m_dirty_slots.push_back(static_cast<uint32_t>(slot));
        }
    }

    bool draw_record_table::write(uint32_t slot, const gpu_draw_data& record)
    {
        gpu_draw_data& stored = m_records[slot];
        if (same_record(stored, record))
        {
            return false;
        }
        stored = record;
        if (m_dirty[slot] == 0)
        {
            m_dirty[slot] = 1;
            m_dirty_slots.push_back(slot);
        }
        return true;
    }

    void draw_record_table::mark_all()
    {
        m_dirty_slots.clear();
        for (std::size_t slot = 0; slot < m_records.size(); ++slot)
        {
            m_dirty[slot] = 1;
            m_dirty_slots.push_back(static_cast<uint32_t>(slot));
        }
    }

    void draw_record_table::take_dirty_ranges(std::vector<range>& out, uint32_t merge_gap)
    {
        out.clear();
        std::sort(m_dirty_slots.begin(), m_dirty_slots.end());
        for (const uint32_t slot : m_dirty_slots)
        {
            m_dirty[slot] = 0;
            if (!out.empty() && slot - out.back().end <= merge_gap)
            {
                out.back().end = slot + 1;
                continue;
            }
            out.push_back(range{slot, slot + 1});
        }
        m_dirty_slots.clear();
    }
} // namespace rendering_engine
