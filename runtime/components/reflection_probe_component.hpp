// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file reflection_probe_component.hpp
 * @brief Component that places a local reflection probe at a node.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include <assets/reflection_capture.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <runtime/render_pose_stamp.hpp>

namespace rendering_engine
{
    struct render_world;
}

namespace runtime
{
    struct node;
    struct engine_services;

    /** @brief A baked capture (a @c .probe.ktx2 asset) as a probe holds it: the file it came from and its levels. */
    struct reflection_capture_asset
    {
        /** @brief The VFS path it was read from, which a scene file names it by. */
        std::string path;
        assets::reflection_capture capture;
    };

    /**
     * @brief Reads the baked capture at @p path, a VFS path under the
     *        content root, or the cooked file @p services' asset database
     *        names for it; null, with the reason logged, when there is none
     *        or it is not one.
     */
    ALPHA_API std::shared_ptr<const reflection_capture_asset> load_reflection_capture(const std::string& path,
                                                                                      const engine_services* services);

    /**
     * @brief Gives a node a local reflection probe: the scene captured around
     *        the node, which the lit materials inside the probe's box reflect
     *        in place of the environment.
     *
     * The probe captures from the node's world translation and its box is
     * centred there, turned with the node and @ref size across (the node's
     * scale is left out, so a scaled parent does not stretch the box). The
     * box both bounds where the probe counts, fading over
     * @ref blend_distance inside its faces, and is what its reflections are
     * projected onto, so it should fit the room it stands in.
     *
     * Owns the @ref rendering_engine::reflection_probe_proxy in
     * @c owner.scene()->world(), created by @ref on_attach and destroyed by
     * @ref on_destroy. @ref extract, which the render extraction calls once
     * per frame, writes the settings and the pose into it; the renderer
     * captures the probe again (a face per frame) whenever the node moves,
     * a setting changes, or @ref capture asks, keeping its earlier capture
     * in use until the new one is in. A disabled node's probe is neither
     * captured nor blended.
     *
     * With a @ref baked_capture the probe is not captured at all: the
     * renderer takes the baked levels in its place, from the first frame,
     * and keeps them as the node moves. A tool bakes one with
     * @ref save_capture once the probe is captured.
     */
    struct ALPHA_API reflection_probe_component
    {
        reflection_probe_component() = default;

        /** @brief Creates the probe's proxy in the node's scene's world. */
        void on_attach(node& owner);

        /** @brief Destroys the probe's proxy. Called before the component is freed. */
        void on_destroy();

        /** @brief Writes the settings and the pose into the proxy. Called once per frame by the render extraction. */
        void extract(const node& owner);

        /** @brief Takes the probe out of, or puts it back into, the frame with its node. */
        void on_active_changed(node& owner, bool active);

        /** @brief The box's size along the node's axes, in world units; 10 by default. */
        const core::math::vec3& size() const noexcept
        {
            return m_size;
        }

        /** @brief Sets @ref size; each axis at least a hundredth of a unit. */
        void set_size(const core::math::vec3& size) noexcept;

        /** @brief How far inside the box's faces the probe fades in, in world units; 0.5 by default. */
        float blend_distance() const noexcept
        {
            return m_blend_distance;
        }

        /** @brief Sets @ref blend_distance, at least 0. */
        void set_blend_distance(float distance) noexcept;

        /** @brief Scale on the captured light; 1 by default. */
        float intensity() const noexcept
        {
            return m_intensity;
        }

        /** @brief Sets @ref intensity, at least 0. */
        void set_intensity(float intensity) noexcept;

        /** @brief Where boxes overlap, the higher priority blends first; 0 by default. */
        int priority() const noexcept
        {
            return m_priority;
        }

        /** @brief Sets @ref priority. */
        void set_priority(int priority) noexcept;

        /** @brief Has the probe captured again, as after a change to the scene it reflects. */
        void capture() noexcept;

        /** @brief The baked capture the probe takes in place of capturing, or null; null by default. */
        const std::shared_ptr<const reflection_capture_asset>& baked_capture() const noexcept
        {
            return m_baked;
        }

        /** @brief Sets @ref baked_capture; null has the probe captured at run time. */
        void set_baked_capture(std::shared_ptr<const reflection_capture_asset> capture) noexcept;

        /**
         * @brief Writes the probe's current capture, read back from the
         *        renderer of @p owner's engine, as a @c .probe.ktx2 file at
         *        @p path through the VFS; false, with the reason in @p error,
         *        before the probe is captured or when the file cannot be
         *        written. Waits for the GPU: a tool's call, not a frame's.
         */
        bool save_capture(const node& owner, const std::string& path, std::string& error) const;

        /** @brief The probe's proxy in its scene's world; invalid until attached. */
        rendering_engine::reflection_probe_proxy_handle proxy() const noexcept
        {
            return m_proxy;
        }

    private:
        core::math::vec3 m_size{10.0f, 10.0f, 10.0f};
        float m_blend_distance{0.5f};
        float m_intensity{1.0f};
        int m_priority{0};
        bool m_active{true};

        // Moved by every change a capture follows; written into the proxy.
        uint64_t m_revision{1};

        std::shared_ptr<const reflection_capture_asset> m_baked{};

        rendering_engine::render_world* m_world{nullptr};
        rendering_engine::reflection_probe_proxy_handle m_proxy{};
        render_pose_stamp m_placed{};
    };
} // namespace runtime
