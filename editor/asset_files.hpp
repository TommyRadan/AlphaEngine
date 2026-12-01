// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file asset_files.hpp
 * @brief What the asset browser does to the files under the content root:
 *        list a folder, create one, import a file, and rename or move an
 *        asset with its meta, so it keeps its GUID.
 *
 * Every path but an import's source is relative to the database's root,
 * with @c / separators, as the asset database names assets. Each
 * operation rescans the database when it has changed a file, so a scene
 * saved afterwards names the asset by its GUID at its new place, and a
 * scene saved before resolves it there by GUID too.
 *
 * Device-free and ImGui-free: the unit tests run every operation on a
 * database over a temporary directory.
 */

#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace assets
{
    struct asset_database;
} // namespace assets

namespace editor
{
    /** @brief One entry of a folder, as @ref list_folder returns it. */
    struct folder_entry
    {
        /** @brief The entry's path from the root. */
        std::string path;
        /** @brief Its file name. */
        std::string name;
        bool is_folder{false};
        /** @brief The importer the database knows the file by; empty for a folder or a file it does not know. */
        std::string importer;
    };

    /**
     * @brief The folders, then the files, directly under @p folder, each
     *        group by name; meta files are left out. Empty when @p folder
     *        is not a folder under the root.
     */
    std::vector<folder_entry> list_folder(const assets::asset_database& database, const std::string& folder);

    /**
     * @brief Creates the folder @p path (and any missing parent); false,
     *        with the reason in @p error, when it exists or cannot be made.
     */
    bool create_folder(const assets::asset_database& database, const std::string& path, std::string& error);

    /**
     * @brief Copies the file @p source (any path) into @p folder under its
     *        own name and rescans, which gives it a meta and a GUID; false,
     *        with the reason in @p error, when it cannot be read or a file of
     *        that name is there.
     * @param imported Set to the new asset's path on success.
     */
    bool import_file(assets::asset_database& database,
                     const std::filesystem::path& source,
                     const std::string& folder,
                     std::string& imported,
                     std::string& error);

    /**
     * @brief Renames or moves the file or folder @p from to @p to, with the
     *        meta of every asset it holds, and rescans: every asset keeps its
     *        GUID. False, with the reason in @p error, when @p from is not
     *        there, @p to is, or either is outside the root.
     */
    bool
    move_asset(assets::asset_database& database, const std::string& from, const std::string& to, std::string& error);
} // namespace editor
