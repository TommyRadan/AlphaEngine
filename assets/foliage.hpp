// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file foliage.hpp
 * @brief Foliage's CPU data: the plants of a foliage layer, scattered over
 *        a ground by rules, and the file they are kept in.
 *
 * **Layout.** A foliage layer belongs to a node and its plants stand in the
 * node's space: each at a point, turned about the node's +Z (the engine's
 * up) and scaled alike along every axis, and of one of the layer's types,
 * which say what it looks like (a grass tuft, a bush, a tree) by index.
 *
 * **Scattering.** @ref scatter_foliage places the plants of each
 * @ref foliage_scatter_rule over an area of a ground, a
 * @ref foliage_surface that says how high the ground is at a point, which
 * way it faces and how much of each of four layers covers it (a terrain's
 * splat weights, @ref terrain_foliage_surface). Each rule lays a grid of
 * cells @c 1/sqrt(density) metres across, aligned to the layer's origin,
 * and draws one candidate per cell at a point within it from a hash of the
 * cell and the rule's seed, so a candidate depends on its cell alone: the
 * same rule over a part of an area places the very plants it places there
 * over the whole. A candidate stands where the ground's height, slope and
 * layer weight are within the rule's limits.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <assets/image.hpp>
#include <assets/terrain.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>

namespace assets
{
    /** @brief One plant of a foliage layer (see the file comment). */
    struct foliage_instance
    {
        /** @brief Where the plant stands, in the layer's space: the origin of its type's meshes. */
        core::math::vec3 position{};

        /** @brief How far the plant is turned about +Z, in radians. */
        float yaw{0.0f};

        /** @brief The plant's size, as a multiple of its type's meshes'. */
        float scale{1.0f};

        /** @brief The plant's type, an index into the layer's types. */
        uint32_t type{0};

        friend bool operator==(const foliage_instance&, const foliage_instance&) = default;
    };

    /** @brief The ground at one point, as a @ref foliage_surface reports it. */
    struct foliage_ground
    {
        /** @brief The ground's height at the point, in the layer's space. */
        float height{0.0f};

        /** @brief The ground's unit normal at the point. */
        core::math::vec3 normal{0.0f, 0.0f, 1.0f};

        /** @brief How much each of four layers covers the point, each in [0, 1]. */
        core::math::vec4 layers{0.25f, 0.25f, 0.25f, 0.25f};
    };

    /**
     * @brief A ground plants are scattered over: fills @p ground for the
     *        point (@p x, @p y) of the layer's space and returns true, or
     *        returns false where there is no ground to stand on (off the
     *        ground, or in a hole).
     */
    using foliage_surface = std::function<bool(float x, float y, foliage_ground& ground)>;

    /**
     * @brief The ground of a terrain: @p field's heights and normals and, when
     *        @p splat holds a splat map, its four weights, normalised to sum
     *        to 1 (no point is ground in a hole, @ref is_terrain_hole); the
     *        four layers alike without one. A view: @p field's heightmap and
     *        @p splat outlive it.
     */
    ALPHA_API foliage_surface terrain_foliage_surface(const terrain_heightfield& field, const image* splat);

    /** @brief How one type of plant is scattered over a ground (see the file comment). */
    struct foliage_scatter_rule
    {
        /** @brief The type of the plants the rule places. */
        uint32_t type{0};

        /** @brief The plants per square metre where every limit passes; the grid's cells are @c 1/sqrt(density)
         * across. */
        float density{0.1f};

        /** @brief The least and the greatest scale of a plant, drawn evenly between them. */
        float min_scale{1.0f};
        float max_scale{1.0f};

        /** @brief The lowest and the highest ground, in metres of the layer's space, a plant stands on. */
        float min_height{-std::numeric_limits<float>::max()};
        float max_height{std::numeric_limits<float>::max()};

        /** @brief The steepest ground a plant stands on, in degrees from level. */
        float max_slope{90.0f};

        /**
         * @brief The ground layer (0 to 3) whose cover a plant needs, a
         *        candidate standing with the chance of the layer's weight
         *        there; -1 for any ground.
         */
        int32_t layer{-1};

        /** @brief How far below the ground a plant's origin is sunk, in metres, so a slope shows no gap under it. */
        float sink{0.0f};

        /** @brief Mixed into the hash of every cell, so two rules of the same density place different plants. */
        uint32_t seed{0};

        friend bool operator==(const foliage_scatter_rule&, const foliage_scatter_rule&) = default;
    };

    /** @brief A rectangle of the layer's space, from @ref min to @ref max along X and Y. */
    struct foliage_area
    {
        core::math::vec2 min{};
        core::math::vec2 max{};
    };

    /**
     * @brief The plants each of @p rules places over @p area of @p surface
     *        (see the file comment), rule by rule, each rule's in the order
     *        of its cells, row by row from -Y.
     *
     * A rule whose density is not above 0 places none; one so dense that
     * its grid over @p area would pass 16 million cells places none, with a
     * warning logged.
     */
    ALPHA_API std::vector<foliage_instance> scatter_foliage(const foliage_surface& surface,
                                                            std::span<const foliage_scatter_rule> rules,
                                                            const foliage_area& area);

    /**
     * @brief Removes from @p instances the plants within @p radius metres of
     *        @p centre across X and Y, of type @p type alone when it is set,
     *        keeping the order of the rest.
     *
     * @return how many it removed.
     */
    ALPHA_API std::size_t erase_foliage(std::vector<foliage_instance>& instances,
                                        const core::math::vec2& centre,
                                        float radius,
                                        std::optional<uint32_t> type = std::nullopt);

    /**
     * @brief The bytes of a foliage file holding @p instances: the magic
     *        @c AFOL, a version, the count and, for each plant, its position,
     *        yaw, scale and type, little-endian.
     */
    ALPHA_API std::vector<std::byte> encode_foliage(std::span<const foliage_instance> instances);

    /**
     * @brief The plants of the foliage file @p bytes (@ref encode_foliage),
     *        or nothing, with @p error saying why, when it is not one or is
     *        cut short.
     */
    ALPHA_API std::optional<std::vector<foliage_instance>> decode_foliage(std::span<const std::byte> bytes,
                                                                          std::string& error);
} // namespace assets
