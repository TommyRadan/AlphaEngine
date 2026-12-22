// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/wind/wind_field.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/math/constants.hpp>
#include <core/math/math.hpp>

namespace
{
    namespace math = core::math;

    // The shaders' definition of the wind, compiled as C++: the types and
    // functions of HLSL it uses, then the file itself.
    namespace shared
    {
        using float2 = math::vec2;
        using float3 = math::vec3;
        using float4 = math::vec4;
        using uint = std::uint32_t;

        float abs(float value)
        {
            return std::fabs(value);
        }
        float floor(float value)
        {
            return std::floor(value);
        }
        float sqrt(float value)
        {
            return std::sqrt(value);
        }
        float sin(float value)
        {
            return std::sin(value);
        }
        float cos(float value)
        {
            return std::cos(value);
        }
        float pow(float base, float exponent)
        {
            return std::pow(base, exponent);
        }
        float min(float a, float b)
        {
            return std::fmin(a, b);
        }
        float max(float a, float b)
        {
            return std::fmax(a, b);
        }
        float clamp(float value, float low, float high)
        {
            return std::fmin(std::fmax(value, low), high);
        }
        float lerp(float a, float b, float t)
        {
            return a + (b - a) * t;
        }

#include <shaders/include/wind_field.hlsli>
    } // namespace shared

    static_assert(AE_WIND_ZONES == rendering_engine::wind_block_zones);
    static_assert(sizeof(shared::WindGlobals) == offsetof(rendering_engine::wind_block, zones));
    static_assert(sizeof(shared::WindZone) == sizeof(rendering_engine::wind_block::zone));

    float finite_or(float value, float fallback) noexcept
    {
        return std::isfinite(value) ? value : fallback;
    }

    float held(float value, float low, float high, float fallback) noexcept
    {
        return std::clamp(finite_or(value, fallback), low, high);
    }

    // The settings with every value in range and the direction of unit length.
    rendering_engine::wind_settings sanitized(const rendering_engine::wind_settings& settings) noexcept
    {
        const rendering_engine::wind_settings defaults;
        rendering_engine::wind_settings result = settings;
        const float length = math::length(settings.direction);
        result.direction =
            std::isfinite(length) && length > 1.0e-6f ? settings.direction / length : math::vec2{1.0f, 0.0f};
        result.speed = held(settings.speed, 0.0f, 200.0f, 0.0f);
        result.gust_strength = held(settings.gust_strength, 0.0f, 1.0f, 0.0f);
        result.gust_size = held(settings.gust_size, 1.0f, 100000.0f, defaults.gust_size);
        result.gust_turn = held(settings.gust_turn, 0.0f, 180.0f, 0.0f);
        result.height_exponent = held(settings.height_exponent, 0.0f, 1.0f, 0.0f);
        result.ground_height = finite_or(settings.ground_height, 0.0f);
        return result;
    }

    // `value` cells of the gust noise, wrapped to its period: the noise
    // takes them as a float, which keeps its precision only near 0.
    float wrapped(double value) noexcept
    {
        constexpr double period = AE_WIND_PERIOD;
        const double inside = value - std::floor(value / period) * period;
        return static_cast<float>(inside);
    }

    // The block's first four vectors, for positions relative to `origin`.
    rendering_engine::wind_block
    pack_globals(const rendering_engine::wind_field& field, double time, const math::dvec3& origin)
    {
        const rendering_engine::wind_settings& settings = field.settings();
        const math::dvec3 drift = field.drift(time);
        const double size = settings.gust_size;
        // The second octave runs half as fast again as the first, so the
        // two slide over each other.
        constexpr double fine_drift = 1.5;

        rendering_engine::wind_block block;
        block.direction =
            math::vec4{settings.direction.x, settings.direction.y, settings.speed, settings.gust_strength};
        block.offsets = math::vec4{wrapped((origin.x - drift.x) / size),
                                   wrapped((origin.y - drift.y) / size),
                                   wrapped(2.0 * (origin.x - fine_drift * drift.x) / size),
                                   wrapped(2.0 * (origin.y - fine_drift * drift.y) / size)};
        block.shape = math::vec4{static_cast<float>(1.0 / size),
                                 settings.gust_turn * math::pi / 180.0f,
                                 settings.height_exponent,
                                 static_cast<float>(settings.ground_height - origin.z)};
        // A float holds every seed up to its 24 bits.
        block.state = math::vec4{1.0f, 0.0f, static_cast<float>(settings.seed & 0xffffffu), 0.0f};
        return block;
    }

    rendering_engine::wind_block::zone pack_zone(const rendering_engine::wind_zone& zone, const math::dvec3& origin)
    {
        const math::vec3 center{zone.center - origin};
        const math::quat into = math::inverse(zone.rotation);
        const auto extent = [](float value) { return std::fabs(finite_or(value, 0.0f)); };
        // A zone without a falloff ends within a tenth of a millimetre.
        const float falloff = std::max(finite_or(zone.falloff, 0.0f), 1.0e-4f);

        rendering_engine::wind_block::zone packed;
        packed.center_radius = math::vec4{center, extent(zone.radius)};
        packed.extents_falloff = math::vec4{
            extent(zone.half_extents.x), extent(zone.half_extents.y), extent(zone.half_extents.z), 1.0f / falloff};
        packed.rotation = math::vec4{into.x, into.y, into.z, into.w};
        packed.effect = math::vec4{
            std::max(finite_or(zone.scale, 1.0f), 0.0f), finite_or(zone.turn, 0.0f) * math::pi / 180.0f, 0.0f, 0.0f};
        return packed;
    }

    shared::WindGlobals globals_of(const rendering_engine::wind_block& block)
    {
        return shared::WindGlobals{block.direction, block.offsets, block.shape, block.state};
    }

    shared::WindZone zone_of(const rendering_engine::wind_block::zone& zone)
    {
        return shared::WindZone{zone.center_radius, zone.extents_falloff, zone.rotation, zone.effect};
    }

    // How far `position` is from the volume of `zone`, under 0 inside its
    // bounding sphere: enough to tell which zones are the nearest.
    double distance_to(const rendering_engine::wind_zone& zone, const math::dvec3& position)
    {
        return math::length(zone.center - position) - static_cast<double>(math::length(zone.half_extents)) -
               static_cast<double>(zone.radius);
    }
} // namespace

void rendering_engine::wind_field::set(const wind_settings& settings, double time) noexcept
{
    const wind_settings next = sanitized(settings);
    if (!m_active)
    {
        m_drift = math::dvec3{};
        m_since = 0.0;
    }
    else if (next != m_settings)
    {
        m_drift = drift(time);
        m_since = time;
    }
    m_active = true;
    m_settings = next;
}

math::dvec3 rendering_engine::wind_field::drift(double time) const noexcept
{
    const double carried = static_cast<double>(m_settings.speed) * (time - m_since);
    return m_drift + math::dvec3{static_cast<double>(m_settings.direction.x) * carried,
                                 static_cast<double>(m_settings.direction.y) * carried,
                                 0.0};
}

math::vec3 rendering_engine::wind_at(const wind_field& field, const math::dvec3& position, double time)
{
    if (!field.active())
    {
        return math::vec3{};
    }
    // In a frame about the point itself, so it keeps its precision anywhere.
    const shared::WindGlobals globals = globals_of(pack_globals(field, time, position));
    const math::vec3 here{};
    shared::WindSample gathered = shared::wind_scene(globals, here);
    for (const wind_zone& zone : field.zones)
    {
        gathered = shared::wind_through_zone(gathered, zone_of(pack_zone(zone, position)), here);
    }
    return shared::wind_velocity(globals, gathered);
}

float rendering_engine::wind_level(const math::vec3& velocity) noexcept
{
    return std::min(math::length(velocity) / wind_full_speed, 1.0f);
}

math::vec2 rendering_engine::mean_wind(const wind_field& field, float height) noexcept
{
    if (!field.active())
    {
        return math::vec2{};
    }
    const wind_settings& settings = field.settings();
    return settings.direction * (settings.speed * shared::wind_profile(height, settings.height_exponent));
}

rendering_engine::wind_block rendering_engine::pack_wind_block(const wind_field& field,
                                                               double time,
                                                               const math::dvec3& render_origin,
                                                               const math::vec3& camera)
{
    if (!field.active())
    {
        return wind_block{};
    }
    wind_block block = pack_globals(field, time, render_origin);

    std::vector<const wind_zone*> nearest;
    nearest.reserve(field.zones.size());
    for (const wind_zone& zone : field.zones)
    {
        nearest.push_back(&zone);
    }
    if (nearest.size() > wind_block_zones)
    {
        const math::dvec3 eye = render_origin + math::dvec3{camera};
        std::stable_sort(nearest.begin(),
                         nearest.end(),
                         [&eye](const wind_zone* a, const wind_zone* b)
                         { return distance_to(*a, eye) < distance_to(*b, eye); });
        nearest.resize(wind_block_zones);
    }
    for (std::size_t index = 0; index < nearest.size(); ++index)
    {
        block.zones[index] = pack_zone(*nearest[index], render_origin);
    }
    block.state.y = static_cast<float>(nearest.size());
    return block;
}

math::vec3 rendering_engine::sample_wind_block(const wind_block& block, const math::vec3& position)
{
    if (block.state.x <= 0.0f)
    {
        return math::vec3{};
    }
    const shared::WindGlobals globals = globals_of(block);
    shared::WindSample gathered = shared::wind_scene(globals, position);
    const std::size_t count = std::min(static_cast<std::size_t>(block.state.y), wind_block_zones);
    for (std::size_t index = 0; index < count; ++index)
    {
        gathered = shared::wind_through_zone(gathered, zone_of(block.zones[index]), position);
    }
    return shared::wind_velocity(globals, gathered);
}
