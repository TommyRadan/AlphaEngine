// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file view_history.hpp
 * @brief What a view carries from one frame to the next for temporal
 *        reprojection: the camera it was drawn from, that camera's
 *        unjittered view-projection and jitter, and the camera's cut count.
 *
 * Device-free so it is unit-testable. The renderer keeps one per view (one
 * today) and asks it at the top of each frame whether the previous frame is
 * usable to reproject against (@ref view_history::begin): not on the first
 * frame, after a frame without a camera, when another camera won the
 * arbitration, or on a camera cut (@ref camera_proxy::cut_revision moved),
 * where the game says the view jumped and nothing seen before may be
 * blended in. At the end of the frame it records this frame's state
 * (@ref view_history::end).
 */

#pragma once

#include <cstdint>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    /// The previous frame as one frame sees it; see @ref view_history::begin.
    struct view_reprojection
    {
        // Whether the previous frame was drawn by this frame's camera, with
        // no cut in between: only then do the fields below apply.
        bool has_previous{false};

        // Whether this frame's camera was cut since the previous frame.
        bool cut{false};

        // The previous frame's unjittered view-projection, when
        // @ref has_previous holds, and the jitter the previous frame was
        // rasterised with, whatever camera drew it.
        core::math::mat4 previous_view_projection{};
        core::math::vec2 previous_jitter{0.0f, 0.0f};
    };

    /// One view's frame-to-frame state; see the file comment.
    class ALPHA_API view_history
    {
    public:
        /**
         * @brief The previous frame as seen by a frame drawn through
         *        @p camera (null for none), whose proxy @p handle names, in
         *        the render space of @p render_origin
         *        (rendering_engine/render_origin.hpp): a previous frame drawn
         *        relative to another origin has its view-projection moved
         *        into this one's.
         */
        view_reprojection begin(const camera_proxy* camera,
                                camera_proxy_handle handle,
                                const core::math::dvec3& render_origin = {}) const;

        /**
         * @brief Records the frame just drawn through @p camera (null for
         *        none), named by @p handle, rasterised with @p jitter, in
         *        the render space of @p render_origin.
         */
        void end(const camera_proxy* camera,
                 camera_proxy_handle handle,
                 const core::math::vec2& jitter,
                 const core::math::dvec3& render_origin = {});

    private:
        core::math::mat4 m_view_projection{};
        core::math::vec2 m_jitter{0.0f, 0.0f};
        core::math::dvec3 m_render_origin{};
        camera_proxy_handle m_camera{};
        uint64_t m_cut_revision{0};
        bool m_valid{false};
    };
} // namespace rendering_engine
