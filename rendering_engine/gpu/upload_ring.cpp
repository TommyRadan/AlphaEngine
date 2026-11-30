// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/upload_ring.hpp>

#include <algorithm>

namespace rendering_engine::gpu
{
    upload_ring::upload_ring(size_t capacity, uint32_t frame_slots)
        : m_capacity{capacity}, m_slot_ends(frame_slots == 0 ? 1u : frame_slots, 0)
    {
    }

    void upload_ring::begin_frame(uint32_t slot)
    {
        if (slot >= m_slot_ends.size())
        {
            return;
        }
        m_tail = std::max(m_tail, m_slot_ends[slot]);
    }

    void upload_ring::end_frame(uint32_t slot)
    {
        if (slot >= m_slot_ends.size())
        {
            return;
        }
        m_slot_ends[slot] = m_head;
    }

    std::optional<size_t> upload_ring::allocate(size_t size, size_t alignment)
    {
        if (size == 0 || size > m_capacity)
        {
            return std::nullopt;
        }
        const uint64_t align = alignment == 0 ? 1u : alignment;
        uint64_t position = (m_head + align - 1) / align * align;
        const uint64_t offset = position % m_capacity;
        if (offset + size > m_capacity)
        {
            // The slice would straddle the end: start it on the next lap.
            position += m_capacity - offset;
        }
        if (position + size - m_tail > m_capacity)
        {
            return std::nullopt;
        }
        m_head = position + size;
        m_high_water = std::max(m_high_water, used());
        return static_cast<size_t>(position % m_capacity);
    }
} // namespace rendering_engine::gpu
