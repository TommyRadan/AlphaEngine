// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/bindless.hpp>

#include <algorithm>
#include <functional>

namespace rendering_engine::gpu
{
    bindless_slot_allocator::bindless_slot_allocator(uint32_t capacity) : m_capacity{capacity} {}

    bindless_index bindless_slot_allocator::allocate()
    {
        bindless_index index = invalid_bindless_index;
        if (!m_free.empty())
        {
            std::pop_heap(m_free.begin(), m_free.end(), std::greater<>{});
            index = m_free.back();
            m_free.pop_back();
        }
        else if (m_next < m_capacity)
        {
            index = m_next++;
            m_allocated.push_back(false);
        }
        else
        {
            return invalid_bindless_index;
        }
        m_allocated[index] = true;
        ++m_live;
        return index;
    }

    void bindless_slot_allocator::release(bindless_index index)
    {
        if (index >= m_next || !m_allocated[index])
        {
            return;
        }
        m_allocated[index] = false;
        --m_live;
        m_free.push_back(index);
        std::push_heap(m_free.begin(), m_free.end(), std::greater<>{});
    }
} // namespace rendering_engine::gpu
