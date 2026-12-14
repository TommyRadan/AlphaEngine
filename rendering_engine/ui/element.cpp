// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/element.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <rendering_engine/materials/ui_material.hpp>

namespace rendering_engine::ui
{
    ui_element_data element::capture()
    {
        ui_element_data data = capture_quads();
        if (!m_visible)
        {
            data.groups.clear();
        }
        if (m_opacity <= 0.0f)
        {
            // Wholly transparent: nothing to draw.
            data.groups.clear();
        }
        else if (m_opacity < 1.0f)
        {
            // The fill's alpha and the border's are scaled; a border alpha kept above 0 still marks a text quad's
            // icon (rendering_engine/ui/label.hpp).
            const auto scaled = [this](uint8_t alpha, bool keep)
            {
                const auto value = static_cast<uint8_t>(std::lround(static_cast<float>(alpha) * m_opacity));
                return keep && alpha > 0 && value == 0 ? uint8_t{1} : value;
            };
            for (ui_quad_group& group : data.groups)
            {
                for (ui_vertex& vertex : group.vertices)
                {
                    vertex.color.a = scaled(vertex.color.a, false);
                    vertex.border_color.a = scaled(vertex.border_color.a, true);
                }
            }
        }
        if (m_clip)
        {
            data.clip = m_clip->as_clip();
        }
        if (m_mask)
        {
            data.mask = to_ui_mask(*m_mask);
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

    void element::set_opacity(float opacity)
    {
        opacity = std::clamp(opacity, 0.0f, 1.0f);
        if (opacity == m_opacity)
        {
            return;
        }
        m_opacity = opacity;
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

    void element::set_mask(const element_mask& mask)
    {
        if (m_mask && *m_mask == mask)
        {
            return;
        }
        m_mask = mask;
        changed();
    }

    void element::clear_mask()
    {
        if (!m_mask)
        {
            return;
        }
        m_mask.reset();
        changed();
    }

    bool element::clip_contains(const rect& drawable, const core::math::vec2& point) const
    {
        if (m_mask && !mask_contains(*m_mask, drawable, point))
        {
            return false;
        }
        if (!m_clip)
        {
            return true;
        }
        layout_rect upright = *m_clip;
        upright.rotation = 0.0f;
        return upright.contains(drawable, point);
    }
} // namespace rendering_engine::ui
