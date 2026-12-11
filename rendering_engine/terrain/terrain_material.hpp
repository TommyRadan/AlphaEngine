// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file terrain_material.hpp
 * @brief The material a terrain is drawn with: up to four layers, each an
 *        albedo texture tiled across the terrain and tinted, blended by the
 *        RGBA weights of a splat map, lit as the standard material lights
 *        its surfaces, holes cut out where the splat map's four weights are
 *        all 0 (assets/terrain.hpp).
 *
 * The template (@ref terrain_material_template) runs the standard
 * material's vertex stage and lighting through
 * @c shaders/include/material_graph.hlsli, as a material graph's does,
 * with @c shaders/materials/terrain.hlsl as its surface; it declares the
 * environment's parameter and texture slots, so the material library binds
 * the scene's environment on its instances. A terrain with holes draws
 * with the @c ALPHA_TEST keyword set, which cuts them out of the surface,
 * its shadows and the depth pre-pass; one without draws opaque, through
 * the vertex stage alone in the depth pre-pass and the shadow passes.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string_view>

#include <core/export.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/materials/material_template.hpp>

namespace rendering_engine
{
    struct material_library;

    /** @brief The layers a terrain blends, one per channel of its splat map. */
    inline constexpr uint32_t terrain_layer_count = 4;

    /** @brief The names the terrain template is registered under and declares its parameters and slots by. */
    namespace terrain_material_names
    {
        /** @brief The template's name in the material library. */
        inline constexpr std::string_view template_name = "terrain";

        /** @brief The splat map: a layer's weight in each of R, G, B and A, all four 0 in a hole. */
        inline constexpr std::string_view splat_map = "splat_map";

        /** @brief Each layer's albedo texture, sRGB, tiled every @ref layer_scale metres. */
        inline constexpr std::array<std::string_view, terrain_layer_count> layer_albedo{
            "layer_albedo0", "layer_albedo1", "layer_albedo2", "layer_albedo3"};

        /** @brief Each layer's tint (@c float4, linear RGB), which multiplies its albedo. */
        inline constexpr std::array<std::string_view, terrain_layer_count> layer_color{
            "layer_color0", "layer_color1", "layer_color2", "layer_color3"};

        /** @brief The metres across one repeat of each layer's albedo (@c float4, a layer per component). */
        inline constexpr std::string_view layer_scale = "layer_scale";

        /** @brief Each layer's perceptual roughness (@c float4, a layer per component). */
        inline constexpr std::string_view layer_roughness = "layer_roughness";

        /**
         * @brief Where the terrain lies in the texture space its layers tile
         *        across (@c float4): in @c x the side, in metres, of the whole
         *        terrain (the one a tile was cut from, assets/terrain_tiles.hpp),
         *        in @c y and @c z where the terrain's texture coordinates start in
         *        the whole one's and in @c w its share of it; (side, 0, 0, 1) for
         *        a terrain that is no tile.
         */
        inline constexpr std::string_view terrain = "terrain";

        /**
         * @brief The slot that holds the page table of a virtual texture
         *        drawn as the terrain's albedo, once across it, in place of
         *        the layers' blend (resources/virtual_texture.hpp), while
         *        @ref virtual_albedo_keyword is set: the first layer's, which
         *        the virtual albedo does not sample, since a template has at
         *        most @c max_material_texture_slots slots.
         */
        inline constexpr std::string_view virtual_albedo_table = layer_albedo[0];

        /** @brief The slot of the virtual albedo's page atlas: the second layer's, likewise. */
        inline constexpr std::string_view virtual_albedo_atlas = layer_albedo[1];

        /** @brief The virtual albedo's layout vector (@c float4, @c virtual_texture::layout_vector). */
        inline constexpr std::string_view virtual_albedo_layout = "virtual_albedo_layout";

        /** @brief The virtual albedo's pages vector (@c float4, @c virtual_texture::pages_vector). */
        inline constexpr std::string_view virtual_albedo_pages = "virtual_albedo_pages";

        /** @brief The template's keyword set while a virtual albedo is bound. */
        inline constexpr std::string_view virtual_albedo_keyword = "VIRTUAL_ALBEDO";
    } // namespace terrain_material_names

    /**
     * @brief The terrain material's template descriptor, drawn in the pass
     *        whose per-frame layout is @p frame_layout (see the file
     *        comment).
     *
     * Its instances are plain @ref material s with no keyword set, reading
     * the @c vertex_position_uv_normal records of the terrain's tiles
     * (assets::build_terrain_tile); its shadow caster, which an
     * alpha-tested instance casts with, is the same source compiled with
     * @c AE_SHADOW_CASTER. Device-free, so a test can validate it.
     */
    ALPHA_API material_template_descriptor terrain_material_template(gpu::bind_group_layout frame_layout);

    /**
     * @brief The terrain template @p library holds, registered from
     *        @ref terrain_material_template the first time a terrain asks
     *        for it, so a game without a terrain compiles none of its
     *        shaders; null, with the reason logged, when it cannot be
     *        registered.
     */
    ALPHA_API std::shared_ptr<material_template> terrain_material_template(material_library& library);
} // namespace rendering_engine
