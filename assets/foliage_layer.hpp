// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file foliage_layer.hpp
 * @brief A foliage layer's description, a @c .foliage.json file: the types
 *        of plant the layer draws, each with its levels of detail, its look
 *        and the rule that scatters it.
 *
 * The file is a JSON object:
 * @code
 * {
 *     "format": "alphaengine.foliage_layer",
 *     "version": 1,
 *     "cell_size": 32,
 *     "area": { "min": [-200, -200], "max": [200, 200] },
 *     "collision_layer": 0,
 *     "types": [
 *         {
 *             "name": "grass",
 *             "levels": [
 *                 { "mesh": "gltf:models/grass.glb#mesh0/prim0" },
 *                 { "mesh": "gltf:models/grass.glb#mesh1/prim0", "distance": 25 },
 *                 { "mesh": "gltf:models/grass_card.glb#mesh0/prim0", "distance": 45,
 *                   "billboard": true, "albedo": "textures/grass_card.png" }
 *             ],
 *             "cull_distance": 60,
 *             "hysteresis": 0.05,
 *             "albedo": "textures/grass.png",
 *             "color": [1, 1, 1, 1],
 *             "roughness": 0.8,
 *             "alpha_cutoff": 0.5,
 *             "height": 0.6,
 *             "flutter": 0.02,
 *             "casts_shadow": false,
 *             "tint_variation": 0.15,
 *             "scatter": { "density": 2, "scale": [0.8, 1.2], "height": [0, 40], "max_slope": 30,
 *                          "layer": 0, "sink": 0.02, "seed": 1 }
 *         },
 *         {
 *             "name": "pine",
 *             "levels": [ { "mesh": "gltf:models/pine.glb#mesh0/prim0" } ],
 *             "collision": { "radius": 0.3, "height": 8 }
 *         }
 *     ]
 * }
 * @endcode
 *
 * - @c cell_size: the side, in metres, of the cells a type's plants are
 *   drawn in, a draw per cell (rendering_engine/foliage/foliage_cells.hpp);
 *   32 when absent.
 * - @c area: the rectangle of the layer's space the rules scatter over when
 *   the layer has no terrain to stand on, on level ground at height 0;
 *   none when absent.
 * - @c collision_layer: the collision layer, 0 to 31, of the bodies the
 *   types with a @c collision collide as (runtime/physics/physics_layers.hpp);
 *   0 when absent.
 * - @c types: one to @ref foliage_layer_max_types types, a plant's
 *   @c foliage_instance::type indexing them in order:
 *   - @c levels: one to @ref foliage_layer_max_levels levels of detail,
 *     nearest first, each the mesh it draws (a mesh reference, as a scene's
 *     mesh component names one, its geometry in the plant's own space: +Z
 *     up and its origin at the plant's foot, as the file holds it, so a
 *     glTF mesh authored +Y up lies on its side), which of the mesh's own
 *     levels it draws (@c lod, a cooked model's; 0 when absent), the
 *     distance it begins at (@c distance, absent or 0 for the first, rising
 *     from level to level), whether it is a billboard (@c billboard, an
 *     impostor of the plant: a card in the plant's X-Z plane, its foot at
 *     the origin, turned about the plant's up to face the viewer, which
 *     casts no shadow; false when absent) and the texture it draws with in
 *     place of the type's @c albedo (@c albedo, an impostor's picture of
 *     the plant; the type's when absent);
 *   - @c cull_distance: past which the type draws nothing, beyond the last
 *     level's distance; 100 when absent;
 *   - @c hysteresis: how far, as a fraction of a switch distance, a viewer
 *     goes past it before a cell changes level, 0 to 0.5; 0.05 when absent;
 *   - @c albedo: the texture its alpha cuts the plant out by and its colour
 *     tints, a VFS path; none when absent;
 *   - @c color (RGB or RGBA), @c roughness and @c alpha_cutoff (each 0 to
 *     1): its tint, its surface's roughness and the alpha below which it is
 *     cut away;
 *   - @c height: how tall the plant stands, in metres of its meshes, which
 *     the wind bends it over (more the higher); @c flutter: how far, in
 *     metres, its leaves shake across the wind;
 *   - @c casts_shadow and @c tint_variation (0 to 1: how far each plant's
 *     brightness strays from the tint);
 *   - @c scatter: the rule that scatters it (@ref foliage_scatter_rule):
 *     plants per square metre, the range of their scales, of the ground's
 *     heights and its steepest slope in degrees, the ground layer (0 to 3)
 *     they need or -1 for any, how far they are sunk and the seed; none
 *     when absent, the type then placed by hand alone;
 *   - @c collision: the upright capsule each plant collides as, standing
 *     on its foot (@ref foliage_collision), its @c radius and @c height in
 *     metres of the plant's meshes, scaled by the plant's scale; none when
 *     absent, the plants then colliding with nothing.
 *
 * A key the format does not list is an error, as is a value outside its
 * range.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/foliage.hpp>
#include <core/export.hpp>
#include <core/math/vec4.hpp>

namespace assets
{
    /** @brief The most levels of detail a type of plant has. */
    inline constexpr std::size_t foliage_layer_max_levels = 4;

    /** @brief The most types of plant a layer has. */
    inline constexpr std::size_t foliage_layer_max_types = 256;

    /** @brief One level of detail of a type of plant. */
    struct foliage_layer_level
    {
        /** @brief The mesh it draws, a mesh reference (runtime/scene_assets.hpp). */
        std::string mesh;

        /** @brief Which of the mesh's own levels of detail it draws (a cooked model's), clamped to its coarsest. */
        uint32_t lod{0};

        /** @brief The distance from the viewer, in metres, it begins at: 0 for the first level. */
        float distance{0.0f};

        /** @brief Whether the level is a billboard, its mesh a card turned to face the viewer (see the file comment).
         */
        bool billboard{false};

        /** @brief The texture it draws with in place of the type's albedo, a VFS path; empty for the type's. */
        std::string albedo;

        friend bool operator==(const foliage_layer_level&, const foliage_layer_level&) = default;
    };

    /**
     * @brief The upright capsule a type of plant collides as: standing on
     *        the plant's foot, in metres of its meshes, scaled by the plant's
     *        scale.
     */
    struct foliage_collision
    {
        /** @brief The radius of its cylinder and its caps. */
        float radius{0.25f};

        /** @brief Its height from the plant's foot to its top, caps included. */
        float height{2.0f};

        friend bool operator==(const foliage_collision&, const foliage_collision&) = default;
    };

    /** @brief One type of plant of a layer (see the file comment). */
    struct foliage_layer_type
    {
        std::string name;
        std::vector<foliage_layer_level> levels;
        float cull_distance{100.0f};
        float hysteresis{0.05f};
        std::string albedo;
        core::math::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
        float roughness{0.8f};
        float alpha_cutoff{0.5f};
        float height{1.0f};
        float flutter{0.02f};
        bool casts_shadow{true};
        float tint_variation{0.0f};

        /** @brief The rule that scatters the type, its @c type the type's index; none to place it by hand. */
        std::optional<foliage_scatter_rule> scatter;

        /** @brief The capsule each plant collides as; none for plants that collide with nothing. */
        std::optional<foliage_collision> collision;

        friend bool operator==(const foliage_layer_type&, const foliage_layer_type&) = default;
    };

    /** @brief A foliage layer's description (see the file comment). */
    struct ALPHA_API foliage_layer
    {
        float cell_size{32.0f};
        std::optional<foliage_area> area;
        uint32_t collision_layer{0};
        std::vector<foliage_layer_type> types;

        /** @brief The rules of the types that have one, in the types' order. */
        std::vector<foliage_scatter_rule> scatter_rules() const;
    };

    /**
     * @brief Reads a layer's description from the JSON @p text.
     *
     * @return nothing, with @p error (when given) saying what is wrong, when
     *         @p text is not one.
     */
    ALPHA_API std::optional<foliage_layer> parse_foliage_layer(std::string_view text, std::string* error = nullptr);
} // namespace assets
