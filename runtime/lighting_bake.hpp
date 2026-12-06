// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file lighting_bake.hpp
 * @brief Bakes a scene's lightmaps: the indirect light reaching its static,
 *        lightmapped meshes, traced on the GPU, written as lightmap assets
 *        and given to the meshes.
 *
 * A mesh takes part when its node is effectively active and still (neither
 * it nor a node above it moves on its own: a rigid body other than a static
 * one, a character controller, a navigation agent or an animator, the rule
 * the world's HLOD build follows), it is not part of a prefab instance
 * (whose fields its prefab owns), its material is opaque (a blended surface
 * neither takes light nor blocks it; an alpha-tested one counts as solid)
 * and neither skinned nor morphed, and it draws a primitive of a model file
 * with lightmap UVs (a model whose meta sets @c lightmap,
 * assets/lightmap_uv.hpp). Those meshes are both what the bake lights and
 * what its rays meet, so a moving object casts no baked shadow. Their
 * geometry is read again from their models, as a tools build's loose import
 * gives it, so no mesh keeps a CPU copy for a bake; each mesh's square is
 * at least as large as the resolution its lightmap UVs were laid out for.
 *
 * The bake lays every mesh out as a square of a set of lightmaps, finds the
 * surface point of every texel it covers, traces the light arriving there
 * (rendering_engine/lighting/lightmap_baker.hpp) from the scene's
 * directional, point and spot lights bounced off the meshes, their
 * emission and the sky, and writes the lightmaps under the content root.
 * The sky is the caller's (@c trace.sky or @c trace.sky_cube) where set,
 * else the scene's environment probe's cube, the light an unbaked surface
 * takes from the environment, else the scene's ambient light. It stores
 * indirect light only: the lit materials add the lights' direct light at
 * run time. A standard material gives its surfaces its base and emissive
 * colours (without its maps); any other material a mid grey.
 *
 * Every active irradiance volume (runtime/components/irradiance_volume_component.hpp)
 * in the scene and outside a prefab instance is baked with them: a grid of
 * probes through its box, each measuring the light arriving about every
 * direction of its octahedral tile, as a lightmap texel does, and the mean
 * and mean squared distance to the surfaces along each, out to twice the
 * widest spacing of any volume (assets/irradiance_volume.hpp), written as a
 * @c .irradiance.ktx2 asset beside the lightmaps (@c <name>_volume_<n>).
 *
 * Every mesh then draws with its lightmap (mesh_component::set_lightmap),
 * every volume lights with its probes (irradiance_volume_component::set_baked),
 * and the scene, saved, carries both by reference; a mesh this bake leaves
 * out that still names a page of the same name (an inactive, moving or
 * blended one, outside a prefab instance) loses it, as does a volume left
 * out that names a volume of the same name. Every page and volume is
 * finished before any file is touched, written beside its final name and
 * moved in (runtime/staged_files.hpp), with the file it replaces kept aside
 * until the bake, and the scene file when one is given, are done; a failure
 * puts every file back, removes the metas of files that did not exist and
 * gives each mesh back the lightmap it had and each volume its probes. The
 * files kept aside and the higher pages and volumes of a larger earlier
 * bake go last. The same scene, options
 * and seed write the same lightmaps on the same device, driver and build
 * configuration. The bake logs its progress every tenth of the way.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/lighting/lightmap_baker.hpp>

namespace assets
{
    struct asset_database;
    struct asset_record;
} // namespace assets

namespace runtime
{
    struct scene;
    struct node;

    /** @brief How @ref bake_lighting bakes. */
    struct lighting_bake_options
    {
        /** @brief The directory under the content root the lightmaps are written into: relative, without "..". */
        std::string directory{"lightmaps"};
        /**
         * @brief The lightmaps' file stem, a plain file name, followed by their
         *        number; when empty, the scene file's path under the content
         *        root without its extensions, folders joined by underscores.
         */
        std::string name;
        /** @brief The side of every lightmap, in texels: a power of two up to graphics.lightmap_page_size. */
        uint32_t resolution{512};
        /** @brief Roughly how many texels cross one world unit of a mesh's surface. */
        float texels_per_unit{16.0f};
        /**
         * @brief How the light is traced: samples, bounces and the seed. Its
         *        sky is the bake's to set (from @ref sky or the scene); a
         *        valid @c sky_cube is kept.
         */
        rendering_engine::lightmap_trace_options trace{};
        /**
         * @brief The sky's radiance, black included, in place of the scene's
         *        environment and ambient light; none to take the scene's.
         */
        std::optional<core::math::vec3> sky;
        /**
         * @brief A scene file to write the new lightmap fields into
         *        (@ref write_baked_lightmaps), checked before any page is
         *        written; the pages a bake replaces are kept until it is
         *        written, and put back when it cannot be. Empty for none.
         */
        std::filesystem::path scene_file;
        /** @brief Hears the bake's progress, from 0 to 1, and stops it by returning false. */
        rendering_engine::lightmap_bake_progress progress{};
    };

    /** @brief What @ref bake_lighting did. */
    struct lighting_bake_result
    {
        /** @brief The lightmaps written, as the content root names them. */
        std::vector<std::string> lightmaps;
        /** @brief The irradiance volumes written, as the content root names them. */
        std::vector<std::string> volumes;
        /** @brief The probes of those volumes, in all. */
        std::size_t probes{0};
        /** @brief The meshes baked, and the texels they cover. */
        std::size_t meshes{0};
        std::size_t texels{0};
        /** @brief The meshes left out that lost a page of an earlier bake of the same name. */
        std::size_t cleared{0};
        /** @brief The volumes left out that lost a volume of an earlier bake of the same name. */
        std::size_t volumes_cleared{0};
    };

    /**
     * @brief Bakes @p scene's lightmaps and irradiance volumes; see the file comment. Returns what
     *        it wrote, or @c std::nullopt with the reason in @p error: no
     *        engine behind the scene, no content root to write into, a
     *        resolution that is not a power of two or is larger than a
     *        lightmap page, a directory or name outside the content root, no
     *        mesh or volume to bake, a model that cannot be read, a device that cannot
     *        bake, a file that cannot be written, a scene file without a match
     *        for a node, or a progress callback that stopped it. A failure
     *        leaves the pages and volumes as they were.
     */
    ALPHA_API std::optional<lighting_bake_result>
    bake_lighting(scene& scene, const lighting_bake_options& options, std::string& error);

    /**
     * @brief Writes the lightmap fields of @p scene's meshes (@c lightmap and
     *        @c lightmap_scale_offset of a node's @c mesh component, an empty
     *        reference where the mesh has none) and its irradiance volumes
     *        (@c baked of a node's @c irradiance_volume component) into the
     *        scene file @p file,
     *        read again from disk, and nothing else of the scene, so what the
     *        game or a tool changed since the file was read stays out of it.
     *        Only the nodes of @p touched are written, or every node with a
     *        mesh or a volume when it is empty. A node is matched by its path of names
     *        from the root, each with its index among the siblings of the
     *        same name that a save writes as entries, and its mesh and volume
     *        by their types; prefab instances are left as they are. The file
     *        is written beside itself and moved over it, so a failed write
     *        leaves it as it was. With @p check_only, only
     *        checks that each of those nodes has its match, writing nothing.
     *        False, with the reason in @p error, when the file cannot be read,
     *        parsed or written, a node of @p touched is one a save leaves out
     *        (being destroyed, outside the scene's tree, or inside a prefab
     *        instance below its root), or a node has no match in the file.
     */
    ALPHA_API bool write_baked_lightmaps(scene& scene,
                                         const std::filesystem::path& file,
                                         std::string& error,
                                         bool check_only = false,
                                         std::span<const node* const> touched = {});

    /**
     * @brief The model records of an asset database by the canonical key the
     *        VFS gives each one's file, built once for a bake.
     *
     * It holds pointers into the database's records, valid until the
     * database's next scan.
     */
    class ALPHA_API model_index
    {
    public:
        /**
         * @brief Indexes every record of @p database whose importer is
         *        @c model, by the canonical key of its file under the default
         *        VFS's mounts as they are.
         */
        explicit model_index(const assets::asset_database& database);

        /**
         * @brief The record whose file a mesh's cache key
         *        (@c gltf:<canonical path>#mesh<i>/prim<j>) names, or null: the
         *        canonical keys are compared, so the match holds whether the
         *        platform folds case and whether the content root is absolute
         *        or relative.
         */
        const assets::asset_record* find(std::string_view mesh_key) const;

    private:
        std::unordered_map<std::string, const assets::asset_record*> m_by_key;
    };
} // namespace runtime
