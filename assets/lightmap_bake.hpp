// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file lightmap_bake.hpp
 * @brief The CPU stages of a lightmap bake, around the GPU path tracer that
 *        lights the texels (rendering_engine/lighting/lightmap_baker.hpp):
 *        where each mesh's charts go in the lightmaps, which texels its
 *        triangles cover and where on the surface each lies, and the
 *        lightmap the traced texels make once denoised, dilated and given
 *        their levels.
 *
 * A bake lays every mesh's lightmap UVs (assets/lightmap_uv.hpp) out as a
 * square in one of a set of square lightmaps, sized by the mesh's surface
 * area (@ref pack_lightmap_charts); finds, for each lightmap texel whose
 * centre a triangle covers, the world position and normal there
 * (@ref rasterize_lightmap_texels); has the GPU trace each texel's light;
 * and turns the light back into lightmaps (@ref finish_lightmap). Every
 * stage gives the same output for the same input.
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <assets/lightmap.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>

namespace assets
{
    /** @brief How @ref pack_lightmap_charts lays the meshes out. */
    struct lightmap_layout_options
    {
        /** @brief The side of every lightmap, in texels (a power of two). */
        uint32_t resolution{512};
        /** @brief The texels across one unit of a mesh's surface, roughly: a chart is the square root of its area times
         * this. */
        float texels_per_unit{16.0f};
        /** @brief The smallest chart side, in texels. */
        uint32_t min_chart{8};
        /** @brief The empty texels kept between two charts. */
        uint32_t padding{2};
    };

    /** @brief Where one mesh's charts lie: a square of one lightmap. */
    struct lightmap_chart
    {
        /** @brief The lightmap the square is in. */
        uint32_t lightmap{0};
        /** @brief The square's corner and side, in texels. */
        uint32_t x{0};
        uint32_t y{0};
        uint32_t size{0};
        /** @brief The scale (xy) and offset (zw) that take the mesh's lightmap UVs onto the square. */
        core::math::vec4 scale_offset{1.0f, 1.0f, 0.0f, 0.0f};
    };

    /** @brief Every mesh's chart square, in the order of the areas packed, and how many lightmaps they take. */
    struct lightmap_layout
    {
        std::vector<lightmap_chart> charts;
        uint32_t lightmap_count{0};
    };

    /**
     * @brief Lays out one square per mesh of @p surface_areas (each mesh's
     *        surface area in world units), largest first, row by row, in as
     *        few lightmaps as they fit. A square is never smaller than its
     *        mesh's entry of @p unwrap_sizes, the resolution its lightmap UVs
     *        were laid out for (assets/lightmap_uv.hpp: their padding is two
     *        texels at that size, so a smaller square would let charts
     *        bleed into each other), where given (0, or a shorter span, for
     *        none). A square larger than a lightmap is shrunk to fit one.
     */
    lightmap_layout pack_lightmap_charts(std::span<const float> surface_areas,
                                         const lightmap_layout_options& options,
                                         std::span<const uint32_t> unwrap_sizes = {});

    /** @brief One mesh's triangles, placed in the world, with their lightmap UVs. */
    struct lightmap_bake_mesh
    {
        std::span<const core::math::vec3> positions;
        std::span<const core::math::vec3> normals;
        std::span<const core::math::vec2> lightmap_uvs;
        std::span<const uint32_t> indices;
    };

    /** @brief A lightmap texel a mesh covers, with the surface point at its centre. */
    struct lightmap_texel
    {
        uint32_t lightmap{0};
        uint32_t x{0};
        uint32_t y{0};
        core::math::vec3 position{};
        core::math::vec3 normal{};
    };

    /**
     * @brief Every texel of the lightmaps whose centre a triangle of
     *        @p meshes covers, placed by the mesh's chart in @p layout (one
     *        per mesh, in order), lightmap by lightmap, row by row; a texel
     *        two triangles cover is the first's.
     */
    std::vector<lightmap_texel> rasterize_lightmap_texels(std::span<const lightmap_bake_mesh> meshes,
                                                          const lightmap_layout& layout,
                                                          uint32_t resolution);

    /** @brief How @ref finish_lightmap cleans the traced light up. */
    struct lightmap_finish_options
    {
        /** @brief The texels around each covered one the denoise averages with, in each direction; 0 keeps the trace.
         */
        uint32_t denoise_radius{1};
        /** @brief How many texels the charts' light is grown past their edges, into the padding. */
        uint32_t dilation{4};
    };

    /**
     * @brief The lightmap @p resolution texels across whose covered texels
     *        are @p texels, lit by @p light (one irradiance-over-pi value
     *        per texel, in order): each covered texel averaged with the
     *        covered texels around it that face its way, the charts' light
     *        grown into the padding, and the levels below it averaged from
     *        the covered texels. Covered texels have alpha 1, grown and empty
     *        ones 0.
     */
    lightmap finish_lightmap(uint32_t resolution,
                             std::span<const lightmap_texel> texels,
                             std::span<const core::math::vec3> light,
                             const lightmap_finish_options& options = {});
} // namespace assets
