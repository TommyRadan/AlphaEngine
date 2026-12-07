// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/range_allocator.hpp>

#include <algorithm>
#include <cassert>
#include <iterator>

namespace rendering_engine
{
    range_allocator::range_allocator(uint64_t capacity) : m_capacity(capacity)
    {
        if (capacity != 0)
        {
            m_free.emplace(0, capacity);
        }
    }

    std::optional<range_allocator::range> range_allocator::allocate(uint64_t size, uint64_t alignment)
    {
        if (size == 0)
        {
            return std::nullopt;
        }
        alignment = std::max<uint64_t>(alignment, 1);
        for (auto it = m_free.begin(); it != m_free.end(); ++it)
        {
            const uint64_t block_start = it->first;
            const uint64_t block_size = it->second;
            const uint64_t aligned = (block_start + alignment - 1) / alignment * alignment;
            const uint64_t padding = aligned - block_start;
            if (padding > block_size || block_size - padding < size)
            {
                continue;
            }

            // The block is split into the padding, which stays with the
            // allocation, the allocation, and whatever is left past it.
            const uint64_t end = aligned + size;
            const uint64_t left = block_start + block_size - end;
            m_free.erase(it);
            if (left != 0)
            {
                m_free.emplace(end, left);
            }
            m_block_start.emplace(aligned, block_start);
            m_used += end - block_start;
            return range{aligned, size};
        }
        return std::nullopt;
    }

    void range_allocator::free(range allocated)
    {
        const auto found = m_block_start.find(allocated.offset);
        assert(found != m_block_start.end() && "freeing a range this allocator did not hand out");
        if (found == m_block_start.end())
        {
            return;
        }
        uint64_t start = found->second;
        uint64_t end = allocated.offset + allocated.size;
        m_block_start.erase(found);
        m_used -= end - start;

        // Merge with the free range that ends where this one starts, and
        // with the one that starts where it ends.
        auto next = m_free.lower_bound(start);
        if (next != m_free.begin())
        {
            const auto previous = std::prev(next);
            if (previous->first + previous->second == start)
            {
                start = previous->first;
                m_free.erase(previous);
            }
        }
        if (next != m_free.end() && next->first == end)
        {
            end += next->second;
            m_free.erase(next);
        }
        m_free.emplace(start, end - start);
    }

    void range_allocator::grow(uint64_t capacity)
    {
        if (capacity <= m_capacity)
        {
            return;
        }
        uint64_t start = m_capacity;
        if (!m_free.empty())
        {
            const auto last = std::prev(m_free.end());
            if (last->first + last->second == m_capacity)
            {
                start = last->first;
                m_free.erase(last);
            }
        }
        m_free.emplace(start, capacity - start);
        m_capacity = capacity;
    }

    uint64_t range_allocator::largest_free() const noexcept
    {
        uint64_t largest = 0;
        for (const auto& [offset, size] : m_free)
        {
            largest = std::max(largest, size);
        }
        return largest;
    }
} // namespace rendering_engine
