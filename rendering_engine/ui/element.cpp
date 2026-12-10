// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/element.hpp>

namespace rendering_engine::ui
{
    ui_element_data element::capture()
    {
        ui_element_data data = capture_quads();
        if (!m_visible)
        {
            data.groups.clear();
        }
        if (m_clip)
        {
            data.clip = m_clip->as_clip();
        }
        return data;
    }

    void element::set_clip(const layout_rect& clip)
    {
        if (m_clip && *m_clip == clip)
        {
            return;
        }
        m_clip = clip;
        changed();
    }

    void element::set_visible(bool visible)
    {
        if (m_visible == visible)
        {
            return;
        }
        m_visible = visible;
        changed();
    }

    void element::clear_clip()
    {
        if (!m_clip)
        {
            return;
        }
        m_clip.reset();
        changed();
    }

    bool element::clip_contains(const rect& drawable, const core::math::vec2& point) const
    {
        if (!m_clip)
        {
            return true;
        }
        layout_rect upright = *m_clip;
        upright.rotation = 0.0f;
        return upright.contains(drawable, point);
    }
} // namespace rendering_engine::ui
