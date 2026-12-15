// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file cook.hpp
 * @brief The cook step: turns a project's source content into the
 *        runtime-ready content a shipped build loads, with no source glTF
 *        or image file in it.
 *
 * Each processed asset's output (a texture, model, string table, encoded
 * clip, fracture, and the checked captures, lightmaps, volumes and
 * navigation meshes) is taken from the derived data cache when
 * @ref cook_options::cache holds it under the key of everything it is made
 * from, and stored there when it does not (assets/derived_data_cache.hpp);
 * the output is the same bytes either way.
 *
 * The cook scans the source content root with an asset database (writing
 * any missing meta file, as a tools build does, unless frozen,
 * @ref cook_options::frozen) and writes, under the output content root:
 * - every **texture** as a KTX2 file, @c cooked/<guid>.ktx2: RGBA8 in the
 *   colour space its meta's @c color_space names (@c "srgb" or
 *   @c "linear"), with its mip chain when @c mipmaps is set
 *   (assets/ktx2_writer.hpp); a source that is already KTX2 is copied as it
 *   is; one whose meta sets @c virtual is cut into the pages of a virtual
 *   texture instead, @c cooked/<guid>.vtex (assets/virtual_texture.hpp), of
 *   the meta's @c page_size and @c page_border texels;
 * - every **model** (glTF / GLB) as a cooked model, @c cooked/<guid>.amodel
 *   (assets/cooked_model.hpp): the imported document, its image files named
 *   by path, so they load from their own cooked textures, each primitive
 *   reordered for the GPU and given its levels of detail and its clusters
 *   (assets/mesh_optimize.hpp) with their level-of-detail hierarchy
 *   (assets/cluster_hierarchy.hpp), cut into the pages a renderer streams
 *   (assets/cluster_pages.hpp), its signed distance field
 *   (assets/mesh_distance_field.hpp, at the meta's @c distance_field_density voxels per unit, 8 by default)
 *   and its surface cards (assets/surface_cards.hpp, at the meta's @c surface_card_density texels per unit,
 *   16 by default), unless its meta sets @c optimize, @c lods, @c clusters, @c cluster_lods, @c cluster_pages,
 *   @c distance_field or @c surface_cards to false, and, when its meta sets @c lightmap to true,
 * given lightmap UVs first: the file's @c TEXCOORD_1, else generated (assets/lightmap_uv.hpp) for a lightmap of about
 *   @c lightmap_resolution texels a side (64 by default);
 * - every **audio** asset whose meta's @c format is @c "vorbis" or
 *   @c "opus" encoded to that format (assets/audio_encode.hpp):
 *   @c cooked/<guid>.ogg, Ogg Vorbis at the meta's @c quality (-0.1 to 1,
 *   0.4 by default) and the source's rate, or @c cooked/<guid>.opus, Ogg
 *   Opus at the meta's @c bitrate (kbit/s, 96 by default; resampled to
 *   48 kHz as a loop when @c loop is true, so a seamless loop stays
 *   seamless), from a WAV or
 *   Ogg source, mono or stereo; with @c "source", the default, or in a
 *   build without the engine's audio, it is copied as it is. The engine's
 *   mixer reads the cooked file for the source's path and streams a long
 *   one (core/audio/audio.hpp);
 * - with the engine's audio, a **viseme track** for each dialogue line's
 *   audio (assets/dialogue.hpp) in each locale whose string tables hold the
 *   line's text, made from the audio and that text as its transcript
 *   (assets/viseme_track.hpp) and written at the audio's path with its
 *   extension replaced by @c .visemes.json, unless the content has a track
 *   there already, which ships as it is;
 * - every **string table** (@c .strings.json) in its cooked form,
 *   @c cooked/<guid>.astr (assets/string_table.hpp), checked as it is read;
 * - every other asset as a copy at its own path:
 *   - audio left in its source format
 *   - behaviour trees
 *   - fonts
 *   - material graphs
 *   - particle effects
 *   - physics materials
 *   - prefabs
 *   - ragdolls
 *   - scenes
 *   - scripts
 *   - shaders
 *
 *   a behaviour tree only once it reads as one (assets/behavior_tree.hpp),
 *   an environment query only once it reads as one (assets/env_query.hpp),
 *   a state tree only once it reads as one (assets/state_tree.hpp),
 *   a material graph only once it generates its shader
 *   (assets/material_graph.hpp), a particle effect only once it reads as
 *   one (assets/particle_effect.hpp), and a physics material or a ragdoll
 *   only once it reads as one
 *   (assets/physics_material.hpp, assets/ragdoll.hpp; with the engine's
 *   physics);
 * - every **baked navigation mesh** (@c .navmesh, assets/navmesh_data.hpp),
 *   with the engine's physics, as @c cooked/<guid>.anav: its bytes as they
 *   are, checked as they are read (its version, every tile there and
 *   Detour's), with a warning when it was baked from a scene the content
 *   does not have; without the engine's physics it is copied;
 * - every **fracture** (@c .fracture.json, assets/fracture.hpp) cut into
 *   its pieces, as @c cooked/<guid>.afrac, so cooked content breaks
 *   without fracturing anything;
 * - every **world** of the game's (@c .world.json, assets/world_layout.hpp)
 *   at its own path, once it parses; a world edited as one (its
 *   @c objects, assets/world_partition.hpp) partitioned again first by what
 *   its objects draw, its cells and persistent level written whole as
 *   @c <world>.partition/<name>.scene.json in place of those it lists;
 *   and, when it gives an HLOD distance,
 *   with each cell given an HLOD (assets/hlod_build.hpp) built from its
 *   scene's static meshes, its prefab instances', its terrains and its
 *   foliage trees: the merged, simplified mesh as a cooked model,
 *   @c cooked/<guid>.amodel, which the manifest lists for the source path
 *   @c <world>.hlod/<guid>.glb no file holds, its textures baked from the
 *   cell's materials (base colour, normal and ORM, @c cooked/<guid>.ktx2,
 *   listed for @c <world>.hlod/<guid>.<kind>.png), and a scene of one node
 *   drawing it with a standard material of those textures (or, for a mesh
 *   that cannot be unwrapped, the cell's mean colour),
 *   @c <world>.hlod/<guid>.scene.json,
 *   which the cooked world names as the cell's @c hlod (@c <world> is the
 *   world's path without @c .world.json, and the GUID is made from the
 *   world's and the cell's names, so a cook of the same content gives the
 *   same files); a cell with nothing to merge gets none, and a cook that
 *   would write over a file of the content fails; for a world with
 *   @c hlod_levels, each square of 2^level x 2^level cells of a grid gets
 *   an HLOD of each level, built from the level below
 *   (@c assets::build_parent_hlod) and written the same way, which the
 *   cooked world lists as its @c hlod_nodes; an engine's or a plugin's
 *   world is checked and copied as it is;
 * - every **baked reflection probe capture** (@c .probe.ktx2,
 *   assets/reflection_capture.hpp) as @c cooked/<guid>.probe.ktx2: its
 *   bytes as they are, checked as they are read;
 * - every **baked lightmap** (@c .lightmap.ktx2, assets/lightmap.hpp) as
 *   @c cooked/<guid>.lightmap.ktx2: its bytes as they are, checked as they
 *   are read;
 * - an asset manifest, @c asset_manifest.json, listing every asset by GUID
 *   with its source path, importer, settings and cooked file
 *   (assets/asset_database.hpp), which the engine's asset database reads in
 *   place of meta files, so a reference by path or by GUID reaches the
 *   cooked file.
 * Only files an importer claims are content; anything else under the
 * source root (a glTF's .bin buffers, notes) is left out.
 *
 * **The engine's content** (assets/engine_content.hpp) is cooked with the
 * game's, but only what the game uses: an engine asset is kept when a
 * scene, prefab, UI document, script, shader or model of the game names
 * it, by its @c engine:/<path> or by its GUID; when a game script makes a
 * UI label, which may draw with the default font (@ref default_font_path);
 * when the cook is asked for it by name (@ref cook_options::engine_assets,
 * for what a native game module loads); or when an engine asset kept
 * already names it. A kept texture or model is cooked as the game's are;
 * any other kept asset is copied to @c engine/<path> under the output,
 * where the VFS reads @c engine:/<path> from the game's content root, so a
 * cooked build needs no engine content directory of its own. The manifest lists the kept
 * engine assets under their @c engine:/ paths and GUIDs. Nothing is
 * deleted from the output, so cook into a fresh directory to drop what an
 * earlier cook wrote.
 *
 * **A plugin's content** (cmake/plugins.cmake, @ref cook_options::plugin_roots)
 * is cooked with the game's, all of it, since a plugin's native code loads
 * what it needs by path: its textures and models cooked as the game's are,
 * any other asset copied to @c <name>/<path> under the output, where the VFS
 * reads @c <name>:/<path> from the game's content root. A game asset at
 * @c <name>/<path> overrides the plugin's, as one at @c engine/<path> does
 * the engine's. The manifest lists the plugin's assets under their
 * @c <name>:/ paths and GUIDs; the plugin's meta files ship with it and are
 * never written.
 *
 * Settings the cook does not apply yet are warned about and the asset is
 * cooked without them: a texture @c compression other than @c "none"
 * (Basis Universal / ASTC / BC encoding is a later step), and a model
 * @c scale other than 1. Shader variants, quantised vertex formats and font
 * atlases are later steps too; their assets are copied as they are.
 *
 * @ref cook_project can pack the cooked content root into one archive
 * (core/vfs/archive.hpp), which the engine mounts in place of a directory.
 * It writes a release manifest beside its output (@c release_manifest.json,
 * assets/release_manifest.hpp): the project's @c content_version and every
 * file of each chunk's content root with its size and SHA-256, the record a
 * content patch is cooked against.
 *
 * **Determinism.** The same sources and metas cooked by the same build of
 * the tool on the same operating system give the same bytes, wherever the
 * project and the output lie: nothing written depends on an absolute path,
 * the time or the machine; the manifest's records and an archive's entries
 * are in path order; the processors iterate no unordered container into
 * their output and run on the calling thread (the UV unwrapper without its
 * task scheduler); a GUID the cook makes is made from names (an HLOD's);
 * and the Ogg encoders write a fixed stream serial. A source without a meta
 * gets a random GUID, so a build machine cooks with
 * @ref cook_options::frozen, which fails there instead. The unit tests,
 * @c scripts/check.sh and CI cook @c tests/fixtures/cook_determinism twice
 * from two paths and compare every file (@c scripts/compare_cook.py).
 *
 * Across operating systems the processors compute in IEEE single and
 * double precision with no fused multiply-add (the assets module and the
 * libraries the cook runs build with @c -ffp-contract=off; MSVC does not
 * contract), so arithmetic alone rounds the same everywhere. What can still
 * differ is a function the platform's C library computes, which each may
 * round differently in the last place; CI's @c cook-across-systems job
 * lists the files that differ without failing. Those processors are:
 * - **audio** (assets/audio_encode.hpp): the resampler's windowed sinc
 *   (@c std::sin) and libvorbis' and libopus' transforms and psychoacoustic
 *   models (@c sin, @c cos, @c exp, @c log), so an encoded clip may differ,
 *   and so may a **viseme track** (assets/viseme_track.hpp), whose speech
 *   detection measures levels with @c std::log10 and reads an Ogg source
 *   through libvorbis or libopus;
 * - **lightmap UVs** (assets/lightmap_uv.hpp): xatlas measures chart angles
 *   with @c acosf, @c atan2f, @c sinf and @c cosf, so a model whose meta
 *   sets @c lightmap may be charted and packed differently;
 * - a world cell's **HLOD**: its textures' sRGB conversions are
 *   @c std::pow, and its UVs are xatlas', as a lightmap's are;
 * - a **fracture**'s pieces, whose faces' corners are ordered by
 *   @c std::atan2, which can swap two corners at almost the same angle.
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/content_chunks.hpp>
#include <assets/release_manifest.hpp>

namespace assets
{
    class derived_data_cache;

    /**
     * @brief A unit of a cook another machine can make (@ref cook_distributor):
     *        an asset of the game's content a processor turns into its cooked
     *        bytes (a texture, a model, a fracture, an encoded clip), which go
     *        into the derived data cache under the key the cook takes them by.
     */
    struct remote_cook_unit
    {
        /** @brief The asset's record: its path, importer, GUID and settings. */
        asset_record record;
        /**
         * @brief The files it is made from, each by its path relative to the
         *        content root and the file here: the source and, for a model,
         *        the buffers and images it reads.
         */
        std::vector<std::pair<std::string, std::filesystem::path>> files;
    };

    /**
     * @brief Hands a cook's remote units to other machines (alpha_cook's
     *        client of a build coordinator, assets/build_coordinator.hpp).
     */
    class cook_distributor
    {
    public:
        virtual ~cook_distributor() = default;

        /**
         * @brief Returns once every unit of @p units is made into the derived
         *        data cache, or given up on: by other machines, or here, by
         *        calling @p cook_here with a unit's index (@ref cook_into_cache
         *        over the cook's own content). The cook then cooks every asset
         *        as it would without one, so a unit given up on or made from
         *        other bytes costs time, never the output.
         */
        virtual void distribute(const std::vector<remote_cook_unit>& units,
                                const std::function<void(std::size_t)>& cook_here) = 0;
    };

    /** @brief What @ref cook_content did. */
    struct cook_report
    {
        std::size_t textures{0};
        std::size_t models{0};
        /** @brief Audio assets encoded to the format their meta names. */
        std::size_t audio{0};
        std::size_t string_tables{0};
        /** @brief Baked navigation meshes checked and shipped, with the engine's physics. */
        std::size_t navmeshes{0};
        /** @brief Baked navigation volumes checked and shipped, with the engine's physics. */
        std::size_t nav_volumes{0};
        /** @brief Fracture assets cut into their pieces (@c cooked/<guid>.afrac). */
        std::size_t fractures{0};
        /** @brief IES light profiles baked into their tables (@c cooked/<guid>.aies). */
        std::size_t ies_profiles{0};
        /** @brief Motion databases built from their models (@c cooked/<guid>.amdb, assets/motion_database.hpp). */
        std::size_t motion_databases{0};
        /** @brief Animation textures baked (assets/animation_texture.hpp). */
        std::size_t animation_textures{0};
        /** @brief Baked reflection probe captures checked and shipped. */
        std::size_t reflection_captures{0};
        /**
         * @brief The worlds' HLODs (assets/hlod_build.hpp), each a cooked model
         *        and a scene: those of their cells and those of the coarser
         *        levels' nodes (@c world_streaming_settings::hlod_levels).
         */
        std::size_t hlods{0};
        /**
         * @brief Of @ref hlods, those whose files came from
         *        @ref cook_options::cache unbuilt: a cell's whose scene and
         *        every file its build read were as a cook before found them,
         *        and a node's whose children's files were.
         */
        std::size_t hlods_reused{0};
        /** @brief Baked lightmaps checked and shipped. */
        std::size_t lightmaps{0};
        /** @brief Baked irradiance volumes checked and shipped. */
        std::size_t irradiance_volumes{0};
        /** @brief Viseme tracks made for dialogue lines' audio from their transcripts (assets/viseme_track.hpp). */
        std::size_t viseme_tracks{0};
        std::size_t copied{0};
        /** @brief Assets whose cooked bytes came from @ref cook_options::cache. */
        std::size_t cache_hits{0};
        /** @brief Assets cooked because @ref cook_options::cache did not hold them (then stored there). */
        std::size_t cache_misses{0};
        /** @brief The engine's assets the cook kept (counted in the counts above too), in path order. */
        std::vector<std::string> engine_assets;
        /** @brief The plugins' assets the cook kept (counted in the counts above too), in path order. */
        std::vector<std::string> plugin_assets;
        /** @brief Source paths that could not be cooked, each with its reason logged. */
        std::vector<std::string> failed;
        /** @brief The models' meshes the cook generated lightmap UVs for, a part of their models' work. */
        std::size_t lightmapped_meshes{0};

        /** @brief Whether every asset was cooked. */
        bool ok() const noexcept
        {
            return failed.empty();
        }
    };

    /** @brief The content directory of a plugin, cooked with the game's (see the file comment). */
    struct cook_plugin_root
    {
        /** @brief The plugin's name, the prefix its assets are read under. */
        std::string name;

        /** @brief The plugin's content directory. */
        std::filesystem::path root;
    };

    /** @brief How @ref cook_content and @ref cook_project cook. */
    struct cook_options
    {
        /**
         * @brief Pack the cooked content into @c <output>/content.apak, an
         *        archive the engine mounts (core/vfs/archive.hpp), instead of
         *        leaving it as the directory @c <output>/content; the
         *        project file's @c content_root then names the archive.
         *        @ref cook_project only.
         */
        bool archive{false};

        /**
         * @brief The engine's content directory (assets/engine_content.hpp),
         *        whose assets the game uses are cooked with it; none when
         *        empty. Its missing meta files are written, as the content
         *        root's are.
         */
        std::filesystem::path engine_root;

        /**
         * @brief Engine assets to keep though the game's content does not
         *        name them, by @c engine:/<path>: what a native game module
         *        loads. One the engine's content does not hold fails the
         *        cook.
         */
        std::vector<std::string> engine_assets;

        /**
         * @brief The plugins whose content is cooked with the game's, each
         *        whole. @ref cook_project adds those the project's
         *        @c plugin_content names (app/project.hpp).
         */
        std::vector<cook_plugin_root> plugin_roots;

        /**
         * @brief Cook from the meta files as they are: where a source has no
         *        meta, or a meta would be written or rewritten (a stale
         *        @c source_hash, a GUID two assets share, no importer) or does
         *        not read as one, the cook writes nothing, fails and names
         *        each such file (assets/asset_database.hpp, @c set_frozen).
         *        What a build machine cooks with, so a missing meta never
         *        gets a GUID made up on it.
         */
        bool frozen{false};

        /**
         * @brief The release a content patch is cooked against
         *        (assets/release_manifest.hpp), read from its
         *        @c release_manifest.json; none for an ordinary cook.
         *        @ref cook_project then also writes, beside the cooked
         *        content, a patch archive for each chunk (its manifest alone
         *        for a chunk whose files are as released), and fails when the project names no
         *        @c content_version, the release names none, or they are
         *        the same.
         */
        std::optional<release_manifest> patch_against;

        /**
         * @brief The derived data cache (assets/derived_data_cache.hpp) the
         *        processors' output is taken from and stored in, keyed by
         *        everything it is made from; none when null, and every asset
         *        is cooked. Worlds and their HLODs are cooked every time.
         */
        derived_data_cache* cache{nullptr};

        /**
         * @brief What hands the remote units (@ref remote_cook_unit) to other
         *        machines before the cook, with @ref cache, which their output
         *        reaches it through; none cooks everything here.
         */
        cook_distributor* distributor{nullptr};

        /**
         * @brief How many assets are cooked at once, each a unit of its own on
         *        a thread of the cook's: the hardware's threads when 0, one at
         *        a time when 1 (or in a build without threads). A world waits
         *        for every other asset and the worlds cook one after another.
         *        The output and the report are the same whatever the number;
         *        only the log lines of units running at once interleave.
         */
        unsigned int jobs{0};

        /**
         * @brief The project's content chunks besides the base one
         *        (assets/content_chunks.hpp): each asset is cooked into its
         *        chunk's content root beside the output root, with a manifest
         *        of its own, and a reference into a chunk its asset's chunk
         *        does not require fails the cook. None cooks every asset into
         *        the output root. @ref cook_project reads them from the
         *        project's @c chunks.
         */
        std::vector<content_chunk> chunks;
    };

    /**
     * @brief Cooks the content under @p source_root, with the engine assets
     *        it uses from @ref cook_options::engine_root, into
     *        @p output_root (see the file comment), creating it as needed.
     *
     * An asset that fails (an image that does not decode, a glTF that does
     * not import) is logged and listed in @ref cook_report::failed; the rest
     * still cook, and the manifest lists the failed asset with no cooked
     * file. Reads files directly from disk, not through the VFS mounts.
     */
    cook_report cook_content(const std::filesystem::path& source_root,
                             const std::filesystem::path& output_root,
                             const cook_options& options = {});

    /**
     * @brief Cooks the project whose file is @p project (a @c project.json,
     *        or the directory holding one) into @p output_directory: its
     *        content root into @c <output>/content and a copy of the project
     *        file, @c <output>/project.json, whose @c content_root is
     *        @c "content", so @c AlphaEngine @c --project @c <output> runs the
     *        cooked build. With @ref cook_options::archive the content is
     *        packed into @c <output>/content.apak and the directory removed,
     *        and @c content_root names the archive.
     *
     * Reads the project's @c content_root (relative to the project file,
     * @c "content" by default) and @c plugin_content (app/project.hpp),
     * whose plugins' content it cooks with the game's (relative paths taken
     * from the project file's directory, too) and which the written project
     * leaves out; every other key is copied as it is.
     * False, with the reason logged, when the project cannot be read or an
     * asset failed to cook; @p report, when given, receives what the cook
     * did.
     */
    bool cook_project(const std::filesystem::path& project,
                      const std::filesystem::path& output_directory,
                      cook_report* report = nullptr,
                      const cook_options& options = {});

    /**
     * @brief Makes the cooked bytes of the remote unit @p record, its files
     *        under @p content_root at their paths, into @p cache under the key
     *        @ref cook_content takes them by, as a worker does; true when
     *        @p cache holds them, false, with @p error set, when it does not
     *        cook or is no remote unit.
     */
    bool cook_into_cache(const std::filesystem::path& content_root,
                         const asset_record& record,
                         derived_data_cache& cache,
                         std::string* error = nullptr);

    /**
     * @brief What a machine that cooks another's remote units has to share
     *        with it to make the same bytes: the engine's version, the
     *        operating system, the engine's features, the compiler and
     *        the build configuration the tool was built in.
     */
    std::string cook_identity();
} // namespace assets
