// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mesh_data.hpp
 * @brief CPU-side geometry: interleaved vertex records of any layout, their
 *        optional indices and object-space bounds.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <assets/mesh_distance_field.hpp>
#include <assets/surface_cards.hpp>
#include <assets/vertex.hpp>
#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    /**
     * @brief Object-space box enclosing the positions of an interleaved
     *        vertex array, reading a @c vec3 at offset 0 of every
     *        @p vertex_stride-byte record.
     *
     * Every named @ref vertex_format leads with its position, so this is
     * the bounds of any engine vertex struct. Returns @c std::nullopt when
     * @p byte_count holds no complete record or @p vertex_stride is too
     * short to carry a @c vec3, so a caller never boxes garbage.
     */
    ALPHA_API std::optional<core::math::aabb>
    compute_position_bounds(const void* vertices, std::size_t byte_count, uint32_t vertex_stride);

    /**
     * @brief One level of detail of indexed geometry: a run of its indices.
     *
     * The levels share the vertices; each draws @ref index_count indices from
     * @ref first_index. @ref error is how far, in object-space units, the
     * level's surface may lie from the full mesh's, which a renderer turns
     * into pixels to pick a level by screen size.
     */
    struct mesh_lod
    {
        uint32_t first_index{0};
        uint32_t index_count{0};
        float error{0.0f};
    };

    /**
     * @brief One cluster (meshlet) of indexed geometry's full level: a run
     *        of its indices, at most a few dozen triangles over at most a few
     *        dozen vertices, with the bounds a renderer culls it by.
     *
     * The clusters tile the full level's indices in order, so drawing every
     * cluster draws the full mesh. @ref bounds and the bounding sphere
     * (@ref sphere_center, @ref sphere_radius) enclose the cluster's
     * triangles in object space. The cone (@ref cone_apex, @ref cone_axis,
     * @ref cone_cutoff) bounds their facing: from an eye at @c e, every
     * triangle faces away, and the cluster can be culled as back faces, when
     * @c dot(normalize(cone_apex - e), cone_axis) @c >= @c cone_cutoff. A
     * cutoff of 1 or more never culls (the triangles face too many ways).
     *
     * In a cluster level-of-detail hierarchy (@ref mesh_data::cluster_hierarchy)
     * a cluster also carries the error of the surface it stands for
     * (@ref lod_error, in object-space units, inside the sphere at
     * @ref lod_center of @ref lod_radius) and the same of the coarser group
     * it was simplified into (@ref parent_error, @ref parent_center,
     * @ref parent_radius; a root's parent error is the largest float). Up
     * the hierarchy errors grow, a group's above each of its clusters', and
     * spheres enclose their children's, so a renderer that draws a cluster
     * exactly when its own error, seen from the camera, is small enough and
     * its parent's is not, draws one closed surface.
     */
    struct mesh_cluster
    {
        uint32_t first_index{0};
        uint32_t index_count{0};
        core::math::aabb bounds{};
        core::math::vec3 sphere_center{};
        float sphere_radius{0.0f};
        core::math::vec3 cone_apex{};
        core::math::vec3 cone_axis{};
        float cone_cutoff{1.0f};
        core::math::vec3 lod_center{};
        float lod_radius{0.0f};
        float lod_error{0.0f};
        core::math::vec3 parent_center{};
        float parent_radius{0.0f};
        float parent_error{std::numeric_limits<float>::max()};
    };

    /** @brief The group of a cluster that was simplified from none: one of the full level's. */
    inline constexpr uint32_t no_cluster_group = 0xffffffffu;

    /**
     * @brief A group of a cluster hierarchy's clusters
     *        (@ref mesh_data::cluster_hierarchy) that share a parent: the
     *        clusters one simplification replaced, streamed together.
     *
     * Its clusters are @ref cluster_paging::members
     * [@ref first_member, @ref first_member + @ref member_count). The
     * clusters made from it, which a renderer draws in its place, lie in its
     * @ref parents, coarser groups; a renderer may hold the group only while
     * they are held, so a coarser surface is always there to fall back to.
     */
    struct cluster_group
    {
        uint32_t first_member{0};
        uint32_t member_count{0};
        uint32_t page{0};
        // The groups holding the clusters simplified from this one, as
        // indices into cluster_paging::groups; empty for a root group.
        std::vector<uint32_t> parents;
    };

    /**
     * @brief One page of a cluster hierarchy: whole groups
     *        (@ref cluster_group) whose geometry a renderer streams in and
     *        out together.
     *
     * Its payload (@ref bytes in memory, or @ref size bytes at @ref offset of
     * the cooked model's page section, assets/cooked_model.hpp) is
     * @ref geometry_words 32-bit words, then @ref vertex_count vertex records
     * of the geometry's @ref mesh_data::vertex_stride: the vertices the
     * page's clusters use, each once, in the order they first use them. Each
     * cluster's geometry (at its @ref cluster_paging::geometry word) is a word
     * holding how many vertices it uses, then each as a page vertex index, in
     * the order its triangles first use them, then its triangles, a word each
     * with the three corners as positions in that list in its low three
     * bytes: the form a mesh shader draws a cluster from.
     */
    struct cluster_page
    {
        uint32_t first_group{0};
        uint32_t group_count{0};
        uint32_t vertex_count{0};
        uint32_t geometry_words{0};
        // The pages holding the parents of this page's groups, each before
        // this one; empty for a root page, which a renderer always holds.
        std::vector<uint32_t> dependencies;
        // Where the payload lies in the cooked model's page section, and how
        // long it is.
        uint64_t offset{0};
        uint32_t size{0};
        // The payload, when it is in memory; empty once read from a cooked
        // model, whose page section holds it.
        std::vector<std::byte> bytes;
    };

    /**
     * @brief A cluster hierarchy cut into pages (assets/cluster_pages.hpp):
     *        its groups, which clusters each holds, and the pages they fill.
     */
    struct cluster_paging
    {
        // Per cluster of the hierarchy: its group, the group it was
        // simplified from (@ref no_cluster_group for the full level's) and
        // where its geometry starts among its page's geometry words.
        std::vector<uint32_t> group;
        std::vector<uint32_t> source;
        std::vector<uint32_t> geometry;
        // The hierarchy's clusters, group after group.
        std::vector<uint32_t> members;
        // The groups, page after page, coarsest first.
        std::vector<cluster_group> groups;
        std::vector<cluster_page> pages;
        // The cooked model whose page section holds the payloads, as the VFS
        // names it, and where that section starts: set by the loader that
        // read the model (a renderer's asset cache); empty while the payloads
        // are in memory.
        std::filesystem::path file;
        uint64_t section{0};

        bool empty() const noexcept
        {
            return pages.empty();
        }
    };

    /**
     * @brief One morph target (blend shape) of indexed geometry: an offset
     *        per vertex of each channel it moves, added to the base vertex
     *        scaled by the target's weight.
     *
     * A channel is either empty (the target does not move it) or holds one
     * offset per vertex of the geometry, in vertex order. The tangent
     * offsets move the tangent's direction and leave its handedness alone,
     * as glTF's do.
     */
    struct morph_target
    {
        // The target's name, or empty when the source names none.
        std::string name;

        std::vector<core::math::vec3> positions;
        std::vector<core::math::vec3> normals;
        std::vector<core::math::vec3> tangents;
    };

    /**
     * @brief CPU-side geometry, as built by a procedural builder or an
     *        importer and uploaded by the renderer's asset cache.
     *
     * Layout-agnostic: vertices are stored as raw interleaved bytes plus a
     * @ref vertex_stride, so the geometry is not tied to one vertex format
     * (position+uv+normal, +tangent, or a custom importer's record all work).
     * @ref format names the record layout when it is one of the engine's
     * vertex structs so renderables can check it against the material that
     * draws it; raw importer records leave it @c custom. @ref indices may be
     * left empty for non-indexed geometry. @ref bounds, or the box
     * @ref compute_bounds derives, is the CPU-side extent world systems such
     * as physics size themselves to.
     */
    struct ALPHA_API mesh_data
    {
        // Raw interleaved vertex data. Fill via @ref from_vertices from a typed
        // vertex container, or write directly from a mesh importer that already
        // has interleaved bytes.
        std::vector<std::byte> vertex_bytes;

        // Optional 32-bit indices; empty means non-indexed geometry.
        std::vector<uint32_t> indices;

        // Size of one vertex in @ref vertex_bytes, in bytes. Must be non-zero
        // for a valid mesh; @ref from_vertices sets it from @c sizeof(VertexT).
        uint32_t vertex_stride{0};

        // Record layout of @ref vertex_bytes. @ref from_vertices deduces it
        // from @c VertexT (one of the @c vertex_* structs, else @c custom); a
        // builder that writes raw bytes sets it by hand, or leaves @c custom
        // when the layout is not one the engine names. For a named format
        // @ref vertex_stride must equal @ref vertex_format_stride.
        vertex_format format{vertex_format::custom};

        // Optional object-space bounds supplied by the builder. When unset
        // they are derived via @ref compute_bounds, which assumes a
        // @c vec3 position at offset 0 of every record — true of every
        // named format. A @c custom record that does not lead with its
        // position must fill this in (an importer already knows its
        // extents) or the box, and any culling based on it, is wrong.
        std::optional<core::math::aabb> bounds;

        // Levels of detail, finest first, when the geometry has them (the
        // cook step builds them, assets/mesh_optimize.hpp): the first is the
        // full mesh, indices [0, its index_count), and each coarser level
        // follows in @ref indices. Empty for geometry with one level, which
        // draws every index.
        std::vector<mesh_lod> lods;

        // The geometry's morph targets, empty for geometry without any. Only
        // geometry whose records carry a position, a normal and a tangent
        // where @c vertex_position_uv_normal_tangent does (that format and
        // its skinned twin) is morphed when drawn; see
        // assets/morph_targets.hpp.
        std::vector<morph_target> morph_targets;

        // The geometry's lightmap UVs, one per vertex in vertex order, or
        // empty for geometry without them: a second set of UVs, in [0, 1],
        // that gives every triangle its own place in a lightmap, no two
        // overlapping (assets/lightmap_uv.hpp). Kept beside the records
        // rather than in them, so every vertex format can carry them.
        std::vector<core::math::vec2> lightmap_uvs;
        // The clusters of the full level, in index order, when the geometry
        // has them (the cook step builds them, assets/mesh_optimize.hpp):
        // each a run of the full level's indices, together all of them.
        // Empty for geometry without clusters, which a renderer culls whole.
        std::vector<mesh_cluster> clusters;
        // The cluster level-of-detail hierarchy, when the geometry has one
        // (the cook step builds it, assets/cluster_hierarchy.hpp): the
        // clusters of every level, finest first, each a run of
        // @ref indices — the full level's clusters (as in @ref clusters),
        // then the coarser ones, whose runs follow every other index — with
        // their own and their parents' errors (@ref mesh_cluster). Empty for
        // geometry without one.
        std::vector<mesh_cluster> cluster_hierarchy;
        // The hierarchy cut into pages a renderer streams
        // (assets/cluster_pages.hpp); empty for geometry without a hierarchy,
        // or whose hierarchy is not paged.
        cluster_paging cluster_pages;
        // The signed distance field of the full level, when the geometry has
        // one (the cook step builds it, assets/mesh_distance_field.hpp).
        std::optional<mesh_distance_field> distance_field;
        // The cards of the full level the surface cache captures it in
        // (assets/surface_cards.hpp); empty when it has none.
        std::vector<surface_card> surface_cards;

        /**
         * @brief Bounds of the positions in @ref vertex_bytes, reading a
         *        @c vec3 at offset 0 of every @ref vertex_stride record.
         *
         * @c std::nullopt for empty geometry or a stride shorter than a
         * @c vec3; see @ref compute_position_bounds.
         */
        std::optional<core::math::aabb> compute_bounds() const;

        /**
         * @brief Builds @ref vertex_bytes from a typed, trivially-copyable
         *        vertex container.
         *
         * The vertex layout is whatever @c VertexT is, so the same cache holds
         * meshes of any format; @ref format is recorded via
         * @ref vertex_format_of so an engine vertex struct is named and any
         * other record is @c custom. @p idx is optional (empty leaves the mesh
         * non-indexed).
         */
        template<typename VertexT>
        static mesh_data from_vertices(const std::vector<VertexT>& verts, std::vector<uint32_t> idx = {})
        {
            static_assert(std::is_trivially_copyable_v<VertexT>, "mesh vertex type must be trivially copyable");

            mesh_data data;
            data.vertex_stride = static_cast<uint32_t>(sizeof(VertexT));
            data.format = vertex_format_of_v<VertexT>;
            data.vertex_bytes.resize(verts.size() * sizeof(VertexT));
            if (!verts.empty())
            {
                std::memcpy(data.vertex_bytes.data(), verts.data(), data.vertex_bytes.size());
            }
            data.indices = std::move(idx);
            return data;
        }
    };
} // namespace assets
