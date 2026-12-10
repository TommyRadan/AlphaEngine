// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file surface_target.hpp
 * @brief The thin surface target the depth pre-pass draws beside its depth
 *        while a pass asks for it: each pixel's world normal and perceptual
 *        roughness, which the passes that trace the scene from the view's
 *        surfaces read.
 *
 * Each texel (@ref surface_target_format) holds, in @c xy, the unit world
 * normal in the octahedral layout mapped to [0, 1]
 * (@ref encode_surface_normal), in @c z the perceptual roughness and in
 * @c w 1 where a material wrote the surface. A pixel no surface variant
 * drew (the sky, a material whose template has none, a transparent
 * surface, which the pre-pass skips) keeps the clear value,
 * @ref no_surface: no surface, of roughness 1, which a tracer takes as a
 * surface not to trace from. @c shaders/include/surface_target.hlsli holds
 * the shader half; these are its CPU twins.
 */

#pragma once

#include <array>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine
{
    /** @brief The surface target's format: half floats, the normal's two octahedral coordinates in xy. */
    inline constexpr gpu::texture_format surface_target_format = gpu::texture_format::rgba16_float;

    /** @brief The clear value of a pixel no surface variant drew. */
    inline constexpr std::array<float, 4> no_surface{0.5f, 0.5f, 1.0f, 0.0f};

    /** @brief The unit normal @p n in the octahedral layout, in [0, 1]^2. */
    ALPHA_API core::math::vec2 encode_surface_normal(const core::math::vec3& n);

    /** @brief The unit normal at @p encoded of the octahedral layout. */
    ALPHA_API core::math::vec3 decode_surface_normal(const core::math::vec2& encoded);

    /** @brief The texel of a surface of unit normal @p normal and perceptual @p roughness. */
    ALPHA_API core::math::vec4 encode_surface(const core::math::vec3& normal, float roughness);

    /** @brief A decoded texel: whether a surface was drawn there, its unit normal and its roughness. */
    struct decoded_surface
    {
        bool drawn{false};
        core::math::vec3 normal{0.0f, 0.0f, 1.0f};
        float roughness{1.0f};
    };

    /** @brief The texel @p texel decoded. */
    ALPHA_API decoded_surface decode_surface(const core::math::vec4& texel);
} // namespace rendering_engine
