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
 * Every mesh then draws with its lightmap (mesh_component::set_lightmap),
 * and the scene, saved, carries the lightmaps by reference. Pages a larger
 * earlier bake of the same name left are removed, and a failed write takes
 * back the files the bake wrote. The same scene, options and seed write the
 * same lightmaps on the same device, driver and build configuration. The
 * bake logs its progress every tenth of the way.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/lighting/lightmap_baker.hpp>

namespace runtime
{
    struct scene;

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
        /** @brief How the light is traced: samples, bounces and the seed. */
        rendering_engine::lightmap_trace_options trace{};
        /** @brief Hears the bake's progress, from 0 to 1, and stops it by returning false. */
        rendering_engine::lightmap_bake_progress progress{};
    };

    /** @brief What @ref bake_lighting did. */
    struct lighting_bake_result
    {
        /** @brief The lightmaps written, as the content root names them. */
        std::vector<std::string> lightmaps;
        /** @brief The meshes baked, and the texels they cover. */
        std::size_t meshes{0};
        std::size_t texels{0};
    };

    /**
     * @brief Bakes @p scene's lightmaps; see the file comment. Returns what
     *        it wrote, or @c std::nullopt with the reason in @p error: no
     *        engine behind the scene, no content root to write into, a
     *        resolution that is not a power of two or is larger than a
     *        lightmap page, a directory or name outside the content root, no
     *        mesh to bake, a model that cannot be read, a device that cannot bake, a file that cannot be
     *        written, or a progress callback that stopped it.
     */
    ALPHA_API std::optional<lighting_bake_result>
    bake_lighting(scene& scene, const lighting_bake_options& options, std::string& error);

    /**
     * @brief Writes the lightmap fields of @p scene's meshes (@c lightmap and
     *        @c lightmap_scale_offset of each @c mesh component) into the
     *        scene file @p file, read again from disk, and nothing else of the
     *        scene, so what the game or a tool changed since the file was read
     *        stays out of it. A node is matched by its path of names from the
     *        root, each with its index among its siblings of the same name;
     *        prefab instances are left as they are. False, with the reason in
     *        @p error, when the file cannot be read, parsed or written, or a
     *        baked mesh's node or component has no match in it.
     */
    ALPHA_API bool write_baked_lightmaps(scene& scene, const std::filesystem::path& file, std::string& error);
} // namespace runtime
