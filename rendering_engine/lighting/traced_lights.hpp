// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file traced_lights.hpp
 * @brief The lights a GPU ray tracer shades its hits with: the std430
 *        record @c shaders/include/traced_lights.hlsli reads, which the
 *        lightmap bake (lighting/lightmap_baker.hpp) and the dynamic
 *        irradiance volumes (lighting/dynamic_irradiance.hpp) share.
 *
 * A directional, point or spot light holds its colour times its intensity,
 * its position and range, its direction and the cosine of its outer angle,
 * and its attenuation and the cosine of its inner angle. An area light
 * holds its centre and range; a rect's half extents or a disc's radius axes,
 * emitting along their cross product, and whether it emits from both faces;
 * a tube's half axis and its radius. An ambient light is no traced light:
 * the tracer's sky stands for it. Device-free and unit-tested.
 */

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    /** @brief One light as include/traced_lights.hlsli's @c TracedLight holds it. */
    struct traced_light
    {
        std::array<float, 4> color{};
        std::array<float, 4> position_range{};
        std::array<float, 4> direction_outer{};
        std::array<float, 4> attenuation_inner{};
        // The kind of light (@ref traced_light_type), an integer (never float
        // bits a compiler could flush as a denormal).
        uint32_t type{0};
        std::array<uint32_t, 3> pad{};
    };
    static_assert(sizeof(traced_light) == 80, "a traced light mirrors the kernel's std430 record");

    /** @brief The kind of a traced light, as include/traced_lights.hlsli numbers it; 0 for none. */
    ALPHA_API uint32_t traced_light_type(light_type type) noexcept;

    /**
     * @brief @p light as a traced light, or none for an ambient light or a
     *        directional, spot or area light without a direction.
     */
    ALPHA_API std::optional<traced_light> pack_traced_light(const light_proxy& light) noexcept;

    /** @brief Appends the traced form of each of @p lights that has one to @p out, in order. */
    ALPHA_API void pack_traced_lights(std::span<const light_proxy> lights, std::vector<traced_light>& out);

    /** @brief The same, for lights held by pointer (null ones skipped). */
    ALPHA_API void pack_traced_lights(std::span<const light_proxy* const> lights, std::vector<traced_light>& out);

    /** @brief The sum of the colour times the intensity of the ambient lights among @p lights. */
    ALPHA_API core::math::vec3 traced_ambient(std::span<const light_proxy* const> lights) noexcept;
} // namespace rendering_engine
