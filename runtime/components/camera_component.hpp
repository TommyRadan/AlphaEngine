// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file camera_component.hpp
 * @brief Component that binds a camera to a node.
 */

#pragma once

#include <cstdint>
#include <memory>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <core/math/transform.hpp>
#include <rendering_engine/camera/camera.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    struct render_world;
}

namespace runtime
{
    struct node;

    /**
     * @brief Gives a node a camera.
     *
     * Owns the camera's settings — a @ref rendering_engine::camera
     * (perspective or orthographic) on the heap, its lens and its rank —, a
     * local @ref offset from the node, and the
     * @ref rendering_engine::camera_proxy the renderer views the frame
     * through, which lives in @c owner.scene()->world() and is named by a
     * handle. @ref on_attach creates the proxy, a candidate for the active
     * camera, and hands the camera the world's drawable aspect.
     *
     * The proxy follows the node through @ref extract, which the world's
     * render extraction (@ref runtime::extract_render_proxies) calls once per
     * frame, after every update has moved the nodes: the camera's world pose
     * is the node's composed with the offset (@ref world_matrix), so a camera
     * under an animated node (a turntable rig, a chase cam) follows it. The
     * view is re-derived only when the node or the offset moved, and the
     * projection and frustum only when the pose or the lens (including a
     * new aspect: the drawable's, or the camera's render texture's, times
     * the shape of its viewport) changed; the rank, culling mask, target,
     * viewport, render scale and lens settings (the focus and aperture of
     * @c camera::lens) are copied every frame. Orient it with
     * @c node::look_at and rank it against other cameras with @c camera::set_priority / @c set_main.
     *
     * @ref on_active_changed enables / disables the camera with its node, so
     * a disabled subtree's camera drops out of the arbitration and the next
     * candidate renders; @ref on_destroy destroys the proxy, so destroying
     * the node (or removing the component) promotes the runner-up
     * automatically.
     */
    struct ALPHA_API camera_component
    {
        /** @brief Empty component — owns no camera. */
        camera_component() = default;

        /** @brief Takes ownership of @p camera, which gets its proxy on attach. */
        explicit camera_component(std::unique_ptr<rendering_engine::camera> camera);

        /**
         * @brief Creates the camera's proxy in @c owner.scene()->world() and
         *        hands the camera the world's drawable aspect.
         */
        void on_attach(node& owner);

        /** @brief Destroys the camera's proxy. Called before the component is freed. */
        void on_destroy();

        /**
         * @brief Writes the camera's pose (when @p owner or the offset moved),
         *        lens and rank into its proxy. Called once per frame by the
         *        render extraction; a component without a proxy does nothing.
         */
        void extract(const node& owner);

        /**
         * @brief Enables the camera when the owning node becomes effectively
         *        active and disables it when it does not, so the world's
         *        arbitration skips a disabled node's camera.
         *
         * Called by @ref node::set_active.
         */
        void on_active_changed(node& owner, bool active);

        /** @brief The owned camera's settings, or @c nullptr for an empty component. */
        rendering_engine::camera* get() const noexcept
        {
            return m_camera.get();
        }

        /** @brief The camera's proxy in its scene's world; invalid until attached. */
        rendering_engine::camera_proxy_handle proxy() const noexcept
        {
            return m_proxy;
        }

        /**
         * @brief The camera's pose relative to its node (identity unless set).
         *        Never parented: the node's world matrix is composed with it
         *        at extraction.
         */
        core::transform& offset() noexcept
        {
            return m_offset;
        }

        /** @copydoc offset() */
        const core::transform& offset() const noexcept
        {
            return m_offset;
        }

        /** @brief The camera's world matrix under @p owner: the node's world matrix times the offset. */
        core::math::dmat4 world_matrix(const node& owner) const;

        /**
         * @brief Marks a camera cut: the view jumps (a cutscene shot, a
         *        teleport, a respawn), so the next frame drawn through this
         *        camera blends in nothing from before it.
         *
         * The temporal-AA history restarts and the motion vectors report no
         * motion for that frame, so a cut leaves no smear of the previous
         * shot. Moving the camera without a cut keeps reprojecting, which is
         * right for continuous motion however fast. Takes effect at the next
         * render extraction; cuts made within one frame count as one.
         */
        void cut() noexcept
        {
            ++m_cut_revision;
        }

        /** @brief How many times @ref cut was called; the proxy carries it as its cut revision. */
        uint64_t cut_revision() const noexcept
        {
            return m_cut_revision;
        }

    private:
        std::unique_ptr<rendering_engine::camera> m_camera;
        core::transform m_offset;

        // The world the proxy lives in (the owning scene's) and the proxy.
        rendering_engine::render_world* m_world{nullptr};
        rendering_engine::camera_proxy_handle m_proxy{};

        // The world-matrix stamp of the node and the pose stamp of the offset
        // the proxy's view was last derived from, and the aspect ratio the
        // camera was last handed (0 for none).
        uint64_t m_node_version{0};
        uint64_t m_origin_revision{0};
        uint64_t m_offset_version{0};
        float m_applied_aspect{0.0f};

        // The cut count @ref cut advances and the extraction copies into the
        // proxy.
        uint64_t m_cut_revision{0};
    };
} // namespace runtime
