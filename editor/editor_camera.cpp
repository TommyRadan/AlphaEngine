// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <editor/editor_camera.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/math.hpp>

namespace editor
{
    fly_camera fly_camera::from_world(const core::math::mat4& world) noexcept
    {
        fly_camera camera;
        camera.position = core::math::vec3{world.m[12], world.m[13], world.m[14]};
        core::math::vec3 forward{world.m[0], world.m[1], world.m[2]};
        const float length = core::math::length(forward);
        if (length > 1.0e-6f)
        {
            forward = forward / length;
            camera.yaw = std::atan2(forward.y, forward.x);
            camera.pitch = std::clamp(std::asin(std::clamp(forward.z, -1.0f, 1.0f)), -max_pitch, max_pitch);
        }
        return camera;
    }

    core::math::vec3 fly_camera::forward() const noexcept
    {
        const float level = std::cos(pitch);
        return core::math::vec3{level * std::cos(yaw), level * std::sin(yaw), std::sin(pitch)};
    }

    core::math::vec3 fly_camera::right() const noexcept
    {
        return core::math::vec3{std::sin(yaw), -std::cos(yaw), 0.0f};
    }

    core::math::quat fly_camera::orientation() const noexcept
    {
        return core::math::quat_look_at(forward(), core::math::world_up);
    }

    void fly_camera::apply(const fly_input& input) noexcept
    {
        yaw -= input.look.x * look_sensitivity;
        pitch = std::clamp(pitch - input.look.y * look_sensitivity, -max_pitch, max_pitch);
        // Keeps the yaw in (-pi, pi] so a long session does not lose precision.
        yaw = std::remainder(yaw, core::math::two_pi);

        const float distance = speed * (input.fast ? fast_multiplier : 1.0f) * input.seconds;
        position = position +
                   (forward() * input.move.x + right() * input.move.y + core::math::world_up * input.move.z) * distance;
    }
} // namespace editor
