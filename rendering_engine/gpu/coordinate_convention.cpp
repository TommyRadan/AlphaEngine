// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/coordinate_convention.hpp>

namespace rendering_engine::gpu
{
    core::math::mat4 cube_face_projection(const core::math::mat4& projection) noexcept
    {
        return core::math::scale(core::math::vec3{1.0f, -1.0f, 1.0f}) * projection;
    }
} // namespace rendering_engine::gpu
