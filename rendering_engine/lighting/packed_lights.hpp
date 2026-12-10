// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file packed_lights.hpp
 * @brief The GPU layouts of a view's lights: a small uniform block for the
 *        ambient term, the counts and the directional lights, and a storage
 *        buffer of local (point, spot and rect) lights.
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/lighting/light_selection.hpp>

namespace rendering_engine
{
    class light_profile_layers;
    class light_function_layers;

    // std140 mirror of one directional light entry (48 bytes). Every
    // member is vec4-aligned so the C++ layout matches the shared
    // @c DirectionalLight HLSL struct byte-for-byte. A light with a light
    // function (lighting/light_functions.hpp) holds its layer in
    // @c function w, the tangent its plane's tiles run along in
    // @c function xyz and a tile's size in metres in @c direction w; every
    // other light holds -1 in @c function w.
    struct gpu_directional_light
    {
        float direction[4]; // xyz normalized direction, w the light function's tile size
        float color[4];     // rgb radiance pre-multiplied by intensity, a unused
        float function[4];  // xyz the light function's tangent, w its layer (-1 for none)
    };
    static_assert(sizeof(gpu_directional_light) == 48, "gpu_directional_light mirrors the std140 DirectionalLight");

    // The shape of an area light, in @c gpu_local_light::cone w.
    inline constexpr float area_shape_rect = 0.0f;
    inline constexpr float area_shape_disc = 1.0f;
    inline constexpr float area_shape_tube = 2.0f;

    // std430 mirror of one entry of the local-light storage buffer (96
    // bytes), shared by point, spot and area lights. A point light leaves
    // @c direction and @c cone zero. The cone term (x cos(outer angle),
    // y cos(inner angle)) is evaluated in the shared lighting include so
    // every consumer applies it the same way. An area light carries its
    // centre in @c position, its range in @c attenuation x and its shape in
    // @c cone w (area_shape_*); a rect its half-width axis in @c direction
    // (w 1 for two-sided) and its half-height axis in @c cone xyz, a disc
    // its two radius axes there, and a tube its half axis in @c direction
    // xyz and its radius in @c cone x. A shadowed one holds its first
    // shadow tile in @c position w, as a point light does, and the size its
    // shadow widens its filter by in @c attenuation y (0 for a fixed
    // filter). A point or spot light shaped by an IES profile holds the
    // profile's layer of the profile atlas (lighting/light_profiles.hpp) in
    // @c profile w, its nadir in @c direction xyz (a point light's own
    // forward axis) and its horizontal angle 0 in @c profile xyz; every
    // other light holds -1 in @c profile w. A point or spot light with a
    // light function (lighting/light_functions.hpp) holds its layer of the
    // light-function atlas in @c cone z (-1 for none) and its frame as a
    // profile's.
    struct gpu_local_light
    {
        float position[4];    // xyz world position, w the first shadow tile (-1 for none)
        float direction[4];   // xyz normalized direction (spot), w unused
        float color[4];       // rgb radiance pre-multiplied by intensity, a unused
        float attenuation[4]; // x range, y constant, z linear, w quadratic
        float cone[4];        // x cos(outer angle), y cos(inner angle) (spot), z the light function's layer
        float profile[4];     // xyz the IES profile's horizontal angle 0, w its layer (-1 for none)
    };
    static_assert(sizeof(gpu_local_light) == 96, "gpu_local_light mirrors the std430 LocalLight struct");

    // std430 mirror of one tile of the local-light shadow atlas (96 bytes),
    // an entry of the storage buffer the local shadow pass fills and the
    // lit shaders index by a light's first shadow tile
    // (@c gpu_local_light::position w).
    struct gpu_shadow_tile
    {
        core::math::mat4 view_projection{}; // the light-space view-projection the tile was rendered with
        float rect[4]{};                    // the tile in atlas texture coordinates: xy its corner, zw its size
        float params[4]{}; // x the receiver depth bias, y the atlas texel size, z the far plane, w the near plane
    };
    static_assert(sizeof(gpu_shadow_tile) == 96, "gpu_shadow_tile mirrors the std430 ShadowTile struct");

    // A local light that casts through the atlas: its index among the
    // packed local lights (point i at i, spot i after the points, area
    // light i after the spots), the index of its first tile in the tiles
    // buffer and, for an area light whose shadow widens its filter with
    // its size, that size (area_light_size; 0 for a fixed filter).
    struct local_shadow_light
    {
        uint32_t local_index{0};
        int32_t first_tile{-1};
        float penumbra{0.0f};
    };

    // std140 mirror of the per-frame @c Lights block bound in set 0 at
    // binding @c shader_bindings::lights. The layout it must match in HLSL
    // (shaders/include/lights.hlsli) is:
    //
    //   layout(set = 0, binding = BINDING_LIGHTS, std140) uniform Lights
    //   {
    //       vec4 ambient;                                // rgb sum, a unused
    //       ivec4 counts;                                // x directional, y point, z spot, w area
    //       DirectionalLight directional[MAX_DIRECTIONAL];
    //   } u_lights;
    //
    // The point, spot and area lights live in the local-light storage
    // buffer (binding @c shader_bindings::local_lights), the points first,
    // then the spots, then the area lights: point i is entry i, spot i is
    // entry counts.y + i and area light i entry counts.y + counts.z + i.
    struct gpu_lights
    {
        float ambient[4];

        int32_t directional_count;
        int32_t point_count;
        int32_t spot_count;
        int32_t area_count;

        gpu_directional_light directional[max_directional_lights];
    };

    // Packs @p lights into @p out (fully overwritten) and @p local (resized
    // to the view's local light count): the ambient sum, the directional
    // lights and the counts into the block, the point lights, the spot
    // lights and then the area lights, each in the selection's order, into
    // the local entries, none of them with a shadow tile. A point or spot
    // light whose IES profile holds a layer of @p profiles takes it, and a
    // spot, point or directional light with a layer of @p functions takes
    // that; without them none does.
    ALPHA_API void pack_lights(const view_lights& lights,
                               gpu_lights& out,
                               std::vector<gpu_local_light>& local,
                               const light_profile_layers* profiles = nullptr,
                               const light_function_layers* functions = nullptr);

    // Gives each of @p shadows' lights in @p local its first shadow tile;
    // an index past @p local is ignored.
    ALPHA_API void set_shadow_tiles(std::span<const local_shadow_light> shadows,
                                    std::span<gpu_local_light> local) noexcept;
} // namespace rendering_engine
