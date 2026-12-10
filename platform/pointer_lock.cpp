// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <platform/pointer_lock.hpp>

namespace platform
{
    bool pointer_lock_tracker::update(bool wanted, bool locked) noexcept
    {
        if (!wanted)
        {
            m_held = false;
            return false;
        }
        if (locked)
        {
            m_held = true;
            return false;
        }
        const bool lost = m_held;
        m_held = false;
        return lost;
    }
} // namespace platform
