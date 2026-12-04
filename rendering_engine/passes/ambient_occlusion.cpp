// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/ambient_occlusion.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/constants.hpp>

namespace rendering_engine
{
    ambient_occlusion_sampling ambient_occlusion_sampling_for(ambient_occlusion_quality quality) noexcept
    {
        switch (quality)
        {
        case ambient_occlusion_quality::low:
            return {1, 4};
        case ambient_occlusion_quality::medium:
            return {2, 6};
        case ambient_occlusion_quality::high:
            return {4, 8};
        }
        return {2, 6};
    }

    float gtao_slice_visibility(const core::math::vec3& normal,
                                const core::math::vec3& view,
                                const core::math::vec3& direction,
                                float horizon_cos_positive,
                                float horizon_cos_negative) noexcept
    {
        constexpr float half_pi = core::math::pi * 0.5f;

        // The slice's plane holds the view vector and the direction; the
        // normal's projection onto it, and its angle n from the view vector
        // (positive toward the direction), bound the horizons each side.
        core::math::vec3 ortho = direction - view * core::math::dot(direction, view);
        const float ortho_length = core::math::length(ortho);
        if (ortho_length <= 1e-6f)
        {
            return 0.0f;
        }
        ortho = ortho * (1.0f / ortho_length);
        const core::math::vec3 axis = core::math::normalize(core::math::cross(ortho, view));
        const core::math::vec3 projected = normal - axis * core::math::dot(normal, axis);
        const float projected_length = core::math::length(projected);
        if (projected_length <= 1e-6f)
        {
            return 0.0f;
        }
        const float sign_n = core::math::dot(ortho, projected) >= 0.0f ? 1.0f : -1.0f;
        const float cos_n = std::clamp(core::math::dot(projected, view) / projected_length, 0.0f, 1.0f);
        const float n = sign_n * std::acos(cos_n);

        // A horizon below the normal's plane counts as that plane.
        const float cos_positive = std::max(horizon_cos_positive, std::cos(n + half_pi));
        const float cos_negative = std::max(horizon_cos_negative, std::cos(n - half_pi));
        float h0 = -std::acos(std::clamp(cos_negative, -1.0f, 1.0f));
        float h1 = std::acos(std::clamp(cos_positive, -1.0f, 1.0f));
        h0 = n + std::clamp(h0 - n, -half_pi, half_pi);
        h1 = n + std::clamp(h1 - n, -half_pi, half_pi);

        // The closed-form cosine-weighted integral of each arc.
        const float sin_n = std::sin(n);
        const float arc0 = (cos_n + 2.0f * h0 * sin_n - std::cos(2.0f * h0 - n)) * 0.25f;
        const float arc1 = (cos_n + 2.0f * h1 * sin_n - std::cos(2.0f * h1 - n)) * 0.25f;
        return projected_length * (arc0 + arc1);
    }

    float ambient_occlusion_shade(float visibility, float intensity) noexcept
    {
        const float clamped = std::clamp(visibility, 0.0f, 1.0f);
        return intensity <= 0.0f ? 1.0f : std::pow(clamped, intensity);
    }

    float ambient_occlusion_current_weight(uint32_t accumulated) noexcept
    {
        const uint32_t frames = std::min(accumulated + 1, ambient_occlusion_history_frames);
        return 1.0f / static_cast<float>(frames);
    }
} // namespace rendering_engine
