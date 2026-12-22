// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/atmosphere.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <core/job_pool.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/view_depth.hpp>

namespace math = core::math;

namespace
{
    constexpr float inverse_four_pi = 1.0f / (4.0f * math::pi);

    // The table coordinate of a value @p x in [0, 1] over @p size texels:
    // 0 and 1 fall on the centres of the first and last texels, so a
    // bilinear read never blends past the table's ends.
    float to_texel_coord(float x, uint32_t size) noexcept
    {
        const float n = static_cast<float>(size);
        return 0.5f / n + x * (n - 1.0f) / n;
    }

    // The value in [0, 1] of table coordinate @p u (@ref to_texel_coord's inverse).
    float from_texel_coord(float u, uint32_t size) noexcept
    {
        const float n = static_cast<float>(size);
        return std::clamp((u - 0.5f / n) * n / (n - 1.0f), 0.0f, 1.0f);
    }

    float safe_sqrt(float x) noexcept
    {
        return std::sqrt(std::max(x, 0.0f));
    }

    math::vec3 exp3(const math::vec3& v) noexcept
    {
        return {std::exp(v.x), std::exp(v.y), std::exp(v.z)};
    }

    // The mean of exp(-t) over t from 0 to @p x, for @p x of zero or more.
    float mean_exponential(float x) noexcept
    {
        constexpr float threshold = 1e-3f;
        return x < threshold ? 1.0f - 0.5f * x : (1.0f - std::exp(-x)) / x;
    }

    // The mean density, as a share of the ground's, of air that falls to 1/e
    // over a height of 1 / @p inverse_scale_height, between two heights.
    float mean_density(float from, float to, float inverse_scale_height) noexcept
    {
        const float a = std::max(from, 0.0f) * inverse_scale_height;
        const float b = std::max(to, 0.0f) * inverse_scale_height;
        return std::exp(-std::min(a, b)) * mean_exponential(std::abs(b - a));
    }

    // The light a step of length @p dt adds over a medium of extinction
    // @p extinction lit by @p source per unit length, integrated
    // analytically over the step (Hillaire's energy-conserving form).
    math::vec3 integrate_step(const math::vec3& source, const math::vec3& extinction, float dt) noexcept
    {
        const math::vec3 step_transmittance = exp3(-extinction * dt);
        math::vec3 out{};
        const float* s = &source.x;
        const float* e = &extinction.x;
        const float* t = &step_transmittance.x;
        float* o = &out.x;
        for (int i = 0; i < 3; ++i)
        {
            o[i] = e[i] > 0.0f ? (s[i] - s[i] * t[i]) / e[i] : s[i] * dt;
        }
        return out;
    }

    // The distance of step @p step of @p count's start and its length,
    // over a march of @p t_max: steps grow quadratically, so the march is
    // densest near the eye, and each samples a third of the way in.
    void march_step(uint32_t step, uint32_t count, float t_max, float& t, float& dt) noexcept
    {
        float t0 = static_cast<float>(step) / static_cast<float>(count);
        float t1 = static_cast<float>(step + 1) / static_cast<float>(count);
        t0 = t0 * t0 * t_max;
        t1 = t1 * t1 * t_max;
        dt = t1 - t0;
        t = t0 + dt * 0.3f;
    }

    // Bilinear read of an RGBA float table of @p width by @p height at
    // table coordinate (@p u, @p v).
    math::vec3 sample_table(const std::vector<float>& table, uint32_t width, uint32_t height, float u, float v) noexcept
    {
        const float x = std::clamp(u * static_cast<float>(width) - 0.5f, 0.0f, static_cast<float>(width - 1));
        const float y = std::clamp(v * static_cast<float>(height) - 0.5f, 0.0f, static_cast<float>(height - 1));
        const auto x0 = static_cast<uint32_t>(x);
        const auto y0 = static_cast<uint32_t>(y);
        const uint32_t x1 = std::min(x0 + 1, width - 1);
        const uint32_t y1 = std::min(y0 + 1, height - 1);
        const float fx = x - static_cast<float>(x0);
        const float fy = y - static_cast<float>(y0);
        auto at = [&](uint32_t px, uint32_t py)
        {
            const float* texel = &table[(static_cast<std::size_t>(py) * width + px) * 4];
            return math::vec3{texel[0], texel[1], texel[2]};
        };
        const math::vec3 bottom = math::lerp(at(x0, y0), at(x1, y0), fx);
        const math::vec3 top = math::lerp(at(x0, y1), at(x1, y1), fx);
        return math::lerp(bottom, top, fy);
    }

    // Runs @p body for every row in [0, @p rows), over @p jobs when given.
    template<typename Body>
    void for_each_row(core::job_pool* jobs, uint32_t rows, const Body& body)
    {
        if (jobs != nullptr)
        {
            jobs->parallel_for(rows, [&body](std::size_t row) { body(static_cast<uint32_t>(row)); }, 1);
            return;
        }
        for (uint32_t row = 0; row < rows; ++row)
        {
            body(row);
        }
    }

    void store_texel(std::vector<float>& table, std::size_t index, const math::vec3& value) noexcept
    {
        float* texel = &table[index * 4];
        texel[0] = value.x;
        texel[1] = value.y;
        texel[2] = value.z;
        texel[3] = 1.0f;
    }
} // namespace

bool rendering_engine::operator==(const atmosphere_settings& a, const atmosphere_settings& b) noexcept
{
    return a.enabled == b.enabled && a.aerial_perspective == b.aerial_perspective &&
           a.aerial_perspective_distance == b.aerial_perspective_distance && a.planet_radius == b.planet_radius &&
           a.atmosphere_height == b.atmosphere_height && a.rayleigh_scattering == b.rayleigh_scattering &&
           a.rayleigh_scale_height == b.rayleigh_scale_height && a.mie_scattering == b.mie_scattering &&
           a.mie_absorption == b.mie_absorption && a.mie_scale_height == b.mie_scale_height &&
           a.mie_anisotropy == b.mie_anisotropy && a.ozone_absorption == b.ozone_absorption &&
           a.ozone_center == b.ozone_center && a.ozone_width == b.ozone_width && a.ground_albedo == b.ground_albedo &&
           a.ground_height == b.ground_height && a.sun_angular_radius == b.sun_angular_radius &&
           a.sun_disk_intensity == b.sun_disk_intensity && a.environment_size == b.environment_size &&
           a.environment_update_angle == b.environment_update_angle;
}

rendering_engine::atmosphere_medium rendering_engine::sample_atmosphere_medium(const atmosphere_settings& settings,
                                                                               float height) noexcept
{
    const float h = std::max(height, 0.0f);
    const float rayleigh_density = std::exp(-h / settings.rayleigh_scale_height);
    const float mie_density = std::exp(-h / settings.mie_scale_height);
    const float ozone_density =
        std::max(0.0f, 1.0f - std::abs(h - settings.ozone_center) / std::max(settings.ozone_width, 1e-3f));

    atmosphere_medium medium{};
    medium.rayleigh_scattering = settings.rayleigh_scattering * rayleigh_density;
    medium.mie_scattering = settings.mie_scattering * mie_density;
    medium.scattering = medium.rayleigh_scattering + math::vec3{medium.mie_scattering};
    const float mie_extinction = (settings.mie_scattering + settings.mie_absorption) * mie_density;
    medium.extinction =
        medium.rayleigh_scattering + math::vec3{mie_extinction} + settings.ozone_absorption * ozone_density;
    return medium;
}

float rendering_engine::rayleigh_phase(float cos_theta) noexcept
{
    return 3.0f / (16.0f * math::pi) * (1.0f + cos_theta * cos_theta);
}

float rendering_engine::mie_phase(float cos_theta, float g) noexcept
{
    const float g2 = g * g;
    const float denominator = std::max(1.0f + g2 - 2.0f * g * cos_theta, 1e-6f);
    return 3.0f / (8.0f * math::pi) * (1.0f - g2) * (1.0f + cos_theta * cos_theta) /
           ((2.0f + g2) * denominator * std::sqrt(denominator));
}

float rendering_engine::distance_to_sphere(float r, float mu, float radius) noexcept
{
    const float discriminant = r * r * (mu * mu - 1.0f) + radius * radius;
    if (discriminant < 0.0f)
    {
        return -1.0f;
    }
    const float root = std::sqrt(discriminant);
    if (r <= radius)
    {
        return -r * mu + root;
    }
    const float t = -r * mu - root;
    return t >= 0.0f ? t : -1.0f;
}

bool rendering_engine::ray_meets_ground(float r, float mu, float bottom) noexcept
{
    return mu < 0.0f && r * r * (mu * mu - 1.0f) + bottom * bottom >= 0.0f;
}

math::vec2 rendering_engine::transmittance_params_from_uv(math::vec2 uv, float bottom, float top) noexcept
{
    const float x_mu = from_texel_coord(uv.x, atmosphere_model::transmittance_width);
    const float x_r = from_texel_coord(uv.y, atmosphere_model::transmittance_height);
    const float h = safe_sqrt(top * top - bottom * bottom);
    const float rho = h * x_r;
    const float r = std::sqrt(rho * rho + bottom * bottom);
    const float d_min = top - r;
    const float d_max = rho + h;
    const float d = d_min + x_mu * (d_max - d_min);
    const float mu = d <= 0.0f ? 1.0f : (h * h - rho * rho - d * d) / (2.0f * r * d);
    return {r, std::clamp(mu, -1.0f, 1.0f)};
}

math::vec2 rendering_engine::transmittance_uv_from_params(float r, float mu, float bottom, float top) noexcept
{
    const float h = safe_sqrt(top * top - bottom * bottom);
    const float rho = safe_sqrt(r * r - bottom * bottom);
    const float d = std::max(-r * mu + safe_sqrt(r * r * (mu * mu - 1.0f) + top * top), 0.0f);
    const float d_min = top - r;
    const float d_max = rho + h;
    const float x_mu = d_max > d_min ? (d - d_min) / (d_max - d_min) : 0.0f;
    const float x_r = h > 0.0f ? rho / h : 0.0f;
    return {to_texel_coord(std::clamp(x_mu, 0.0f, 1.0f), atmosphere_model::transmittance_width),
            to_texel_coord(std::clamp(x_r, 0.0f, 1.0f), atmosphere_model::transmittance_height)};
}

math::vec2 rendering_engine::sky_view_uv_from_params(
    bool meets_ground, float view_zenith_cos, float light_view_cos, float r, float bottom) noexcept
{
    const float horizon_distance = safe_sqrt(r * r - bottom * bottom);
    const float beta = std::acos(std::clamp(horizon_distance / r, -1.0f, 1.0f));
    const float zenith_horizon_angle = math::pi - beta;
    const float view_zenith = std::acos(std::clamp(view_zenith_cos, -1.0f, 1.0f));

    float v = 0.0f;
    if (!meets_ground)
    {
        float coord = std::clamp(view_zenith / zenith_horizon_angle, 0.0f, 1.0f);
        coord = 1.0f - std::sqrt(1.0f - coord);
        v = coord * 0.5f;
    }
    else
    {
        const float coord = beta > 0.0f ? std::clamp((view_zenith - zenith_horizon_angle) / beta, 0.0f, 1.0f) : 0.0f;
        v = std::sqrt(coord) * 0.5f + 0.5f;
    }
    const float u = std::sqrt(std::clamp(-light_view_cos * 0.5f + 0.5f, 0.0f, 1.0f));
    return {to_texel_coord(u, atmosphere_model::sky_view_width), to_texel_coord(v, atmosphere_model::sky_view_height)};
}

math::vec2 rendering_engine::sky_view_params_from_uv(math::vec2 uv, float r, float bottom) noexcept
{
    const float u = from_texel_coord(uv.x, atmosphere_model::sky_view_width);
    const float v = from_texel_coord(uv.y, atmosphere_model::sky_view_height);
    const float horizon_distance = safe_sqrt(r * r - bottom * bottom);
    const float beta = std::acos(std::clamp(horizon_distance / r, -1.0f, 1.0f));
    const float zenith_horizon_angle = math::pi - beta;

    float view_zenith = 0.0f;
    if (v < 0.5f)
    {
        float coord = 1.0f - 2.0f * v;
        coord = 1.0f - coord * coord;
        view_zenith = zenith_horizon_angle * coord;
    }
    else
    {
        const float coord = 2.0f * v - 1.0f;
        view_zenith = zenith_horizon_angle + beta * coord * coord;
    }
    return {std::cos(view_zenith), -(u * u * 2.0f - 1.0f)};
}

float rendering_engine::atmosphere_view_radius(const atmosphere_settings& settings, float world_z) noexcept
{
    const float height = std::clamp((world_z - settings.ground_height) * 0.001f, 0.001f, settings.atmosphere_height);
    return settings.planet_radius + height;
}

rendering_engine::aerial_perspective_range
rendering_engine::aerial_perspective_range_of(const atmosphere_settings& settings, float r) noexcept
{
    const float bottom = settings.planet_radius;
    const float top = bottom + settings.atmosphere_height;
    aerial_perspective_range range{};
    range.reach = std::max(settings.aerial_perspective_distance, 0.1f);
    // The longest way out grazes the ground: down to it, then up to the top.
    const float longest = safe_sqrt(r * r - bottom * bottom) + safe_sqrt(top * top - bottom * bottom);
    range.end = std::max(longest, range.reach * 2.0f);
    return range;
}

float rendering_engine::aerial_perspective_slice_distance(uint32_t slice,
                                                          const aerial_perspective_range& range) noexcept
{
    constexpr uint32_t last_near = aerial_perspective_near_slices - 1;
    if (slice <= last_near)
    {
        const float x = static_cast<float>(slice) / static_cast<float>(last_near);
        return range.reach * x * x;
    }
    const float x = static_cast<float>(slice - last_near) / static_cast<float>(aerial_perspective_far_slices);
    return range.reach * std::pow(range.end / range.reach, x);
}

float rendering_engine::aerial_perspective_slice_coordinate(float distance,
                                                            const aerial_perspective_range& range) noexcept
{
    constexpr auto last_near = static_cast<float>(aerial_perspective_near_slices - 1);
    const float x = distance <= range.reach
                        ? std::sqrt(std::max(distance, 0.0f) / range.reach) * last_near
                        : last_near + std::log(distance / range.reach) / std::log(range.end / range.reach) *
                                          static_cast<float>(aerial_perspective_far_slices);
    const auto slice = static_cast<uint32_t>(std::clamp(x, 0.0f, static_cast<float>(aerial_perspective_slices - 2)));
    const float before = aerial_perspective_slice_distance(slice, range);
    const float after = aerial_perspective_slice_distance(slice + 1, range);
    return static_cast<float>(slice) + std::clamp((distance - before) / (after - before), 0.0f, 1.0f);
}

rendering_engine::aerial_perspective_sample rendering_engine::sample_aerial_perspective(
    const aerial_perspective_column& column, float distance, const aerial_perspective_range& range) noexcept
{
    const float coordinate = aerial_perspective_slice_coordinate(distance, range);
    const std::size_t slice = std::min(static_cast<std::size_t>(coordinate), column.size() - 2);
    const float share = coordinate - static_cast<float>(slice);
    const aerial_perspective_sample& before = column[slice];
    const aerial_perspective_sample& after = column[slice + 1];
    return {math::lerp(before.in_scattering, after.in_scattering, share),
            math::lerp(before.transmittance, after.transmittance, share)};
}

rendering_engine::aerial_perspective_rays
rendering_engine::make_aerial_perspective_rays(const math::mat4& view, const math::mat4& projection) noexcept
{
    // The camera's turn alone: its position would only cost precision.
    math::mat4 turn = view;
    turn.data()[12] = 0.0f;
    turn.data()[13] = 0.0f;
    turn.data()[14] = 0.0f;
    const math::mat4 inverse = math::inverse(projection * turn);
    const math::vec2 middle{0.0f, 0.0f};
    const math::vec2 right{1.0f, 0.0f};
    const math::vec2 up{0.0f, 1.0f};

    const math::vec3 center = unproject_ray(inverse, middle);
    const float scale = 1.0f / std::max(math::length(center), 1e-20f);
    aerial_perspective_rays rays{};
    rays.center = math::vec4{center * scale, 0.0f};
    rays.right = math::vec4{(unproject_ray(inverse, right) - center) * scale, 0.0f};
    rays.up = math::vec4{(unproject_ray(inverse, up) - center) * scale, 0.0f};

    // An orthographic projection, whose w row is constant: every ray runs
    // forward, from the point of the view plane it passes through.
    if (projection.data()[11] == 0.0f)
    {
        constexpr float kilometres = 0.001f;
        const math::vec3 origin = unproject_point(inverse, middle, view_depth_near);
        rays.center.w = 0.0f;
        rays.right.w = (unproject_point(inverse, right, view_depth_near) - origin).z * kilometres;
        rays.up.w = (unproject_point(inverse, up, view_depth_near) - origin).z * kilometres;
    }
    return rays;
}

rendering_engine::atmosphere_model::atmosphere_model(const atmosphere_settings& settings, core::job_pool* jobs)
    : m_settings(settings)
{
    // Keep the model well formed whatever it is handed: a positive radius
    // and height, scale heights that divide, an anisotropy below one.
    m_settings.planet_radius = std::max(m_settings.planet_radius, 1.0f);
    m_settings.atmosphere_height = std::max(m_settings.atmosphere_height, 0.1f);
    m_settings.rayleigh_scale_height = std::max(m_settings.rayleigh_scale_height, 1e-3f);
    m_settings.mie_scale_height = std::max(m_settings.mie_scale_height, 1e-3f);
    m_settings.mie_anisotropy = std::clamp(m_settings.mie_anisotropy, -0.999f, 0.999f);
    build_transmittance(jobs);
    build_multiple_scattering(jobs);
}

math::vec3 rendering_engine::atmosphere_model::integrate_transmittance(float r, float mu) const noexcept
{
    const float length = std::max(distance_to_sphere(r, mu, top()), 0.0f);
    const float dt = length / static_cast<float>(transmittance_steps);
    math::vec3 optical_depth{};
    for (uint32_t step = 0; step < transmittance_steps; ++step)
    {
        const float t = (static_cast<float>(step) + 0.5f) * dt;
        const float radius = std::sqrt(r * r + t * t + 2.0f * r * mu * t);
        optical_depth += sample_atmosphere_medium(m_settings, radius - bottom()).extinction * dt;
    }
    return exp3(-optical_depth);
}

void rendering_engine::atmosphere_model::build_transmittance(core::job_pool* jobs)
{
    m_transmittance.assign(static_cast<std::size_t>(transmittance_width) * transmittance_height * 4, 0.0f);
    for_each_row(jobs,
                 transmittance_height,
                 [this](uint32_t y)
                 {
                     for (uint32_t x = 0; x < transmittance_width; ++x)
                     {
                         const math::vec2 uv{(static_cast<float>(x) + 0.5f) / static_cast<float>(transmittance_width),
                                             (static_cast<float>(y) + 0.5f) / static_cast<float>(transmittance_height)};
                         const math::vec2 params = transmittance_params_from_uv(uv, bottom(), top());
                         store_texel(m_transmittance,
                                     static_cast<std::size_t>(y) * transmittance_width + x,
                                     integrate_transmittance(params.x, params.y));
                     }
                 });
}

math::vec3 rendering_engine::atmosphere_model::transmittance(float r, float mu) const noexcept
{
    const math::vec2 uv = transmittance_uv_from_params(r, mu, bottom(), top());
    return sample_table(m_transmittance, transmittance_width, transmittance_height, uv.x, uv.y);
}

math::vec3 rendering_engine::atmosphere_model::sun_transmittance(float r, float mu) const noexcept
{
    if (ray_meets_ground(r, mu, bottom()))
    {
        return {};
    }
    return transmittance(r, mu);
}

math::vec3 rendering_engine::atmosphere_model::multiple_scattering(float r, float mu_sun) const noexcept
{
    const float u = to_texel_coord(std::clamp(mu_sun * 0.5f + 0.5f, 0.0f, 1.0f), multiple_scattering_size);
    const float v =
        to_texel_coord(std::clamp((r - bottom()) / (top() - bottom()), 0.0f, 1.0f), multiple_scattering_size);
    return sample_table(m_multiple_scattering, multiple_scattering_size, multiple_scattering_size, u, v);
}

void rendering_engine::atmosphere_model::build_multiple_scattering(core::job_pool* jobs)
{
    // Hillaire's multiple-scattering table: for every height and sun angle,
    // the light scattered once toward the point from every direction of the
    // sphere (isotropically), and the share of light the air around it
    // scatters again, whose geometric series is every further order. The
    // directions are an 8 x 8 grid even over the sphere; the sun lies in
    // the x-z plane, so a direction and its mirror across that plane see
    // the same light, and only half the azimuths are marched, each counted
    // twice.
    constexpr uint32_t azimuth_steps = 8;
    constexpr uint32_t polar_steps = 8;
    constexpr uint32_t march_steps = 20;
    m_multiple_scattering.assign(static_cast<std::size_t>(multiple_scattering_size) * multiple_scattering_size * 4,
                                 0.0f);
    for_each_row(
        jobs,
        multiple_scattering_size,
        [this](uint32_t y)
        {
            const float height_unit =
                from_texel_coord((static_cast<float>(y) + 0.5f) / multiple_scattering_size, multiple_scattering_size);
            const float r = bottom() + std::max(height_unit * (top() - bottom()), 1e-3f);
            const math::vec3 origin{0.0f, 0.0f, r};
            for (uint32_t x = 0; x < multiple_scattering_size; ++x)
            {
                const float mu_sun = from_texel_coord((static_cast<float>(x) + 0.5f) / multiple_scattering_size,
                                                      multiple_scattering_size) *
                                         2.0f -
                                     1.0f;
                const math::vec3 sun{safe_sqrt(1.0f - mu_sun * mu_sun), 0.0f, mu_sun};

                math::vec3 luminance_sum{};
                math::vec3 transfer_sum{};
                for (uint32_t i = 0; i < azimuth_steps / 2; ++i)
                {
                    const float theta = math::two_pi * (static_cast<float>(i) + 0.5f) / azimuth_steps;
                    for (uint32_t j = 0; j < polar_steps; ++j)
                    {
                        const float phi = std::acos(1.0f - 2.0f * (static_cast<float>(j) + 0.5f) / polar_steps);
                        const math::vec3 dir{
                            std::cos(theta) * std::sin(phi), std::sin(theta) * std::sin(phi), std::cos(phi)};

                        const bool ground = ray_meets_ground(r, dir.z, bottom());
                        const float t_max = std::max(ground ? distance_to_sphere(r, dir.z, bottom())
                                                            : distance_to_sphere(r, dir.z, top()),
                                                     0.0f);
                        math::vec3 throughput{1.0f, 1.0f, 1.0f};
                        math::vec3 luminance{};
                        math::vec3 transfer{};
                        for (uint32_t step = 0; step < march_steps; ++step)
                        {
                            float t = 0.0f;
                            float dt = 0.0f;
                            march_step(step, march_steps, t_max, t, dt);
                            const math::vec3 position = origin + dir * t;
                            const float radius = math::length(position);
                            const atmosphere_medium medium = sample_atmosphere_medium(m_settings, radius - bottom());
                            const math::vec3 sun_light = sun_transmittance(radius, math::dot(position / radius, sun));
                            luminance +=
                                throughput *
                                integrate_step(sun_light * medium.scattering * inverse_four_pi, medium.extinction, dt);
                            transfer += throughput * integrate_step(medium.scattering, medium.extinction, dt);
                            throughput = throughput * exp3(-medium.extinction * dt);
                        }
                        if (ground)
                        {
                            const float mu_ground = math::dot(math::normalize(origin + dir * t_max), sun);
                            luminance += throughput * transmittance(bottom(), mu_ground) * std::max(mu_ground, 0.0f) *
                                         m_settings.ground_albedo / math::pi;
                        }
                        luminance_sum += luminance;
                        transfer_sum += transfer;
                    }
                }
                // Each marched direction stands for itself and its mirror.
                const float count = static_cast<float>(azimuth_steps) * 0.5f * static_cast<float>(polar_steps);
                const math::vec3 in_scattered = luminance_sum / count;
                const math::vec3 transfer = transfer_sum / count;
                const math::vec3 series{1.0f / std::max(1.0f - transfer.x, 1e-3f),
                                        1.0f / std::max(1.0f - transfer.y, 1e-3f),
                                        1.0f / std::max(1.0f - transfer.z, 1e-3f)};
                store_texel(m_multiple_scattering,
                            static_cast<std::size_t>(y) * multiple_scattering_size + x,
                            in_scattered * series);
            }
        });
}

rendering_engine::atmosphere_model::view_ray rendering_engine::atmosphere_model::make_view_ray(
    float r, const math::vec3& view_dir, const math::vec3& sun_dir, const math::vec3& sun_illuminance) const noexcept
{
    const float cos_theta = math::dot(view_dir, sun_dir);
    view_ray ray{};
    ray.r = r;
    ray.direction = view_dir;
    ray.sun_direction = sun_dir;
    ray.sun_illuminance = sun_illuminance;
    ray.rayleigh = rayleigh_phase(cos_theta);
    ray.mie = mie_phase(cos_theta, m_settings.mie_anisotropy);
    return ray;
}

void rendering_engine::atmosphere_model::march_air(const view_ray& ray,
                                                   float t,
                                                   float dt,
                                                   aerial_perspective_sample& air) const noexcept
{
    const math::vec3 position = math::vec3{0.0f, 0.0f, ray.r} + ray.direction * t;
    const float distance = math::length(position);
    const float mu_sun = math::dot(position / distance, ray.sun_direction);
    // Below the surface the air stays the ground's.
    const float radius = std::max(distance, bottom());
    const atmosphere_medium medium = sample_atmosphere_medium(m_settings, radius - bottom());
    const math::vec3 sun_light = sun_transmittance(radius, mu_sun);
    const math::vec3 single =
        sun_light * (medium.rayleigh_scattering * ray.rayleigh + math::vec3{medium.mie_scattering * ray.mie});
    const math::vec3 multiple = multiple_scattering(radius, mu_sun) * medium.scattering;
    air.in_scattering +=
        air.transmittance * integrate_step((single + multiple) * ray.sun_illuminance, medium.extinction, dt);
    air.transmittance = air.transmittance * exp3(-medium.extinction * dt);
}

math::vec3 rendering_engine::atmosphere_model::sky_radiance(float r,
                                                            const math::vec3& view_dir,
                                                            const math::vec3& sun_dir,
                                                            const math::vec3& sun_illuminance) const noexcept
{
    const bool ground = ray_meets_ground(r, view_dir.z, bottom());
    const float t_max =
        std::max(ground ? distance_to_sphere(r, view_dir.z, bottom()) : distance_to_sphere(r, view_dir.z, top()), 0.0f);
    const aerial_perspective_sample air = aerial_perspective(r, view_dir, sun_dir, sun_illuminance, t_max);
    math::vec3 radiance = air.in_scattering;
    if (ground)
    {
        const math::vec3 position = math::vec3{0.0f, 0.0f, r} + view_dir * t_max;
        const float mu_ground = math::dot(math::normalize(position), sun_dir);
        radiance += air.transmittance * sun_illuminance * transmittance(bottom(), mu_ground) *
                    std::max(mu_ground, 0.0f) * m_settings.ground_albedo / math::pi;
    }
    return radiance;
}

rendering_engine::aerial_perspective_sample
rendering_engine::atmosphere_model::aerial_perspective(float r,
                                                       const math::vec3& view_dir,
                                                       const math::vec3& sun_dir,
                                                       const math::vec3& sun_illuminance,
                                                       float distance) const noexcept
{
    const float t_max = std::clamp(distance, 0.0f, std::max(distance_to_sphere(r, view_dir.z, top()), 0.0f));
    const view_ray ray = make_view_ray(r, view_dir, sun_dir, sun_illuminance);
    aerial_perspective_sample air{};
    for (uint32_t step = 0; step < sky_steps; ++step)
    {
        float t = 0.0f;
        float dt = 0.0f;
        march_step(step, sky_steps, t_max, t, dt);
        march_air(ray, t, dt, air);
    }
    return air;
}

rendering_engine::aerial_perspective_column
rendering_engine::atmosphere_model::march_aerial_perspective(float r,
                                                             const math::vec3& view_dir,
                                                             const math::vec3& sun_dir,
                                                             const math::vec3& sun_illuminance,
                                                             const aerial_perspective_range& range) const noexcept
{
    const float exit = std::max(distance_to_sphere(r, view_dir.z, top()), 0.0f);
    const view_ray ray = make_view_ray(r, view_dir, sun_dir, sun_illuminance);
    aerial_perspective_column column{};
    float before = 0.0f;
    for (uint32_t slice = 1; slice < aerial_perspective_slices; ++slice)
    {
        aerial_perspective_sample air = column[slice - 1];
        const float after = std::min(aerial_perspective_slice_distance(slice, range), exit);
        const float dt = (after - before) / static_cast<float>(aerial_perspective_slice_steps);
        for (uint32_t step = 0; step < aerial_perspective_slice_steps; ++step)
        {
            march_air(ray, before + (static_cast<float>(step) + 0.5f) * dt, dt, air);
        }
        column[slice] = air;
        before = after;
    }
    return column;
}

std::array<std::vector<float>, 6>
rendering_engine::atmosphere_model::environment_faces(float r,
                                                      const math::vec3& sun_dir,
                                                      const math::vec3& sun_illuminance,
                                                      uint32_t face_size,
                                                      core::job_pool* jobs) const
{
    std::array<std::vector<float>, 6> faces{};
    for (std::vector<float>& data : faces)
    {
        data.assign(static_cast<std::size_t>(face_size) * face_size * 4, 0.0f);
    }
    // One row of one face per job: every face's rows together.
    for_each_row(jobs,
                 6 * face_size,
                 [&](uint32_t row)
                 {
                     const auto face = static_cast<int>(row / face_size);
                     const uint32_t y = row % face_size;
                     std::vector<float>& data = faces[static_cast<std::size_t>(face)];
                     for (uint32_t x = 0; x < face_size; ++x)
                     {
                         const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(face_size);
                         const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(face_size);
                         const math::vec3 dir = math::normalize(cube_face_direction(face, u, v));
                         store_texel(data,
                                     static_cast<std::size_t>(y) * face_size + x,
                                     sky_radiance(r, dir, sun_dir, sun_illuminance));
                     }
                 });
    return faces;
}

rendering_engine::aerial_perspective_estimate rendering_engine::make_aerial_perspective_estimate(
    const atmosphere_model& model, float r, const atmosphere_sun& sun) noexcept
{
    const atmosphere_settings& s = model.settings();
    const math::vec3 illuminance = sun.present ? sun.illuminance : math::vec3{0.0f};
    const float mu_sun = sun.direction.z;
    aerial_perspective_estimate estimate{};
    estimate.rayleigh = math::vec4{s.rayleigh_scattering, 1.0f / s.rayleigh_scale_height};
    estimate.mie =
        math::vec4{s.mie_scattering, s.mie_scattering + s.mie_absorption, 1.0f / s.mie_scale_height, s.mie_anisotropy};
    estimate.sun = math::vec4{sun.direction, r - model.bottom()};
    estimate.sun_light = math::vec4{illuminance * model.sun_transmittance(r, mu_sun), model.bottom()};
    estimate.multiple_scattering = math::vec4{illuminance * model.multiple_scattering(r, mu_sun), 0.0f};
    return estimate;
}

rendering_engine::aerial_perspective_sample rendering_engine::estimate_aerial_perspective(
    const aerial_perspective_estimate& estimate, float height, const math::vec3& view_dir, float distance) noexcept
{
    const float reach = std::clamp(distance, 0.0f, aerial_perspective_estimate_reach);
    // The planet falls away under a level ray by reach^2 / 2r at its far
    // end, and by a third of that on average: two thirds at the end give
    // the straight line between the two heights the same mean.
    const float curve = reach * reach * (1.0f - view_dir.z * view_dir.z) / (3.0f * estimate.sun_light.w);
    const float end = height + view_dir.z * reach + curve;
    const float rayleigh_length = reach * mean_density(height, end, estimate.rayleigh.w);
    const float mie_length = reach * mean_density(height, end, estimate.mie.z);

    const math::vec3 rayleigh =
        math::vec3{estimate.rayleigh.x, estimate.rayleigh.y, estimate.rayleigh.z} * rayleigh_length;
    const float mie = estimate.mie.x * mie_length;
    const math::vec3 depth = rayleigh + math::vec3{estimate.mie.y * mie_length};
    const float cos_theta = math::dot(view_dir, math::vec3{estimate.sun.x, estimate.sun.y, estimate.sun.z});
    const math::vec3 sun_light{estimate.sun_light.x, estimate.sun_light.y, estimate.sun_light.z};
    const math::vec3 multiple{
        estimate.multiple_scattering.x, estimate.multiple_scattering.y, estimate.multiple_scattering.z};
    const math::vec3 scattered =
        sun_light * (rayleigh * rayleigh_phase(cos_theta) + math::vec3{mie * mie_phase(cos_theta, estimate.mie.w)}) +
        multiple * (rayleigh + math::vec3{mie});

    // The light scattered at each point crosses the air before it, evenly
    // spread over the whole depth.
    aerial_perspective_sample air{};
    air.in_scattering =
        scattered * math::vec3{mean_exponential(depth.x), mean_exponential(depth.y), mean_exponential(depth.z)};
    air.transmittance = exp3(-depth);
    return air;
}

std::array<float, rendering_engine::atmosphere_block_floats> rendering_engine::pack_atmosphere_block(
    const atmosphere_settings& settings, float view_radius, const atmosphere_sun& sun) noexcept
{
    const float top = settings.planet_radius + settings.atmosphere_height;
    return {settings.rayleigh_scattering.x,
            settings.rayleigh_scattering.y,
            settings.rayleigh_scattering.z,
            settings.rayleigh_scale_height,
            settings.mie_scattering,
            settings.mie_absorption,
            settings.mie_scale_height,
            settings.mie_anisotropy,
            settings.ozone_absorption.x,
            settings.ozone_absorption.y,
            settings.ozone_absorption.z,
            settings.ozone_center,
            settings.ground_albedo.x,
            settings.ground_albedo.y,
            settings.ground_albedo.z,
            settings.ozone_width,
            settings.planet_radius,
            top,
            view_radius,
            settings.sun_angular_radius,
            sun.direction.x,
            sun.direction.y,
            sun.direction.z,
            settings.sun_disk_intensity,
            sun.illuminance.x,
            sun.illuminance.y,
            sun.illuminance.z,
            sun.present ? 1.0f : 0.0f};
}

rendering_engine::atmosphere_sun
rendering_engine::atmosphere_sun_of(std::span<const light_proxy* const> lights) noexcept
{
    atmosphere_sun sun{};
    for (const light_proxy* light : lights)
    {
        if (light == nullptr || light->type != light_type::directional)
        {
            continue;
        }
        const float length = math::length(light->direction);
        if (length > 0.0f)
        {
            sun.direction = -light->direction / length;
            sun.illuminance = light->color * light->intensity;
            sun.present = true;
        }
        return sun;
    }
    return sun;
}

void rendering_engine::attenuate_directional_lights(const atmosphere_model& model, float r, view_lights& lights)
{
    // Size the copies before taking their addresses, so none moves.
    lights.attenuated.resize(lights.directional.size());
    for (std::size_t i = 0; i < lights.directional.size(); ++i)
    {
        light_proxy copy = *lights.directional[i];
        const float length = math::length(copy.direction);
        const math::vec3 toward = length > 0.0f ? -copy.direction / length : math::vec3{0.0f, 0.0f, 1.0f};
        copy.color = copy.color * model.sun_transmittance(r, toward.z);
        lights.attenuated[i] = copy;
        lights.directional[i] = &lights.attenuated[i];
    }
}
