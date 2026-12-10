// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file surface_cards.hpp
 * @brief A mesh's surface cards: the oriented views of its surface that
 *        dynamic global illumination keeps its surface cache in.
 *
 * A card looks at the mesh along one axis of its object space, from one of
 * the six faces of its bounds (@ref surface_card::face), and captures what
 * it sees of the mesh over the face's rectangle: its albedo, normal,
 * emission and depth, which the surface cache lights each frame, so that a
 * ray that hits the mesh reads the light leaving the point it hit from the
 * card that saw that point.
 *
 * **Placement.** Each face of the bounds whose rectangle is not degenerate
 * (a flat mesh keeps the two faces across its plane alone) casts a grid of
 * @ref surface_card_options::coverage_rays rays a side through the bounds
 * along its axis; the share that meet the mesh is the card's
 * @ref surface_card::coverage, and a face that sees less of the mesh than
 * @ref surface_card_options::min_coverage keeps no card. A card's texels
 * follow the face's size at @ref surface_card_options::texels_per_unit,
 * clamped to [@ref surface_card_options::min_texels,
 * @ref surface_card_options::max_texels] per side.
 *
 * Placement reads only the mesh's full level through its triangles'
 * @ref bvh, ray by ray in a fixed order, so it is deterministic, and the
 * same surface gives the same cards in whatever order its indices come.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    struct bvh;
    struct bvh_triangle;
    struct mesh_data;

    /** @brief The faces of the bounds a card may look from: +X, -X, +Y, -Y, +Z, -Z. */
    inline constexpr uint32_t surface_card_faces = 6;

    /** @brief One card of a mesh; see the file comment. */
    struct surface_card
    {
        /**
         * @brief The face of the bounds it looks from: its axis (face / 2)
         *        and the side (+ for an even face), so it looks along the
         *        axis's opposite direction, into the mesh.
         */
        uint32_t face{0};
        /** @brief The box it captures, in the mesh's object space: the mesh's bounds. */
        core::math::vec3 min{0.0f, 0.0f, 0.0f};
        core::math::vec3 max{0.0f, 0.0f, 0.0f};
        /** @brief Its texels along its first and its second tangent (@ref surface_card_tangents). */
        uint32_t width{0};
        uint32_t height{0};
        /** @brief The share of its rays that met the mesh, in (0, 1]. */
        float coverage{0.0f};

        bool operator==(const surface_card&) const = default;
    };

    /** @brief How @ref place_surface_cards places cards. */
    struct surface_card_options
    {
        /** @brief A card's texels per unit of object space along each side. */
        float texels_per_unit{16.0f};
        /** @brief The fewest and the most texels a card has along a side. */
        uint32_t min_texels{4};
        uint32_t max_texels{128};
        /** @brief The least share of its rays a face must see the mesh with to keep a card. */
        float min_coverage{0.05f};
        /** @brief The rays a face casts along each side of its rectangle to measure its coverage. */
        uint32_t coverage_rays{8};
    };

    /** @brief The axis a card of @p face looks along (0 X, 1 Y, 2 Z). */
    constexpr uint32_t surface_card_axis(uint32_t face) noexcept
    {
        return face / 2;
    }

    /** @brief The outward direction of @p face along its axis: +1 or -1. */
    constexpr float surface_card_side(uint32_t face) noexcept
    {
        return face % 2 == 0 ? 1.0f : -1.0f;
    }

    /**
     * @brief The axes a card of @p face spans, its width's and its
     *        height's: the two axes after its own, in cyclic order.
     */
    constexpr std::array<uint32_t, 2> surface_card_tangents(uint32_t face) noexcept
    {
        const uint32_t axis = surface_card_axis(face);
        return {(axis + 1) % 3, (axis + 2) % 3};
    }

    /**
     * @brief The cards of the surface @p triangles make, through their
     *        hierarchy @p tree, over @p bounds, in face order.
     */
    ALPHA_API std::vector<surface_card> place_surface_cards(std::span<const bvh_triangle> triangles,
                                                            const bvh& tree,
                                                            const core::math::aabb& bounds,
                                                            const surface_card_options& options = {});

    /**
     * @brief The cards of @p mesh's full level (assets/mesh_distance_field.hpp's
     *        @c full_level_triangles); empty for geometry with no triangle.
     */
    ALPHA_API std::vector<surface_card> build_mesh_surface_cards(const mesh_data& mesh,
                                                                 const surface_card_options& options = {});
} // namespace assets
