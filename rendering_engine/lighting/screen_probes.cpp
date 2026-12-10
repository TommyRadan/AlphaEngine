// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/screen_probes.hpp>

#include <algorithm>
#include <cmath>

namespace rendering_engine
{
    namespace
    {
        constexpr float pi = 3.14159265358979f;
        // The order-zero and order-one basis constants.
        constexpr float y0 = 0.282095f;
        constexpr float y1 = 0.488603f;
    } // namespace

    std::array<uint32_t, 2> screen_probe_pixel(uint32_t column, uint32_t row, uint32_t width, uint32_t height) noexcept
    {
        const uint32_t half = screen_probe_spacing / 2;
        return {std::min(column * screen_probe_spacing + half, width > 0 ? width - 1 : 0u),
                std::min(row * screen_probe_spacing + half, height > 0 ? height - 1 : 0u)};
    }

    core::math::vec3 screen_probe_direction(uint32_t index, uint32_t count) noexcept
    {
        // Points spread down the sphere's axis, each turned by the golden
        // angle from the one before.
        const float z = 1.0f - (2.0f * static_cast<float>(index) + 1.0f) / static_cast<float>(std::max(count, 1u));
        const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
        const float phi = static_cast<float>(index) * 2.39996323f;
        return {r * std::cos(phi), r * std::sin(phi), z};
    }

    screen_probe_sh screen_probe_basis(const core::math::vec3& d) noexcept
    {
        return {y0, y1 * d.y, y1 * d.z, y1 * d.x};
    }

    float screen_probe_irradiance(const screen_probe_sh& sh, const core::math::vec3& n) noexcept
    {
        // The cosine lobe's convolution: pi for order zero, 2 pi / 3 for
        // order one.
        const screen_probe_sh basis = screen_probe_basis(n);
        const float e =
            pi * sh[0] * basis[0] + (2.0f * pi / 3.0f) * (sh[1] * basis[1] + sh[2] * basis[2] + sh[3] * basis[3]);
        return std::max(e, 0.0f);
    }

    screen_probe_sh
    screen_probe_blend(const screen_probe_sh& history, const screen_probe_sh& current, bool history_valid) noexcept
    {
        if (!history_valid)
        {
            return current;
        }
        screen_probe_sh blended{};
        for (std::size_t i = 0; i < blended.size(); ++i)
        {
            blended[i] = history[i] * screen_probe_history_weight + current[i] * (1.0f - screen_probe_history_weight);
        }
        return blended;
    }

    float screen_probe_depth_weight(float pixel_depth, float probe_depth) noexcept
    {
        const float tolerance = std::max(0.1f * std::fabs(pixel_depth), 1e-4f);
        return std::max(0.0f, 1.0f - std::fabs(pixel_depth - probe_depth) / tolerance);
    }

    core::math::mat4 screen_probe_rotation(uint64_t frame) noexcept
    {
        // An axis and an angle from the frame's low-discrepancy draws.
        const auto f = static_cast<double>(frame % 1048576u);
        const auto u = static_cast<float>(std::fmod(f * 0.618033988749895, 1.0));
        const auto v = static_cast<float>(std::fmod(f * 0.754877666246693, 1.0));
        const auto w = static_cast<float>(std::fmod(f * 0.569840290998053, 1.0));
        const float z = 2.0f * u - 1.0f;
        const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
        const float phi = 2.0f * pi * v;
        const core::math::vec3 axis{r * std::cos(phi), r * std::sin(phi), z};
        const float angle = 2.0f * pi * w;
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        const float t = 1.0f - c;

        // Rodrigues' rotation, column-major: element (row, column) at
        // m[column * 4 + row].
        core::math::mat4 m{};
        m.m[0] = t * axis.x * axis.x + c;
        m.m[1] = t * axis.x * axis.y + s * axis.z;
        m.m[2] = t * axis.x * axis.z - s * axis.y;
        m.m[4] = t * axis.x * axis.y - s * axis.z;
        m.m[5] = t * axis.y * axis.y + c;
        m.m[6] = t * axis.y * axis.z + s * axis.x;
        m.m[8] = t * axis.x * axis.z + s * axis.y;
        m.m[9] = t * axis.y * axis.z - s * axis.x;
        m.m[10] = t * axis.z * axis.z + c;
        return m;
    }
} // namespace rendering_engine
