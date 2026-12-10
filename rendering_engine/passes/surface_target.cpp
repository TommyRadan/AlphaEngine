// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/surface_target.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/math.hpp>

namespace rendering_engine
{
    namespace
    {
        float sign_of(float value)
        {
            return value >= 0.0f ? 1.0f : -1.0f;
        }
    } // namespace

    core::math::vec2 encode_surface_normal(const core::math::vec3& n)
    {
        const float sum = std::abs(n.x) + std::abs(n.y) + std::abs(n.z);
        const core::math::vec3 p = sum > 0.0f ? n / sum : core::math::vec3{0.0f, 0.0f, 1.0f};
        core::math::vec2 folded{p.x, p.y};
        if (p.z < 0.0f)
        {
            folded = core::math::vec2{(1.0f - std::abs(p.y)) * sign_of(p.x), (1.0f - std::abs(p.x)) * sign_of(p.y)};
        }
        return core::math::vec2{folded.x * 0.5f + 0.5f, folded.y * 0.5f + 0.5f};
    }

    core::math::vec3 decode_surface_normal(const core::math::vec2& encoded)
    {
        const float x = encoded.x * 2.0f - 1.0f;
        const float y = encoded.y * 2.0f - 1.0f;
        core::math::vec3 n{x, y, 1.0f - std::abs(x) - std::abs(y)};
        if (n.z < 0.0f)
        {
            const float folded_x = (1.0f - std::abs(n.y)) * sign_of(n.x);
            const float folded_y = (1.0f - std::abs(n.x)) * sign_of(n.y);
            n.x = folded_x;
            n.y = folded_y;
        }
        return core::math::normalize(n);
    }

    core::math::vec4 encode_surface(const core::math::vec3& normal, float roughness)
    {
        const core::math::vec2 encoded = encode_surface_normal(normal);
        return core::math::vec4{encoded.x, encoded.y, std::clamp(roughness, 0.0f, 1.0f), 1.0f};
    }

    decoded_surface decode_surface(const core::math::vec4& texel)
    {
        decoded_surface surface;
        surface.drawn = texel.w > 0.5f;
        if (surface.drawn)
        {
            surface.normal = decode_surface_normal(core::math::vec2{texel.x, texel.y});
            surface.roughness = std::clamp(texel.z, 0.0f, 1.0f);
        }
        return surface;
    }
} // namespace rendering_engine
