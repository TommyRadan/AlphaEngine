// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file release_manifest.hpp
 * @brief What a cook released: its content version and every file of each
 *        chunk with its size and SHA-256, which a patch is cooked against.
 *
 * @ref cook_project writes it beside its output as
 * @c release_manifest.json:
 * @code
 * {
 *   "format": "alphaengine.release",
 *   "version": 1,
 *   "content_version": "1.2.0",
 *   "chunks": {
 *     "base": {"scenes/main.scene.json": {"size": 912, "sha256": "4f0c..."}, ...},
 *     "bonus": {...}
 *   }
 * }
 * @endcode
 * A chunk's files are those of its content root (@ref chunk_root, the base
 * chunk's the content root itself), by their path in it, the same whether
 * the cook leaves them loose or packs them into an archive. The same
 * sources cooked by the same tool build give the same manifest
 * (assets/cook.hpp).
 *
 * A **content patch** is cooked against a release manifest
 * (@c alpha_cook --patch-against, @c cook_options::patch_against): for each
 * chunk it is one archive, @ref patch_archive_name, holding the files added
 * or changed since and the chunk's asset manifest whole, which names the new
 * @c content_version, so a chunk whose files are as released is patched by
 * its manifest alone and every chunk moves to the new version; it lists the
 * files removed since as removed paths
 * (core/vfs/archive.hpp), so mounted above the release it patches it reads
 * as the new release. Its asset manifest carries a @c patch object naming
 * the content version it makes and the one it applies to
 * (@ref content_patch_info). The cook writes the new release's manifest as
 * well, which the next patch is cooked against, so patches chain.
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include <core/export.hpp>

namespace assets
{
    /** @brief The file name of a release manifest, @c "release_manifest.json". */
    inline constexpr std::string_view release_manifest_file_name = "release_manifest.json";

    /** @brief One released file: its size in bytes and its SHA-256 as 64 lowercase hex digits. */
    struct release_entry
    {
        std::uint64_t size{0};
        std::string sha256;

        bool operator==(const release_entry&) const = default;
    };

    /** @brief A release: its content version and each chunk's files, by path. */
    struct release_manifest
    {
        /** @brief The project's @c content_version; empty when it names none. */
        std::string content_version;

        /** @brief Each chunk's files by path, the base chunk under @c "base". */
        std::map<std::string, std::map<std::string, release_entry>> chunks;

        bool operator==(const release_manifest&) const = default;
    };

    /** @brief What a content patch says of itself, in its asset manifest's @c patch object. */
    struct content_patch_info
    {
        /** @brief The content version the patch makes. */
        std::string content_version;
        /** @brief The content version it applies to. */
        std::string base_version;
        /** @brief The chunk it patches, @c "base" for the base content. */
        std::string chunk;

        bool operator==(const content_patch_info&) const = default;
    };

    /** @brief The key of an asset manifest's @c patch object, @c "patch". */
    inline constexpr std::string_view content_patch_key = "patch";

    /**
     * @brief The file name of @p chunk's patch to @p version beside the
     *        content root: @c content.patch.<version>.apak for the base,
     *        @c content.<chunk>.patch.<version>.apak for another chunk.
     */
    ALPHA_API std::string patch_archive_name(std::string_view chunk, std::string_view version);

    /**
     * @brief The @c patch object of an asset manifest's JSON text;
     *        std::nullopt when it has none or it is malformed.
     */
    ALPHA_API std::optional<content_patch_info> read_content_patch_info(std::string_view asset_manifest_text);

    /**
     * @brief Whether @p version may be a project's @c content_version: one
     *        to 64 characters of letters, digits, @c . , @c _ and @c -, so
     *        it can stand in a file name.
     */
    ALPHA_API bool valid_content_version(std::string_view version) noexcept;

    /**
     * @brief Every regular file under @p root, by its path relative to it
     *        with @c / separators, with its size and SHA-256; std::nullopt
     *        when a file cannot be read.
     */
    ALPHA_API std::optional<std::map<std::string, release_entry>> release_entries_of(const std::filesystem::path& root);

    /** @brief @p manifest as the JSON text of a release manifest, its keys in order. */
    ALPHA_API std::string to_json_text(const release_manifest& manifest);

    /**
     * @brief Reads a release manifest's JSON text; std::nullopt, with
     *        @p error set, when it is not one.
     */
    ALPHA_API std::optional<release_manifest> parse_release_manifest(std::string_view text, std::string& error);
} // namespace assets
