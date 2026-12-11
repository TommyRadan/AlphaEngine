// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/frame_pacing.hpp>

#include <algorithm>

namespace rendering_engine::gpu
{
    void frame_pacer::reset() noexcept
    {
        *this = frame_pacer{};
    }

    void frame_pacer::note_slot_wait(double seconds) noexcept
    {
        const double wait = std::max(seconds, 0.0);
        m_slot_wait = m_have_slot_wait ? m_slot_wait + (wait - m_slot_wait) * smoothing : wait;
        m_have_slot_wait = true;
    }

    void frame_pacer::note_intermediate_present(double time) noexcept
    {
        m_hitch = false;
        if (m_have_intermediate && time > m_last_intermediate)
        {
            const double measured = time - m_last_intermediate;
            if (m_interval <= 0.0)
            {
                m_interval = measured;
            }
            else if (measured > m_interval * hitch_ratio)
            {
                // A hitch presents at once and moves the interval only as
                // far as twice what it was, so one long frame does not
                // stretch the next ones.
                m_hitch = true;
                m_interval += (m_interval * hitch_ratio - m_interval) * smoothing;
            }
            else
            {
                m_interval += (measured - m_interval) * smoothing;
            }
        }
        m_last_intermediate = time;
        m_have_intermediate = true;
    }

    double frame_pacer::final_present_delay(double now) const noexcept
    {
        if (!m_have_intermediate || m_interval <= 0.0 || m_hitch)
        {
            return 0.0;
        }
        const double target = m_last_intermediate + 0.5 * m_interval;
        return std::clamp(target - now, 0.0, m_slot_wait);
    }
} // namespace rendering_engine::gpu
