// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/procedural_sky.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <rendering_engine/lighting/environment_probe.hpp>

namespace math = core::math;

math::vec3 rendering_engine::sky_radiance(const procedural_sky& sky, const math::vec3& direction)
{
    math::vec3 color;
    if (direction.z >= 0.0f)
    {
        color = math::lerp(sky.horizon, sky.zenith, std::pow(direction.z, sky.zenith_exponent));
    }
    else
    {
        color = math::lerp(sky.horizon, sky.ground, std::pow(-direction.z, sky.ground_exponent));
    }

    const math::vec3 sun = math::normalize(sky.sun_direction);
    const float s = std::max(math::dot(direction, sun), 0.0f);
    const float disk = std::pow(s, sky.sun_sharpness) * sky.sun_intensity;
    const float glow = std::pow(s, sky.glow_sharpness) * sky.glow_intensity;
    color += sky.sun_color * (disk + glow);
    return color;
}

std::array<std::vector<float>, 6> rendering_engine::generate_sky_faces(const procedural_sky& sky, uint32_t face_size)
{
    std::array<std::vector<float>, 6> faces{};
    for (int face = 0; face < 6; ++face)
    {
        std::vector<float>& data = faces[static_cast<std::size_t>(face)];
        data.resize(static_cast<std::size_t>(face_size) * face_size * 4);
        for (uint32_t y = 0; y < face_size; ++y)
        {
            for (uint32_t x = 0; x < face_size; ++x)
            {
                const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(face_size);
                const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(face_size);
                const math::vec3 color = sky_radiance(sky, cube_face_direction(face, u, v));
                float* texel = &data[(static_cast<std::size_t>(y) * face_size + x) * 4];
                texel[0] = color.x;
                texel[1] = color.y;
                texel[2] = color.z;
                texel[3] = 1.0f;
            }
        }
    }
    return faces;
}
