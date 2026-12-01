// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/pass_view_state.hpp>

#include <algorithm>

namespace rendering_engine
{
    pass_view_states::~pass_view_states()
    {
        clear();
    }

    void pass_view_states::drop(const void* owner)
    {
        // Back to front, so a pass's states go in the reverse of the order
        // they were made in, as clear() does.
        for (size_t i = m_entries.size(); i > 0; --i)
        {
            if (m_entries[i - 1].owner == owner)
            {
                m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(i - 1));
            }
        }
    }

    void pass_view_states::clear()
    {
        while (!m_entries.empty())
        {
            m_entries.pop_back();
        }
    }

    pass_view_state* pass_view_states::find_entry(const void* owner, const std::type_info& type) const
    {
        const auto found = std::find_if(
            m_entries.begin(), m_entries.end(), [&](const entry& e) { return e.owner == owner && e.type == type; });
        return found != m_entries.end() ? found->state.get() : nullptr;
    }
} // namespace rendering_engine
