// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/math/trs.hpp>

namespace core::math
{
    trs lerp(const trs& a, const trs& b, float t) noexcept
    {
        trs result;
        result.translation = lerp(a.translation, b.translation, t);
        result.rotation = slerp(a.rotation, b.rotation, t);
        result.scale = lerp(a.scale, b.scale, t);
        return result;
    }

    mat4 to_mat4(const trs& pose) noexcept
    {
        return translate(pose.translation) * to_mat4(pose.rotation) * scale(pose.scale);
    }

    trs to_trs(const mat4& matrix) noexcept
    {
        const vec3 x_axis{matrix.m[0], matrix.m[1], matrix.m[2]};
        const vec3 y_axis{matrix.m[4], matrix.m[5], matrix.m[6]};
        const vec3 z_axis{matrix.m[8], matrix.m[9], matrix.m[10]};
        trs pose;
        pose.translation = vec3{matrix.m[12], matrix.m[13], matrix.m[14]};
        pose.scale = vec3{length(x_axis), length(y_axis), length(z_axis)};
        constexpr float degenerate = 1.0e-8f;
        if (pose.scale.x < degenerate || pose.scale.y < degenerate || pose.scale.z < degenerate)
        {
            return pose;
        }
        // Gram-Schmidt, so a sheared matrix still yields a rotation.
        vec3 x_unit = x_axis / pose.scale.x;
        vec3 y_unit = y_axis - x_unit * dot(y_axis, x_unit);
        const float y_length = length(y_unit);
        if (y_length < degenerate)
        {
            return pose;
        }
        y_unit = y_unit / y_length;
        vec3 z_unit = cross(x_unit, y_unit);
        if (dot(z_unit, z_axis) < 0.0f)
        {
            // A mirroring matrix: fold the reflection into the X scale.
            pose.scale.x = -pose.scale.x;
            x_unit = -x_unit;
            z_unit = -z_unit;
        }
        pose.rotation = normalize(quat_from_basis(x_unit, y_unit, z_unit));
        return pose;
    }
} // namespace core::math
