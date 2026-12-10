// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/view_history.hpp>

namespace rendering_engine
{
    view_reprojection view_history::begin(const camera_proxy* camera,
                                          camera_proxy_handle handle,
                                          const core::math::dvec3& render_origin) const
    {
        view_reprojection result{};
        const bool same_camera = m_valid && camera != nullptr && handle == m_camera;
        result.cut = same_camera && camera->cut_revision != m_cut_revision;
        result.has_previous = same_camera && !result.cut;
        if (result.has_previous)
        {
            // A point at p in this frame's render space was at
            // p + (origin - previous origin) in the previous frame's.
            result.previous_view_projection =
                render_origin == m_render_origin
                    ? m_view_projection
                    : m_view_projection *
                          core::math::translate(core::math::relative_to(render_origin, m_render_origin));
        }
        result.previous_jitter = m_jitter;
        return result;
    }

    void view_history::end(const camera_proxy* camera,
                           camera_proxy_handle handle,
                           const core::math::vec2& jitter,
                           const core::math::dvec3& render_origin)
    {
        m_valid = camera != nullptr;
        m_jitter = jitter;
        m_render_origin = render_origin;
        if (camera == nullptr)
        {
            m_camera = {};
            return;
        }
        m_view_projection = camera->projection * camera->view;
        m_camera = handle;
        m_cut_revision = camera->cut_revision;
    }
} // namespace rendering_engine
