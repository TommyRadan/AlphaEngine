// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file editor_camera.hpp
 * @brief @ref editor::fly_camera, the standalone editor's scene-view
 *        camera controller: a position, a yaw and a pitch, moved by the
 *        viewport's fly controls.
 *
 * Device-free and ImGui-free, so it compiles in every configuration and
 * the unit tests drive it directly; the editor feeds it the viewport's
 * keys and mouse motion and writes @ref fly_camera::pose onto its camera
 * node.
 */

#pragma once

#include <core/math/mat4.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>

namespace editor
{
    /**
     * @brief One frame of fly-camera input.
     *
     * @c move is in the camera's own frame: @c x forward, @c y right,
     * @c z up (world up, whatever the pitch), each in [-1, 1].
     * @c look is the mouse motion in pixels (+x right, +y down).
     */
    struct fly_input
    {
        core::math::vec3 move{0.0f, 0.0f, 0.0f};
        core::math::vec2 look{0.0f, 0.0f};
        // Multiplies the speed while held (Shift in the editor).
        bool fast{false};
        // Real seconds the frame took; the editor runs on real time.
        float seconds{0.0f};
    };

    /**
     * @brief A free-flying camera in the engine's world convention (+Z up,
     *        an identity orientation looking along +X).
     *
     * Yaw turns about world up, counter-clockwise seen from above; pitch
     * tilts the view up, clamped short of straight up or down so the basis
     * never degenerates. There is no roll.
     */
    struct fly_camera
    {
        /** @brief Furthest the pitch goes either way, in radians (just short of a quarter turn). */
        static constexpr float max_pitch = 1.55f;

        core::math::vec3 position{0.0f, 0.0f, 0.0f};
        float yaw{0.0f};
        float pitch{0.0f};
        // World units per second.
        float speed{5.0f};
        // Radians per pixel of mouse motion.
        float look_sensitivity{0.0035f};
        // Speed multiplier while fly_input::fast is held.
        float fast_multiplier{4.0f};

        /**
         * @brief The camera that sits where @p world places a camera,
         *        looking the way it looks: the translation, and the yaw and
         *        pitch of its forward (+X) axis. Roll is dropped.
         */
        static fly_camera from_world(const core::math::mat4& world) noexcept;

        /** @brief Unit direction the camera looks along. */
        core::math::vec3 forward() const noexcept;

        /** @brief Unit direction to the camera's right, level with the ground. */
        core::math::vec3 right() const noexcept;

        /** @brief The camera's orientation: forward along @ref forward, up as close to world up as the pitch allows. */
        core::math::quat orientation() const noexcept;

        /** @brief Turns by @p input's look, then moves by its move over its seconds. */
        void apply(const fly_input& input) noexcept;
    };
} // namespace editor
