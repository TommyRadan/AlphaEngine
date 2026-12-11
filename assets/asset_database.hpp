// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file asset_database.hpp
 * @brief The asset database: a stable GUID for every asset under a
 *        project's content root, kept in a @c .meta sidecar beside it, and
 *        the GUID <-> path map that lets a reference survive a rename.
 *
 * **Meta files.** Every asset file @c <name> has a sidecar @c <name>.meta,
 * a JSON object:
 * @code
 * {
 *     "format": "alphaengine.meta",
 *     "version": 1,
 *     "guid": "3f2b6c0e9d8a47f1b2c3d4e5f6a7b8c9",
 *     "importer": "texture",
 *     "settings": {"color_space": "srgb", "mipmaps": true, "compression": "none"},
 *     "source_hash": "9ae16a3b2f90404f"
 * }
 * @endcode
 * @c guid is the asset's identity. @c importer names how the asset is
 * imported, chosen from the file's extension when the meta is made (see
 * @ref importer_for); @c settings are that importer's import settings,
 * starting at its defaults (@ref default_import_settings) and edited by
 * hand: a texture's colour space, mip generation and compression, a
 * model's scale, an audio asset's cooked format. They are carried as data for the cook step, which turns
 * a source asset into its runtime form; loading a source asset directly
 * does not read them. @c source_hash is the 64-bit FNV-1a digest of the
 * asset file's bytes, as 16 lowercase hex digits, which is what tells a
 * moved file from a new one (below). An optional @c labels array of
 * strings tags the asset for a project's content chunks
 * (assets/content_chunks.hpp). A key the format does not list is kept when
 * the meta is rewritten.
 *
 * **Scanning.** @ref asset_database::scan walks the content root (hidden
 * entries, whose name starts with a dot, are skipped) and, for every file
 * whose extension an importer claims:
 * - with a meta beside it, takes the GUID from the meta, refreshing its
 *   @c source_hash when the file changed;
 * - with a meta whose GUID another asset already holds — a file copied
 *   together with its meta — gives the later one in path order a new GUID
 *   (@ref scan_report::reassigned);
 * - without a meta, looks for an orphaned meta (a meta whose asset file is
 *   gone) with the same @c source_hash and importer: when exactly one
 *   matches, the file was moved or renamed without its meta, so the meta
 *   moves beside it and the GUID is kept (@ref scan_report::moved);
 *   otherwise a new meta with a new GUID and the importer's default
 *   settings is written (@ref scan_report::created).
 * A meta left orphaned after that is reported (@ref scan_report::orphaned)
 * and left on disk: it may belong to a file that is about to come back, and
 * deleting it would lose its GUID. A file moved together with its meta
 * needs none of this: the GUID travels in the meta.
 *
 * A database made read-only (a shipped build, whose content root may not
 * be writable) writes nothing: it takes every GUID from the metas on disk,
 * applies a detected move in memory only, and leaves a file without a meta
 * out of the map, since any GUID it made up would not survive the run.
 *
 * **Cooked content.** A content root the cook step wrote (see
 * assets/cook.hpp) holds an asset manifest, @c asset_manifest.json, in
 * place of the meta files: one entry per asset with its GUID, its source
 * path, importer and settings, and the cooked file that stands in for the
 * source (@ref asset_record::cooked), if any. A scan of a root with a
 * manifest reads the manifest alone and writes nothing; the source files it
 * names need not exist there, which is the point of cooking them.
 * @code
 * {
 *     "format": "alphaengine.asset_manifest",
 *     "version": 1,
 *     "assets": [
 *         {"guid": "3f2b...", "path": "textures/brick.png", "importer": "texture",
 *          "settings": {...}, "cooked": "cooked/3f2b....ktx2"}
 *     ]
 * }
 * @endcode
 *
 * **Former paths.** A database remembers, for the rest of its life, the
 * paths its assets had at earlier scans: when an asset turns up at a new
 * path with the GUID it had elsewhere, @ref asset_database::guid_of still
 * answers that GUID for the old path, unless an asset now stands there.
 * So a reference made before the rename (a live component holding the old
 * path, say) is saved with the asset's GUID, and a load finds the asset
 * where it is now.
 *
 * **Several roots.** Besides the content root, a database scans the
 * directories @ref asset_database::add_root adds, each under a mount
 * prefix: the engine's built-in content, whose assets are listed as
 * @c engine:/<path>, the path the VFS reads them by (core/vfs/vfs.hpp).
 * GUIDs are unique across the roots: the added roots are scanned first,
 * so a meta under the content root that repeats an added root's GUID is
 * the copy that gets a new one. An orphaned meta only ever moves within
 * its own root. A cooked content root's manifest lists the added roots'
 * assets the cook kept (see assets/cook.hpp), so a database over cooked
 * content does not scan the added roots.
 *
 * Paths are relative to their root, with @c / separators — the paths the
 * VFS reads through the content-root mount, behind the root's prefix for an
 * added root — and compared exactly. Main-thread-only.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/export.hpp>
#include <core/guid.hpp>

namespace core
{
    struct vfs_mount;
} // namespace core

namespace assets
{
    /**
     * @brief The importer that claims a file by its name, or an empty string
     *        for a file that is not an asset (a meta file, a glTF's binary
     *        buffer, anything with an extension no importer takes).
     *
     * By extension, ignoring case: @c texture (.png .jpg .jpeg .tga .bmp
     * .ktx2), @c model (.gltf .glb), @c scene (.scene.json), @c prefab
     * (.prefab.json), @c ui (.ui.json, a UI document), @c ui_style
     * (.uistyle, a UI stylesheet, rendering_engine/ui/stylesheet.hpp),
     * @c icon_atlas (.icons.json, the icons rich text draws,
     * assets/icon_atlas.hpp), @c strings
     * (.strings.json, a string table, assets/string_table.hpp),
     * @c physics_material (.physmat.json, assets/physics_material.hpp),
     * @c ragdoll (.ragdoll.json, assets/ragdoll.hpp),
     * @c particle_effect (.particles.json, assets/particle_effect.hpp),
     * @c groom (.groom.json, strands grown over a scalp, assets/strands.hpp),
     * @c behavior_tree (.btree.json, assets/behavior_tree.hpp),
     * @c env_query (.envquery.json, assets/env_query.hpp),
     * @c motion_database (.motiondb.json, assets/motion_database.hpp),
     * @c sound (.sound.json, a sound container, assets/sound_container.hpp),
     * @c music (.music.json, interactive music, assets/music.hpp),
     * @c dialogue (.dialogue.json, spoken lines, assets/dialogue.hpp),
     * @c audio_graph (.audiograph.json, a procedural sound, assets/audio_graph.hpp),
     * @c face (.face.json, a face's expressions, assets/face_asset.hpp),
     * @c visemes (.visemes.json, a spoken line's viseme track,
     * assets/viseme_track.hpp),
     * @c state_tree (.statetree.json, assets/state_tree.hpp),
     * @c animation_graph (.animgraph.json,
     * runtime/animation/animation_graph.hpp), @c rig_graph (.rig.json,
     * runtime/animation/rig_graph.hpp), @c world (.world.json, a
     * streamed world's layout, assets/world_layout.hpp), @c material_graph
     * (.matgraph.json, in lower case alone, assets/material_graph.hpp),
     * @c script (.lua),
     * @c audio (.wav .ogg .opus .mp3 .flac), @c audio_bank (.bank .bnk
     * .wem, an audio middleware's banks and media, runtime/audio_middleware.hpp,
     * which the cook copies), @c font (.ttf .otf), @c shader
     * (.hlsl .hlsli), @c navmesh (.navmesh, a baked navigation mesh,
     * assets/navmesh_data.hpp), @c reflection_capture (.probe.ktx2, a
     * reflection probe's baked capture, assets/reflection_capture.hpp),
     * @c lightmap (.lightmap.ktx2, a baked lightmap, assets/lightmap.hpp),
     * @c heightmap (.heightmap.png .r16, a terrain's heightmap),
     * @c splatmap (.splatmap.png, a terrain's splat map, assets/terrain.hpp),
     * @c scatter_mask (.mask.png, a placement rule's mask), @c scatter
     * (.scatter, baked placements, assets/scatter.hpp), @c foliage_layer
     * (.foliage.json, a foliage layer's description, assets/foliage_layer.hpp),
     * @c foliage (.foliage, a foliage layer's plants, assets/foliage.hpp)
     * and @c volume (.nvdb, NanoVDB grids, assets/volume_grid.hpp);
     * no @c texture claims any of the reflection capture, lightmap, heightmap,
     * splat map or mask.
     */
    ALPHA_API std::string importer_for(std::string_view file_name);

    /**
     * @brief The import settings a new meta starts with for @p importer: a
     *        texture's @c color_space (@c "srgb"), @c mipmaps (true) and
     *        @c compression (@c "none"); a model's @c scale (1); an audio
     *        asset's @c format (@c "source", copied as it is; see
     *        assets/cook.hpp), to which a meta may add @c "ambisonic": true
     *        for a first-order ambisonic field of four channels, which the
     *        mixer keeps whole (@c core::audio_clip_settings); an empty
     *        object for the rest.
     */
    ALPHA_API nlohmann::json default_import_settings(std::string_view importer);

    /** @brief One asset the database knows. */
    struct asset_record
    {
        core::guid guid;
        /**
         * @brief Relative to the content root, with @c / separators; an
         *        added root's asset with its root's prefix in front
         *        (@c engine:/fonts/a.ttf).
         */
        std::string path;
        std::string importer;
        nlohmann::json settings = nlohmann::json::object();
        /**
         * @brief In cooked content, the file that stands in for the source
         *        (relative to the content root, @c / separators); empty when
         *        the source itself is what loads.
         */
        std::string cooked;
        /**
         * @brief The labels its meta's @c "labels" holds (strings), which a
         *        project's content chunks may claim assets by
         *        (assets/content_chunks.hpp); none in cooked content.
         */
        std::vector<std::string> labels;
    };

    /** @brief The name of the asset manifest at the root of cooked content. */
    inline constexpr std::string_view asset_manifest_name = "asset_manifest.json";

    /**
     * @brief Writes @p records as an asset manifest (see the file comment)
     *        to @p path, creating the directory it goes in; false, with an
     *        error logged, when it cannot.
     */
    ALPHA_API bool write_asset_manifest(const std::filesystem::path& path, const std::vector<asset_record>& records);

    /** @brief What one @ref asset_database::scan found and did, each list in path order. */
    struct scan_report
    {
        /** @brief Assets given a new meta (and GUID). */
        std::vector<std::string> created;
        /** @brief Assets found by content where an orphaned meta's file was: its meta moved beside them. */
        std::vector<std::string> moved;
        /** @brief Assets whose meta repeated a GUID another asset holds, given a new one. */
        std::vector<std::string> reassigned;
        /** @brief Meta files (relative paths) whose asset file is gone, left on disk. */
        std::vector<std::string> orphaned;
        /**
         * @brief Meta files that are not valid meta documents. They are never
         *        overwritten, since that would lose the GUID they hold; the
         *        asset beside one stays out of the map until it is fixed or
         *        removed.
         */
        std::vector<std::string> invalid;
        /**
         * @brief With the database frozen (@ref asset_database::set_frozen),
         *        each asset whose meta a writable scan would write or
         *        rewrite, as @c "<path>: <why>": one with no meta, one whose
         *        meta's @c source_hash is not its file's, names no importer
         *        or holds another asset's GUID. Empty otherwise.
         */
        std::vector<std::string> stale;
    };

    /**
     * @brief The GUID <-> path map of the assets under one content root,
     *        built from their meta files by @ref scan.
     */
    struct ALPHA_API asset_database
    {
        /**
         * @brief A database over the directory @p root, empty until
         *        @ref scan; @p writable says whether a scan may write meta
         *        files (see the file comment).
         */
        explicit asset_database(std::filesystem::path root, bool writable = true);

        /**
         * @brief Adds the directory @p root, whose assets the next
         *        @ref scan lists under the mount prefix @p prefix
         *        (@c "engine": @c engine:/fonts/a.ttf), before the content
         *        root's. A scan writes meta files there only when
         *        @p writable.
         */
        void add_root(std::string prefix, std::filesystem::path root, bool writable = false);

        /**
         * @brief Names the mount the content root is in the VFS (the
         *        engine's, core/vfs/vfs.hpp): a scan that finds the asset
         *        manifest there reads it through the mount, so cooked content
         *        whose archive has no local file (one the web build fetches
         *        by range) is listed as a local one is. Without one, when it
         *        holds no manifest, or when a content patch's manifest
         *        replaces the root's (@ref set_manifest_source), the scan
         *        reads by path.
         */
        void set_root_mount(std::shared_ptr<const core::vfs_mount> mount) noexcept
        {
            m_root_mount = std::move(mount);
        }

        /**
         * @brief Freezes the database: a scan writes nothing on any root, as
         *        a read-only one, and lists in @ref scan_report::stale every
         *        meta a writable scan would write, hashing each asset's file
         *        to tell. A build that must not change its sources (a
         *        frozen cook) checks that list.
         */
        void set_frozen(bool frozen) noexcept
        {
            m_frozen = frozen;
        }

        /**
         * @brief The native file of the asset path @p path: under the added
         *        root its prefix names, or the content root for a path
         *        without one; @c std::nullopt for a prefix no added root has.
         */
        std::optional<std::filesystem::path> source_path(std::string_view path) const;

        /**
         * @brief Rebuilds the map from the files under the roots, creating,
         *        moving and refreshing meta files as the file comment
         *        describes (when writable), and returns what it did. A root
         *        that does not exist scans as empty. Problems writing a meta
         *        are logged and leave that asset out of the map.
         */
        scan_report scan();

        /**
         * @brief Adds the assets of the cooked content root @p root — a
         *        directory or an archive, a content chunk's
         *        (assets/content_chunks.hpp) — to a database of cooked
         *        content: its manifest's records join the content root's, an
         *        asset another root already lists kept as it was. Every later
         *        @ref scan reads them again. False, logged, when @p root holds
         *        no manifest or the database is not of cooked content.
         */
        bool merge_cooked(const std::filesystem::path& root);

        /**
         * @brief Reads the asset manifest of the cooked content root
         *        @p root — the content root or one @ref merge_cooked adds —
         *        from the archive @p patch instead: the top content patch
         *        mounted over it (assets/content_patches.hpp), whose manifest
         *        is the patched release's whole. Takes effect at the next
         *        @ref scan or @ref merge_cooked of @p root.
         */
        void set_manifest_source(const std::filesystem::path& root, const std::filesystem::path& patch);

        /** @brief The asset @p id names, or @c nullptr. */
        const asset_record* find(const core::guid& id) const;

        /** @brief The asset at @p path (relative, @c / separators), or @c nullptr. */
        const asset_record* find(std::string_view path) const;

        /** @brief The path of the asset @p id names, or @c std::nullopt. */
        std::optional<std::string> path_of(const core::guid& id) const;

        /**
         * @brief The GUID of the asset at @p path, or, when no asset is
         *        there, of the asset that stood there at an earlier scan and
         *        has moved since (see the file comment); @c std::nullopt
         *        when neither.
         */
        std::optional<core::guid> guid_of(std::string_view path) const;

        /**
         * @brief Replaces the import settings of the asset at @p path with
         *        @p settings, in its meta file and its record, keeping every
         *        other key of the meta. False, with the reason in @p error,
         *        when the database is read-only or cooked, the asset is in
         *        an added root that is read-only, the database does not know
         *        @p path, @p settings is not an object or the meta cannot be
         *        read or written.
         */
        bool set_import_settings(std::string_view path, const nlohmann::json& settings, std::string& error);

        /**
         * @brief The cooked file that stands in for the asset at @p path
         *        (see @ref asset_record::cooked), or @c std::nullopt when it
         *        has none or the database does not know @p path.
         */
        std::optional<std::string> cooked_path_of(std::string_view path) const;

        /**
         * @brief Whether the last @ref scan read an asset manifest: the root
         *        holds cooked content, as a directory or as an archive
         *        (core/vfs/archive.hpp) whose manifest the scan reads inside it.
         */
        bool cooked() const noexcept
        {
            return m_cooked;
        }

        /** @brief Every asset, in path order. */
        const std::vector<asset_record>& records() const noexcept
        {
            return m_records;
        }

        /** @brief The directory the database scans. */
        const std::filesystem::path& root() const noexcept
        {
            return m_root;
        }

        /** @brief Whether a scan may write meta files. */
        bool writable() const noexcept
        {
            return m_writable;
        }

    private:
        // Fills the map from the asset manifest at @p path; false when it cannot be read.
        bool read_manifest(const std::filesystem::path& path);
        // Fills the map from the asset manifest inside the archive @p archive.
        bool read_archived_manifest(const std::filesystem::path& archive);
        // Fills the map from the asset manifest in the root's mount.
        bool read_mounted_manifest();
        // The manifest of the cooked root @p root, a directory or an archive.
        bool read_cooked_root(const std::filesystem::path& root);
        // read_cooked_root of every root merge_cooked added.
        void read_merged();
        // Fills the map from the manifest @p text, named @p label in the log.
        bool parse_manifest(const std::string& text, const std::string& label);

        // A root add_root added.
        struct content_root
        {
            std::string prefix;
            std::filesystem::path root;
            bool writable{false};
        };

        std::filesystem::path m_root;
        std::shared_ptr<const core::vfs_mount> m_root_mount;
        bool m_writable;
        bool m_frozen{false};
        // The cooked roots merge_cooked added, which every scan reads again.
        std::vector<std::filesystem::path> m_merged;
        // The archive whose manifest stands in for a cooked root's own, by root: its top content patch.
        std::map<std::filesystem::path, std::filesystem::path> m_manifest_source;
        std::vector<content_root> m_extra_roots;
        bool m_cooked{false};
        std::vector<asset_record> m_records;
        std::unordered_map<core::guid, std::size_t> m_by_guid;
        std::unordered_map<std::string, std::size_t> m_by_path;
        // The paths assets had at earlier scans, with the GUID each held there.
        std::unordered_map<std::string, core::guid> m_former_paths;
    };

    /** @brief The file name of @p asset_path's meta: the path with @c ".meta" appended. */
    ALPHA_API std::filesystem::path meta_path_for(const std::filesystem::path& asset_path);

    /**
     * @brief The digest a meta's @c source_hash holds for @p bytes (FNV-1a
     *        64), as 16 lowercase hex digits.
     *
     * A carriage return right before a line feed is left out of the digest,
     * so a text asset that git checks out with CRLF line endings on one
     * machine and LF on another has one hash, and its committed meta does
     * not change from one checkout to the other.
     */
    ALPHA_API std::string source_hash_of(std::string_view bytes);
} // namespace assets
