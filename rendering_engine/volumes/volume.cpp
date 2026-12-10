// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/volumes/volume.hpp>

#include <algorithm>
#include <cmath>

#include <assets/volume_grid.hpp>

namespace rendering_engine
{
    bool volume_drawn(const volume_proxy& proxy) noexcept
    {
        return proxy.active && proxy.settings.enabled && proxy.settings.asset != nullptr &&
               proxy.settings.asset->find("density") != nullptr;
    }

    core::math::aabb volume_world_bounds(const volume_proxy& proxy) noexcept
    {
        const assets::volume_grid* density =
            proxy.settings.asset != nullptr ? proxy.settings.asset->find("density") : nullptr;
        if (density == nullptr)
        {
            return {};
        }
        return core::math::transform(core::math::aabb{density->world_min, density->world_max}, proxy.world);
    }

    core::math::vec3 blackbody_color(float kelvin) noexcept
    {
        // Kim et al., "Design of Advanced Color Temperature Control System
        // for HDTV Applications" (2002): the CIE 1931 chromaticity of the
        // Planckian locus from 1667 K to 25000 K.
        const float t = std::clamp(std::isfinite(kelvin) ? kelvin : 1667.0f, 1667.0f, 25000.0f);
        const float t1 = 1.0e3f / t;
        const float t2 = t1 * t1;
        const float t3 = t2 * t1;
        const float x = t <= 4000.0f ? -0.2661239f * t3 - 0.2343589f * t2 + 0.8776956f * t1 + 0.179910f
                                     : -3.0258469f * t3 + 2.1070379f * t2 + 0.2226347f * t1 + 0.240390f;
        const float x2 = x * x;
        const float x3 = x2 * x;
        float y = 0.0f;
        if (t <= 2222.0f)
        {
            y = -1.1063814f * x3 - 1.34811020f * x2 + 2.18555832f * x - 0.20219683f;
        }
        else if (t <= 4000.0f)
        {
            y = -0.9549476f * x3 - 1.37418593f * x2 + 2.09137015f * x - 0.16748867f;
        }
        else
        {
            y = 3.0817580f * x3 - 5.87338670f * x2 + 3.75112997f * x - 0.37001483f;
        }
        // XYZ of luminance 1, then linear Rec. 709, clipped to the gamut and
        // brought back to luminance 1.
        const float big_x = x / y;
        const float big_z = (1.0f - x - y) / y;
        const float r = std::max(3.2404542f * big_x - 1.5371385f - 0.4985314f * big_z, 0.0f);
        const float g = std::max(-0.9692660f * big_x + 1.8760108f + 0.0415560f * big_z, 0.0f);
        const float b = std::max(0.0556434f * big_x - 0.2040259f + 1.0572252f * big_z, 0.0f);
        const float luminance = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        return core::math::vec3{r, g, b} / std::max(luminance, 1e-6f);
    }

    core::math::vec3 volume_emission(float kelvin, float emission_strength) noexcept
    {
        if (!(kelvin > 798.0f) || !(emission_strength > 0.0f))
        {
            return core::math::vec3{0.0f};
        }
        const float relative = kelvin / 1500.0f;
        const float glow = std::min((kelvin - 798.0f) / 200.0f, 1.0f);
        return blackbody_color(kelvin) * (emission_strength * relative * relative * relative * relative * glow);
    }
} // namespace rendering_engine
