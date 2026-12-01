// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/materials/material_records.hpp>

#include <algorithm>
#include <cassert>
#include <functional>

namespace rendering_engine
{
    material_records::material_records(std::size_t stride) : m_stride(stride)
    {
        assert(stride != 0 && stride % 16 == 0 && "a record is a std430 struct, a multiple of 16 bytes");
    }

    uint32_t material_records::allocate()
    {
        uint32_t slot = 0;
        if (!m_free.empty())
        {
            std::pop_heap(m_free.begin(), m_free.end(), std::greater<>{});
            slot = m_free.back();
            m_free.pop_back();
        }
        else
        {
            slot = static_cast<uint32_t>(m_allocated.size());
            m_allocated.push_back(false);
            m_bytes.resize(m_bytes.size() + m_stride);
        }
        m_allocated[slot] = true;
        ++m_live;
        const auto first = m_bytes.begin() + static_cast<std::ptrdiff_t>(slot * m_stride);
        std::fill(first, first + static_cast<std::ptrdiff_t>(m_stride), std::byte{0});
        return slot;
    }

    void material_records::release(uint32_t slot)
    {
        if (slot >= m_allocated.size() || !m_allocated[slot])
        {
            return;
        }
        m_allocated[slot] = false;
        --m_live;
        m_free.push_back(slot);
        std::push_heap(m_free.begin(), m_free.end(), std::greater<>{});
    }

    bool material_records::write(uint32_t slot, std::span<const std::byte> bytes)
    {
        assert(slot < m_allocated.size() && m_allocated[slot] && "write to an allocated slot");
        assert(bytes.size() <= m_stride && "a record fits its stride");
        const std::size_t size = std::min(bytes.size(), m_stride);
        const auto first = m_bytes.begin() + static_cast<std::ptrdiff_t>(slot * m_stride);
        const auto copied_end = first + static_cast<std::ptrdiff_t>(size);
        const auto record_end = first + static_cast<std::ptrdiff_t>(m_stride);
        const bool same = std::equal(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(size), first) &&
                          std::all_of(copied_end, record_end, [](std::byte b) { return b == std::byte{0}; });
        if (same)
        {
            return false;
        }
        std::copy(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(size), first);
        std::fill(copied_end, record_end, std::byte{0});
        return true;
    }

    std::span<const std::byte> material_records::record(uint32_t slot) const
    {
        return std::span<const std::byte>{m_bytes}.subspan(slot * m_stride, m_stride);
    }
} // namespace rendering_engine
