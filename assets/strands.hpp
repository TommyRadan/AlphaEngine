// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file strands.hpp
 * @brief Strand hair and fur: strands as runs of points, bound to the
 *        triangles of the mesh they grow from, imported from glTF lines or
 *        grown from a groom description.
 *
 * **A strand set** (@ref strand_set) holds strands, each a run of at least
 * two points from its root to its tip, in the space of the mesh it grows
 * from, with an optional radius per point. A strand bound to a mesh names
 * its root's triangle, by the index of the triangle's first index divided
 * by three, and the barycentrics of the root on it (@ref strand_root), so
 * the root follows the triangle as the mesh is skinned.
 *
 * **A strand asset** (@ref strand_asset) is the strands drawn, the render
 * strands, and the fewer strands simulated, the guides, which are render
 * strands picked across the roots by farthest-point sampling
 * (@ref make_strand_asset); each render strand follows the three guides
 * whose roots are nearest its own, weighted by inverse distance
 * (@ref strand_guide_weights), and a guide follows itself alone.
 *
 * **From glTF** (@c gltf_document::strands, assets/gltf_importer.hpp):
 * a LINE_STRIP primitive is one strand, its first point the root; a
 * LINES primitive's segments are chained into strands where one segment's
 * end is the next one's start by index, each strand rooted at the point no
 * segment ends at. A @c _RADIUS attribute of floats gives each point its
 * radius. The importer binds the strands of a mesh to the first TRIANGLES
 * primitive of the same mesh it imports, which a skinned head carries beside
 * its hair, and the cook binds them again to that primitive once it has
 * reordered its triangles.
 *
 * **A groom** (@ref groom_description, a @c .groom.json file of the
 * @c groom importer, read by @ref parse_groom) grows strands over the
 * triangles of a scalp (@ref grow_groom): their count is the scalp's area
 * times the density, up to a limit; each root is drawn at random over the
 * area, each strand rises along the triangle's normal bent toward the
 * comb's direction, its length varied at random, curled about its own axis
 * and pulled toward the strand at the centre of its clump. Every choice is
 * drawn from the groom's seed over the scalp's triangles in an order of their
 * positions alone, so the same groom on the same scalp, its triangles listed
 * in any order, grows the
 * same roots, guides and clumps on every platform; the curl's points, which
 * go through the platform's sine and cosine, may differ in their last bit.
 *
 * A groom file:
 * @code{.json}
 * {
 *     "version": 1,
 *     "scalp": { "model": "characters/head.gltf", "node": "head" },
 *     "length": 0.12, "length_variation": 0.25,
 *     "density": 30000, "max_strands": 20000, "segments": 12,
 *     "root_radius": 0.0004, "tip_radius": 0.0001,
 *     "comb": [0, 0, -1], "comb_strength": 0.6,
 *     "clumps": 200, "clump_strength": 0.5,
 *     "curl_radius": 0.004, "curl_turns": 3,
 *     "guides": 256, "seed": 7
 * }
 * @endcode
 *
 * Nothing here touches the device.
 */

#pragma once

#include <assets/mesh_data.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace assets
{
    /** @brief The triangle of a root that names none: the strand is not bound. */
    inline constexpr uint32_t no_strand_triangle = 0xffffffffu;

    /** @brief Where a strand's root lies on the mesh it grows from. */
    struct strand_root
    {
        // The triangle: its first index's position in the mesh's indices,
        // divided by three; @ref no_strand_triangle when unbound.
        uint32_t triangle{no_strand_triangle};

        // The root's barycentrics on the triangle's three corners, in index
        // order; they sum to 1.
        core::math::vec3 barycentric{1.0f, 0.0f, 0.0f};
    };

    /**
     * @brief Strands, each a run of points from its root to its tip.
     *
     * Strand @c i is the points from @c offsets[i] to @c offsets[i + 1];
     * @ref offsets holds one more entry than there are strands, or none
     * when there are none.
     */
    struct strand_set
    {
        std::vector<core::math::vec3> points;

        // One per point, or empty: every point is drawn at the width the
        // drawing gives the hair.
        std::vector<float> radii;

        std::vector<uint32_t> offsets;

        // One per strand once bound (@ref bind_strand_roots), or empty.
        std::vector<strand_root> roots;

        /** @brief The number of strands. */
        [[nodiscard]] std::size_t count() const noexcept
        {
            return offsets.empty() ? 0 : offsets.size() - 1;
        }

        /** @brief The points of strand @p strand. */
        [[nodiscard]] std::span<const core::math::vec3> strand(std::size_t strand) const noexcept
        {
            return std::span<const core::math::vec3>(points).subspan(offsets[strand],
                                                                     offsets[strand + 1] - offsets[strand]);
        }

        /**
         * @brief Appends a strand of @p strand_points, with one radius per
         *        point in @p strand_radii or none.
         *
         * A set keeps radii for all of its points or for none: a strand
         * with radii added to a set without them (or the reverse) gives the
         * other strands' points the radius 0, which @ref validate_strands
         * accepts.
         */
        ALPHA_API void add(std::span<const core::math::vec3> strand_points, std::span<const float> strand_radii = {});
    };

    /**
     * @brief Whether @p strands is whole: its offsets rise from 0 to the
     *        number of points, each strand has at least two points, its
     *        radii are one per point or none, finite and not negative, its
     *        points are finite and its roots are one per strand or none.
     *        Fills @p error with the first rule it breaks.
     */
    ALPHA_API bool validate_strands(const strand_set& strands, std::string& error);

    /**
     * @brief Binds every strand's root to the triangle of @p positions and
     *        @p indices nearest its first point, with the barycentrics of
     *        the triangle's point nearest it.
     *
     * Each strand is measured against every triangle, so it is meant for
     * the cook and the import, not for a frame. A degenerate triangle is
     * skipped; with no triangle left, the roots stay unbound.
     */
    ALPHA_API void bind_strand_roots(strand_set& strands,
                                     std::span<const core::math::vec3> positions,
                                     std::span<const uint32_t> indices);

    /**
     * @brief Binds every strand's root to the full level of @p mesh, whose
     *        records lead with their position: the indices of its full
     *        level (assets/mesh_distance_field.hpp's
     *        @c full_level_index_count).
     *
     * What the cook runs after it reorders a scalp's triangles for the GPU,
     * so the roots name the triangles of the geometry it writes.
     */
    ALPHA_API void bind_strand_roots(strand_set& strands, const mesh_data& mesh);

    /**
     * @brief The point of the mesh @p root names: its triangle's corners
     *        blended by its barycentrics. The origin for an unbound root.
     */
    ALPHA_API core::math::vec3 strand_root_position(const strand_root& root,
                                                    std::span<const core::math::vec3> positions,
                                                    std::span<const uint32_t> indices);

    /** @brief The three guides a render strand follows and their weights, which sum to 1. */
    struct strand_guide_weights
    {
        std::array<uint32_t, 3> guides{0, 0, 0};
        std::array<float, 3> weights{1.0f, 0.0f, 0.0f};
    };

    /**
     * @brief Strands drawn and the guides simulated in their place.
     *
     * @ref guide_strands names, for each guide, the render strand it is;
     * @ref guides holds a copy of those strands.
     */
    struct strand_asset
    {
        strand_set render;
        strand_set guides;
        std::vector<uint32_t> guide_strands;

        // One per render strand.
        std::vector<strand_guide_weights> interpolation;
    };

    /**
     * @brief Picks @p guide_count guides among @p render's strands and
     *        weights every strand by its nearest guides.
     *
     * The guides are picked by farthest-point sampling over the roots'
     * first points, from strand 0, so they spread over the area the strands
     * grow from; @p guide_count is clamped to the number of strands (and to
     * at least one when there are any).
     */
    ALPHA_API strand_asset make_strand_asset(strand_set render, std::size_t guide_count);

    /** @brief How a groom grows strands over a scalp. */
    struct groom_description
    {
        // The model holding the scalp and the node drawing it, which the
        // component growing the groom resolves; either may be empty, the
        // scalp then the mesh of the groom's own node.
        std::string scalp_model;
        std::string scalp_node;

        // Metres, and the share of it a strand's length varies by.
        float length{0.1f};
        float length_variation{0.2f};

        // Strands per square metre of the scalp, up to @ref max_strands.
        float density{20000.0f};
        uint32_t max_strands{20000};

        // Segments per strand; a strand has one point more.
        uint32_t segments{8};

        // Metres at the root and at the tip, blended along the strand.
        float root_radius{0.0004f};
        float tip_radius{0.0001f};

        // The direction strands bend toward from the scalp's normal, in the
        // scalp's space, and how far by the tip, 0 to 1.
        core::math::vec3 comb{0.0f, 0.0f, -1.0f};
        float comb_strength{0.0f};

        // Clumps the strands gather in and how far a tip is pulled toward
        // its clump's centre strand, 0 to 1.
        uint32_t clumps{0};
        float clump_strength{0.0f};

        // Metres of the curl about a strand's axis at its tip, and the turns
        // it makes from root to tip.
        float curl_radius{0.0f};
        float curl_turns{0.0f};

        // The guides simulated in the render strands' place.
        uint32_t guides{64};

        uint32_t seed{1};
    };

    /**
     * @brief Reads a groom file (see the file comment); std::nullopt, with
     *        the reason in @p error, for a file that is not one or breaks a
     *        limit (a negative length, a density, a share outside 0 to 1, no
     *        segment or more than 64).
     */
    ALPHA_API std::optional<groom_description> parse_groom(std::string_view text, std::string& error);

    /**
     * @brief Grows @p groom over the triangles of @p positions and
     *        @p indices, the scalp, with the vertex @p normals where given
     *        (one per position) and the triangles' own otherwise.
     *
     * Every strand is bound to the triangle it grows from. A scalp with no
     * area grows no strand.
     */
    ALPHA_API strand_asset grow_groom(const groom_description& groom,
                                      std::span<const core::math::vec3> positions,
                                      std::span<const uint32_t> indices,
                                      std::span<const core::math::vec3> normals = {});
} // namespace assets
