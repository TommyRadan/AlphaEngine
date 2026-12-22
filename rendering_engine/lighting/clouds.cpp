// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/clouds.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

#include <core/job_pool.hpp>
#include <rendering_engine/lighting/atmosphere.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/wind/wind_field.hpp>

namespace math = core::math;

namespace
{
    // A 32-bit integer hash (Wang's, then a multiply-xorshift round),
    // which the noises draw their feature points and gradients from.
    uint32_t hash(uint32_t x) noexcept
    {
        x = (x ^ 61u) ^ (x >> 16u);
        x *= 9u;
        x ^= x >> 4u;
        x *= 0x27d4eb2du;
        x ^= x >> 15u;
        return x;
    }

    uint32_t hash3(uint32_t x, uint32_t y, uint32_t z, uint32_t seed) noexcept
    {
        return hash(x * 73856093u ^ hash(y * 19349663u ^ hash(z * 83492791u ^ seed)));
    }

    float unit_float(uint32_t h) noexcept
    {
        return static_cast<float>(h & 0x00ffffffu) / static_cast<float>(0x01000000u);
    }

    // @p v wrapped into [0, @p period).
    uint32_t wrap(int v, uint32_t period) noexcept
    {
        const int p = static_cast<int>(period);
        return static_cast<uint32_t>(((v % p) + p) % p);
    }

    float fade(float t) noexcept
    {
        return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    }

    // The gradient of lattice point (@p x, @p y, @p z) dotted with the
    // offset (@p dx, @p dy, @p dz): one of the twelve edge directions of a
    // cube, as Perlin's improved noise picks them.
    float gradient_dot(uint32_t h, float dx, float dy, float dz) noexcept
    {
        switch (h % 12u)
        {
        case 0:
            return dx + dy;
        case 1:
            return -dx + dy;
        case 2:
            return dx - dy;
        case 3:
            return -dx - dy;
        case 4:
            return dx + dz;
        case 5:
            return -dx + dz;
        case 6:
            return dx - dz;
        case 7:
            return -dx - dz;
        case 8:
            return dy + dz;
        case 9:
            return -dy + dz;
        case 10:
            return dy - dz;
        default:
            return -dy - dz;
        }
    }

    uint8_t to_byte(float v) noexcept
    {
        return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    }

    // Worley fBm of three octaves from @p cells cells: the octaves weighed
    // 0.625, 0.25 and 0.125, each doubling the cell count.
    float worley_fbm(float a, float b, float c) noexcept
    {
        return a * 0.625f + b * 0.25f + c * 0.125f;
    }

    // Runs @p body for every slice in [0, @p count), over @p jobs when given.
    template<typename Body>
    void for_each_slice(core::job_pool* jobs, uint32_t count, const Body& body)
    {
        if (jobs != nullptr)
        {
            jobs->parallel_for(count, [&body](std::size_t slice) { body(static_cast<uint32_t>(slice)); }, 1);
            return;
        }
        for (uint32_t slice = 0; slice < count; ++slice)
        {
            body(slice);
        }
    }

    // The noises' seeds, one per octave family.
    constexpr uint32_t shape_seed = 0x5eed0001u;
    constexpr uint32_t perlin_seed = 0x5eed0002u;
    constexpr uint32_t detail_seed = 0x5eed0003u;
    constexpr uint32_t weather_seed = 0x5eed0004u;
    constexpr uint32_t height_seed = 0x5eed0005u;
} // namespace

bool rendering_engine::operator==(const cloud_settings& a, const cloud_settings& b) noexcept
{
    return a.enabled == b.enabled && a.bottom == b.bottom && a.thickness == b.thickness && a.coverage == b.coverage &&
           a.density == b.density && a.shape_scale == b.shape_scale && a.detail_scale == b.detail_scale &&
           a.weather_scale == b.weather_scale && a.detail_strength == b.detail_strength && a.wind == b.wind &&
           a.forward_scattering == b.forward_scattering && a.back_scattering == b.back_scattering &&
           a.back_weight == b.back_weight && a.ambient_strength == b.ambient_strength &&
           a.fade_distance == b.fade_distance && a.max_distance == b.max_distance && a.steps == b.steps &&
           a.light_steps == b.light_steps;
}

float rendering_engine::tileable_worley(const math::vec3& p, uint32_t cells, uint32_t seed) noexcept
{
    const float n = static_cast<float>(cells);
    const math::vec3 q = p * n;
    const int cx = static_cast<int>(std::floor(q.x));
    const int cy = static_cast<int>(std::floor(q.y));
    const int cz = static_cast<int>(std::floor(q.z));
    float nearest = 4.0f;
    for (int dz = -1; dz <= 1; ++dz)
    {
        for (int dy = -1; dy <= 1; ++dy)
        {
            for (int dx = -1; dx <= 1; ++dx)
            {
                const int x = cx + dx;
                const int y = cy + dy;
                const int z = cz + dz;
                // The feature point of the wrapped cell, placed in the
                // unwrapped one, so the field repeats every cells.
                const uint32_t h = hash3(wrap(x, cells), wrap(y, cells), wrap(z, cells), seed);
                const math::vec3 feature{static_cast<float>(x) + unit_float(h),
                                         static_cast<float>(y) + unit_float(hash(h)),
                                         static_cast<float>(z) + unit_float(hash(hash(h)))};
                const math::vec3 d = q - feature;
                nearest = std::min(nearest, math::dot(d, d));
            }
        }
    }
    return 1.0f - std::clamp(std::sqrt(nearest), 0.0f, 1.0f);
}

float rendering_engine::tileable_perlin(const math::vec3& p, uint32_t period, uint32_t seed) noexcept
{
    const float n = static_cast<float>(period);
    const math::vec3 q = p * n;
    const int x0 = static_cast<int>(std::floor(q.x));
    const int y0 = static_cast<int>(std::floor(q.y));
    const int z0 = static_cast<int>(std::floor(q.z));
    const float fx = q.x - static_cast<float>(x0);
    const float fy = q.y - static_cast<float>(y0);
    const float fz = q.z - static_cast<float>(z0);

    float corners[8];
    for (int i = 0; i < 8; ++i)
    {
        const int ox = i & 1;
        const int oy = (i >> 1) & 1;
        const int oz = (i >> 2) & 1;
        const uint32_t h = hash3(wrap(x0 + ox, period), wrap(y0 + oy, period), wrap(z0 + oz, period), seed);
        corners[i] =
            gradient_dot(h, fx - static_cast<float>(ox), fy - static_cast<float>(oy), fz - static_cast<float>(oz));
    }
    const float u = fade(fx);
    const float v = fade(fy);
    const float w = fade(fz);
    const auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
    const float x00 = lerp(corners[0], corners[1], u);
    const float x10 = lerp(corners[2], corners[3], u);
    const float x01 = lerp(corners[4], corners[5], u);
    const float x11 = lerp(corners[6], corners[7], u);
    const float value = lerp(lerp(x00, x10, v), lerp(x01, x11, v), w);
    return std::clamp(value * 0.5f + 0.5f, 0.0f, 1.0f);
}

rendering_engine::cloud_noise_volume rendering_engine::generate_cloud_shape_noise(uint32_t size, core::job_pool* jobs)
{
    cloud_noise_volume volume{};
    volume.size = size;
    volume.texels.assign(static_cast<std::size_t>(size) * size * size * 4, 0);
    for_each_slice(jobs,
                   size,
                   [&](uint32_t z)
                   {
                       for (uint32_t y = 0; y < size; ++y)
                       {
                           for (uint32_t x = 0; x < size; ++x)
                           {
                               const math::vec3 p{(static_cast<float>(x) + 0.5f) / static_cast<float>(size),
                                                  (static_cast<float>(y) + 0.5f) / static_cast<float>(size),
                                                  (static_cast<float>(z) + 0.5f) / static_cast<float>(size)};
                               // Worley at five frequencies, shared by the four channels.
                               const float w4 = tileable_worley(p, 4, shape_seed);
                               const float w8 = tileable_worley(p, 8, shape_seed + 1);
                               const float w16 = tileable_worley(p, 16, shape_seed + 2);
                               const float w32 = tileable_worley(p, 32, shape_seed + 3);
                               const float w64 = tileable_worley(p, 64, shape_seed + 4);
                               const float perlin = tileable_perlin(p, 4, perlin_seed) * 0.5f +
                                                    tileable_perlin(p, 8, perlin_seed + 1) * 0.3f +
                                                    tileable_perlin(p, 16, perlin_seed + 2) * 0.2f;
                               const float low = worley_fbm(w4, w8, w16);
                               // Perlin-Worley: the Perlin fBm lifted toward 1 where the
                               // Worley cells are, so the billows round the noise.
                               const float perlin_worley = low + perlin * (1.0f - low);
                               uint8_t* texel =
                                   &volume.texels[((static_cast<std::size_t>(z) * size + y) * size + x) * 4];
                               texel[0] = to_byte(perlin_worley);
                               texel[1] = to_byte(low);
                               texel[2] = to_byte(worley_fbm(w8, w16, w32));
                               texel[3] = to_byte(worley_fbm(w16, w32, w64));
                           }
                       }
                   });
    return volume;
}

rendering_engine::cloud_noise_volume rendering_engine::generate_cloud_detail_noise(uint32_t size, core::job_pool* jobs)
{
    cloud_noise_volume volume{};
    volume.size = size;
    volume.texels.assign(static_cast<std::size_t>(size) * size * size * 4, 0);
    for_each_slice(jobs,
                   size,
                   [&](uint32_t z)
                   {
                       for (uint32_t y = 0; y < size; ++y)
                       {
                           for (uint32_t x = 0; x < size; ++x)
                           {
                               const math::vec3 p{(static_cast<float>(x) + 0.5f) / static_cast<float>(size),
                                                  (static_cast<float>(y) + 0.5f) / static_cast<float>(size),
                                                  (static_cast<float>(z) + 0.5f) / static_cast<float>(size)};
                               const float w2 = tileable_worley(p, 2, detail_seed);
                               const float w4 = tileable_worley(p, 4, detail_seed + 1);
                               const float w8 = tileable_worley(p, 8, detail_seed + 2);
                               const float w16 = tileable_worley(p, 16, detail_seed + 3);
                               const float w32 = tileable_worley(p, 32, detail_seed + 4);
                               uint8_t* texel =
                                   &volume.texels[((static_cast<std::size_t>(z) * size + y) * size + x) * 4];
                               texel[0] = to_byte(worley_fbm(w2, w4, w8));
                               texel[1] = to_byte(worley_fbm(w4, w8, w16));
                               texel[2] = to_byte(worley_fbm(w8, w16, w32));
                               texel[3] = 255;
                           }
                       }
                   });
    return volume;
}

std::vector<uint8_t> rendering_engine::generate_cloud_weather(uint32_t size, core::job_pool* jobs)
{
    std::vector<uint8_t> texels(static_cast<std::size_t>(size) * size * 4, 0);
    for_each_slice(jobs,
                   size,
                   [&](uint32_t y)
                   {
                       for (uint32_t x = 0; x < size; ++x)
                       {
                           // The plane z = 0 of the tileable noises, which wraps in x and y.
                           const math::vec3 p{(static_cast<float>(x) + 0.5f) / static_cast<float>(size),
                                              (static_cast<float>(y) + 0.5f) / static_cast<float>(size),
                                              0.0f};
                           float coverage = tileable_perlin(p, 4, weather_seed) * 0.5f +
                                            tileable_perlin(p, 8, weather_seed + 1) * 0.25f +
                                            tileable_perlin(p, 16, weather_seed + 2) * 0.15f +
                                            tileable_perlin(p, 32, weather_seed + 3) * 0.1f;
                           // Stretch the fBm, which gathers around a half, over the range.
                           coverage = std::clamp((coverage - 0.5f) * 2.2f + 0.5f, 0.0f, 1.0f);
                           const float height = tileable_perlin(p, 8, height_seed);
                           uint8_t* texel = &texels[(static_cast<std::size_t>(y) * size + x) * 4];
                           texel[0] = to_byte(coverage);
                           texel[1] = to_byte(0.5f + height * 0.5f);
                           texel[2] = 0;
                           texel[3] = 255;
                       }
                   });
    return texels;
}

rendering_engine::cloud_lighting rendering_engine::compute_cloud_lighting(const cloud_settings& clouds,
                                                                          const atmosphere_view& atmosphere,
                                                                          const view_lights& lights) noexcept
{
    cloud_lighting lighting{};
    if (atmosphere.model != nullptr)
    {
        const atmosphere_model& model = *atmosphere.model;
        const atmosphere_sun& sun = atmosphere.sun;
        lighting.sun_direction = sun.direction;
        if (!sun.present)
        {
            return lighting;
        }
        const float r = model.bottom() + std::min((clouds.bottom + 0.5f * clouds.thickness) * 0.001f,
                                                  model.settings().atmosphere_height);
        lighting.sun_light = model.sun_transmittance(r, sun.direction.z) * sun.illuminance;
        // The sky around the layer: the zenith and four directions halfway
        // to the horizon, the ones toward and away from the sun among them.
        const float c = std::cos(math::pi * 0.25f);
        const math::vec3 directions[] = {{0.0f, 0.0f, 1.0f}, {c, 0.0f, c}, {-c, 0.0f, c}, {0.0f, c, c}, {0.0f, -c, c}};
        math::vec3 sum{};
        for (const math::vec3& d : directions)
        {
            sum += model.sky_radiance(r, d, sun.direction, sun.illuminance);
        }
        lighting.ambient = sum / static_cast<float>(std::size(directions));
        return lighting;
    }

    for (const light_proxy* light : lights.directional)
    {
        if (light == nullptr)
        {
            continue;
        }
        const float length = math::length(light->direction);
        if (length > 0.0f)
        {
            lighting.sun_direction = -light->direction / length;
            lighting.sun_light = light->color * light->intensity;
        }
        break;
    }
    lighting.ambient = lights.ambient;
    return lighting;
}

math::vec2 rendering_engine::cloud_drift::advance(const cloud_settings& clouds,
                                                  float seconds,
                                                  const wind_field& wind,
                                                  double wind_time) noexcept
{
    const math::vec2 own{clouds.wind.x * seconds, clouds.wind.y * seconds};
    if (!wind.active())
    {
        if (m_by_wind)
        {
            m_left = math::vec2{static_cast<float>(m_x - static_cast<double>(own.x)),
                                static_cast<float>(m_y - static_cast<double>(own.y))};
            m_by_wind = false;
        }
        m_started = true;
        m_x = static_cast<double>(own.x) + static_cast<double>(m_left.x);
        m_y = static_cast<double>(own.y) + static_cast<double>(m_left.y);
        return own + m_left;
    }
    if (!m_by_wind)
    {
        // From where the clouds are, or from time 0 when none were drawn.
        m_wind_time = m_started ? wind_time : 0.0;
        m_by_wind = true;
        m_started = true;
    }
    // A pattern looked up further back stands further on.
    const math::vec2 velocity =
        mean_wind(wind, std::max(clouds.bottom, 0.0f) + 0.5f * std::max(clouds.thickness, 1.0f));
    m_x -= static_cast<double>(velocity.x) * (wind_time - m_wind_time);
    m_y -= static_cast<double>(velocity.y) * (wind_time - m_wind_time);
    m_wind_time = wind_time;
    return math::vec2{static_cast<float>(m_x), static_cast<float>(m_y)};
}

std::array<float, rendering_engine::cloud_block_floats>
rendering_engine::pack_cloud_block(const cloud_settings& clouds,
                                   const cloud_lighting& lighting,
                                   float planet_radius,
                                   float ground_height,
                                   const math::vec3& camera_position,
                                   const math::vec2& offset,
                                   float frame,
                                   const math::mat4& inverse_view_projection,
                                   const math::vec4& aerial_perspective) noexcept
{
    const float bottom = std::max(clouds.bottom, 0.0f);
    const float thickness = std::max(clouds.thickness, 1.0f);
    const float camera_height = std::max(camera_position.z - ground_height, 1.0f);
    const auto inverse = [](float scale) { return 1.0f / std::max(scale, 1.0f); };

    std::array<float, cloud_block_floats> block{};
    const float values[] = {planet_radius,
                            planet_radius + bottom,
                            planet_radius + bottom + thickness,
                            planet_radius + camera_height,
                            std::clamp(clouds.coverage, 0.0f, 1.0f),
                            std::max(clouds.density, 0.0f),
                            std::clamp(clouds.detail_strength, 0.0f, 1.0f),
                            thickness,
                            inverse(clouds.shape_scale),
                            inverse(clouds.detail_scale),
                            inverse(clouds.weather_scale),
                            std::max(clouds.fade_distance, 1.0f),
                            offset.x,
                            offset.y,
                            std::max(clouds.max_distance, 1.0f),
                            static_cast<float>(std::clamp(clouds.steps, 8u, 128u)),
                            std::clamp(clouds.forward_scattering, -0.99f, 0.99f),
                            std::clamp(clouds.back_scattering, -0.99f, 0.99f),
                            std::clamp(clouds.back_weight, 0.0f, 1.0f),
                            static_cast<float>(std::clamp(clouds.light_steps, 1u, 16u)),
                            lighting.sun_direction.x,
                            lighting.sun_direction.y,
                            lighting.sun_direction.z,
                            frame,
                            lighting.sun_light.x,
                            lighting.sun_light.y,
                            lighting.sun_light.z,
                            std::max(clouds.ambient_strength, 0.0f),
                            lighting.ambient.x,
                            lighting.ambient.y,
                            lighting.ambient.z,
                            0.0f,
                            camera_position.x,
                            camera_position.y,
                            camera_position.z,
                            ground_height};
    std::copy(std::begin(values), std::end(values), block.begin());
    std::memcpy(block.data() + 36, inverse_view_projection.data(), sizeof(float) * 16);
    block[52] = aerial_perspective.x;
    block[53] = aerial_perspective.y;
    return block;
}
