// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/materials/subsurface_profiles.hpp>

namespace rendering_engine
{
    uint32_t subsurface_profiles::acquire(const core::math::vec3& color, float radius)
    {
        if (!(radius > 0.0f) || !(color.x > 0.0f || color.y > 0.0f || color.z > 0.0f))
        {
            return 0;
        }
        const core::math::vec4 entry{color.x, color.y, color.z, radius};
        const std::lock_guard lock{m_mutex};
        uint32_t vacant = 0;
        for (uint32_t index = 1; index <= capacity; ++index)
        {
            if (m_holds[index] == 0)
            {
                if (vacant == 0)
                {
                    vacant = index;
                }
                continue;
            }
            const core::math::vec4& held = m_table[index];
            if (held.x == entry.x && held.y == entry.y && held.z == entry.z && held.w == entry.w)
            {
                ++m_holds[index];
                return index;
            }
        }
        if (vacant == 0)
        {
            return 0;
        }
        m_table[vacant] = entry;
        m_holds[vacant] = 1;
        ++m_count;
        ++m_revision;
        return vacant;
    }

    void subsurface_profiles::release(uint32_t index)
    {
        if (index == 0 || index > capacity)
        {
            return;
        }
        const std::lock_guard lock{m_mutex};
        if (m_holds[index] == 0)
        {
            return;
        }
        if (--m_holds[index] == 0)
        {
            m_table[index] = core::math::vec4{0.0f, 0.0f, 0.0f, 0.0f};
            --m_count;
            ++m_revision;
        }
    }

    subsurface_profiles::table_type subsurface_profiles::table(uint64_t* revision) const
    {
        const std::lock_guard lock{m_mutex};
        if (revision != nullptr)
        {
            *revision = m_revision;
        }
        return m_table;
    }

    uint64_t subsurface_profiles::revision() const
    {
        const std::lock_guard lock{m_mutex};
        return m_revision;
    }

    uint32_t subsurface_profiles::count() const
    {
        const std::lock_guard lock{m_mutex};
        return m_count;
    }

    subsurface_profiles& standard_subsurface_profiles()
    {
        static subsurface_profiles profiles;
        return profiles;
    }
} // namespace rendering_engine
