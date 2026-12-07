// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file fracture.hpp
 * @brief Pre-fractured meshes: a shape cut into convex pieces by a Voronoi
 *        fracture, made once (by the cook step, or as loose content loads)
 *        and broken at run time without cutting anything.
 *
 * A **fracture asset** is a @c .fracture.json file:
 * @code{.json}
 * {
 *     "mesh": "box:4x3x0.3:1x1x1:position_uv_normal_tangent",
 *     "pieces": 24,
 *     "seed": 7,
 *     "uv_scale": 1.0
 * }
 * @endcode
 * - @c mesh (required): the intact shape, as the structural key of a
 *   procedural mesh (assets/mesh_generators.hpp), the key a scene file's
 *   @c mesh field names, so a destructible node draws the same shape whole;
 * - @c pieces: how many Voronoi sites are scattered through the shape, 2 to
 *   @ref max_fracture_pieces (16 by default); a site whose cell is too small
 *   to keep gives no piece, so a fracture can have fewer;
 * - @c seed: the scatter's seed (1 by default), so the same file always
 *   fractures the same way, on every compiler and platform;
 * - @c uv_scale: the texture repeats per metre of the pieces' UVs (1 by
 *   default).
 *
 * **The fracture** (@ref fracture_mesh) takes the shape as convex: its
 * volume is the intersection of the half-spaces behind its triangles'
 * planes, which is the shape itself for a convex one (a box, a cylinder, a
 * sphere) and lies inside a concave one. It scatters the sites uniformly
 * through that volume from the seed, and cuts each site's Voronoi cell out
 * of it: the volume clipped by the bisecting plane between that site and
 * every other one. Every piece is so a convex polyhedron, a convex-hull
 * collider as it is. Each face is a flat polygon triangulated as a fan,
 * with its own normal and UVs projected along the axis its normal is
 * closest to, in the intact shape's space (so the pieces' textures line up
 * across their cuts), and its vertices relative to the piece's centre of
 * mass. A face on one of the cuts is an inside face.
 *
 * **The cooked form** (@ref write_cooked_fracture) holds the pieces as
 * they are, so cooked content needs neither the generator nor the fracture:
 * the cook step writes it as @c cooked/<guid>.afrac (assets/cook.hpp),
 * which the asset database's manifest names in place of the source, and
 * @ref read_cooked_fracture reads it back. Loose content is fractured as it
 * loads (@ref build_fracture). The same file gives the same pieces either
 * way.
 *
 * The asset database claims the file by its @c .fracture.json extension
 * (the @c fracture importer, assets/asset_database.hpp). The run-time side
 * is runtime/components/destructible_component.hpp.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/mesh_data.hpp>
#include <assets/vertex.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    /** @brief The most sites a fracture scatters. */
    inline constexpr unsigned int max_fracture_pieces = 512;

    /** @brief The version of the cooked form @ref write_cooked_fracture writes. */
    inline constexpr std::uint32_t cooked_fracture_version = 1;

    /** @brief A @c .fracture.json file: what to fracture and how (see the file comment). */
    struct fracture_settings
    {
        /** @brief The intact shape, as a procedural mesh's structural key. */
        std::string mesh;
        /** @brief How many sites are scattered, 2 to @ref max_fracture_pieces. */
        unsigned int pieces{16};
        /** @brief The scatter's seed. */
        std::uint32_t seed{1};
        /** @brief Texture repeats per metre of the pieces' UVs. */
        float uv_scale{1.0f};
    };

    /** @brief One convex piece of a fractured shape. */
    struct fracture_piece
    {
        /** @brief The piece's centre of mass, in the intact shape's space. */
        core::math::vec3 center{};
        /** @brief The piece's volume, in cubic metres of the intact shape's space. */
        float volume{0.0f};
        /** @brief The piece's faces' corners, relative to @ref center, flat-shaded. */
        std::vector<vertex_position_uv_normal> vertices;
        /** @brief Three indices into @ref vertices per triangle, counter-clockwise seen from outside. */
        std::vector<std::uint32_t> indices;
        /** @brief Whether each triangle lies on a cut (an inside face) rather than the intact surface. */
        std::vector<std::uint8_t> inside;
        /** @brief The piece's corners, each once, relative to @ref center: its convex hull. */
        std::vector<core::math::vec3> hull;
    };

    /** @brief A shape cut into pieces. */
    struct fractured_mesh
    {
        /** @brief The pieces, in the order of their sites. */
        std::vector<fracture_piece> pieces;
        /** @brief The intact shape's volume: the sum of the pieces'. */
        float volume{0.0f};
    };

    /**
     * @brief Reads a @c .fracture.json file's text; @c std::nullopt, with the
     *        reason in @p error, when it is not one.
     * @param label Names the file in the warnings about unknown keys.
     */
    ALPHA_API std::optional<fracture_settings>
    parse_fracture_settings(std::string_view text, std::string_view label = {}, std::string* error = nullptr);

    /**
     * @brief Cuts the convex volume behind the triangles of @p positions /
     *        @p indices (three per triangle, counter-clockwise seen from
     *        outside) into the Voronoi cells of @p settings' sites (see the
     *        file comment). Empty when the volume is empty or degenerate.
     */
    ALPHA_API fractured_mesh fracture_mesh(std::span<const core::math::vec3> positions,
                                           std::span<const std::uint32_t> indices,
                                           const fracture_settings& settings);

    /**
     * @brief Fractures the shape @p settings names: the procedural mesh of
     *        its key, cut by @ref fracture_mesh. @c std::nullopt, with the
     *        reason in @p error, when the key names no shape or the fracture
     *        has no piece.
     */
    ALPHA_API std::optional<fractured_mesh> build_fracture(const fracture_settings& settings,
                                                           std::string* error = nullptr);

    /** @brief The cooked form of @p fracture (see the file comment). */
    ALPHA_API std::vector<std::byte> write_cooked_fracture(const fractured_mesh& fracture);

    /**
     * @brief Reads the cooked form back; @c std::nullopt, with the reason in
     *        @p error, when @p bytes are not one of this version.
     */
    ALPHA_API std::optional<fractured_mesh> read_cooked_fracture(std::span<const std::byte> bytes,
                                                                 std::string* error = nullptr);

    /**
     * @brief The drawable geometry of @p piece: its vertices with tangents,
     *        as @c vertex_position_uv_normal_tangent records around its
     *        centre.
     */
    ALPHA_API mesh_data fracture_piece_mesh(const fracture_piece& piece);
} // namespace assets
