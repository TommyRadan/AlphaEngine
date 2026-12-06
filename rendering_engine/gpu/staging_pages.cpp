// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/staging_pages.hpp>

namespace rendering_engine::gpu
{
    staging_pages::staging_pages(size_t page_size, size_t alignment) : m_page_size{page_size}, m_alignment{alignment} {}

    std::optional<staging_pages::slice> staging_pages::allocate(size_t size, uint64_t completed)
    {
        if (size == 0 || size > m_page_size)
        {
            return std::nullopt;
        }
        if (m_open)
        {
            page& open = m_pages[*m_open];
            const size_t offset = (open.used + m_alignment - 1) & ~(m_alignment - 1);
            if (offset <= m_page_size && size <= m_page_size - offset)
            {
                open.used = offset + size;
                return slice{*m_open, offset, false};
            }
        }
        // The open page is full (it stays pending): open one whose batch has completed, or make one.
        for (size_t index = 0; index < m_pages.size(); ++index)
        {
            page& candidate = m_pages[index];
            if (candidate.serial != k_pending && candidate.serial <= completed)
            {
                candidate = page{size, k_pending};
                m_open = index;
                return slice{index, 0, false};
            }
        }
        m_pages.push_back(page{size, k_pending});
        m_open = m_pages.size() - 1;
        return slice{*m_open, 0, true};
    }

    void staging_pages::close(uint64_t serial)
    {
        for (page& written : m_pages)
        {
            if (written.serial == k_pending)
            {
                written.serial = serial;
            }
        }
        m_open.reset();
    }

    void staging_pages::reset()
    {
        m_pages.clear();
        m_open.reset();
    }
} // namespace rendering_engine::gpu
