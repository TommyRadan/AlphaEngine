// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <editor/asset_files.hpp>

#include <algorithm>
#include <system_error>

#include <assets/asset_database.hpp>
#include <core/os/os.hpp>

namespace editor
{
    namespace
    {
        // @p relative under @p database's root, or empty when it is absolute
        // or climbs out of it.
        std::filesystem::path under_root(const assets::asset_database& database, const std::string& relative)
        {
            const std::filesystem::path path = core::os::utf8_path(relative).lexically_normal();
            if (path.is_absolute() || path.has_root_name())
            {
                return {};
            }
            for (const std::filesystem::path& part : path)
            {
                if (part == "..")
                {
                    return {};
                }
            }
            return database.root() / path;
        }

        // @p path relative to the root, with / separators.
        std::string relative_to_root(const assets::asset_database& database, const std::filesystem::path& path)
        {
            return core::os::generic_path_to_utf8(path.lexically_relative(database.root()));
        }

        bool is_meta(const std::filesystem::path& path)
        {
            return path.extension() == ".meta";
        }
    } // namespace

    std::vector<folder_entry> list_folder(const assets::asset_database& database, const std::string& folder)
    {
        std::vector<folder_entry> entries;
        const std::filesystem::path directory = folder.empty() ? database.root() : under_root(database, folder);
        std::error_code error;
        if (directory.empty() || !std::filesystem::is_directory(directory, error))
        {
            return entries;
        }
        for (const std::filesystem::directory_entry& item : std::filesystem::directory_iterator{directory, error})
        {
            if (is_meta(item.path()))
            {
                continue;
            }
            folder_entry entry;
            entry.path = relative_to_root(database, item.path());
            entry.name = core::os::path_to_utf8(item.path().filename());
            entry.is_folder = item.is_directory(error);
            if (!entry.is_folder)
            {
                if (const assets::asset_record* record = database.find(entry.path); record != nullptr)
                {
                    entry.importer = record->importer;
                }
            }
            entries.push_back(std::move(entry));
        }
        std::sort(entries.begin(),
                  entries.end(),
                  [](const folder_entry& a, const folder_entry& b)
                  { return a.is_folder != b.is_folder ? a.is_folder : a.name < b.name; });
        return entries;
    }

    bool create_folder(const assets::asset_database& database, const std::string& path, std::string& error)
    {
        const std::filesystem::path directory = under_root(database, path);
        std::error_code failure;
        if (directory.empty() || path.empty())
        {
            error = "'" + path + "' is not a path under the content root";
            return false;
        }
        if (std::filesystem::exists(directory, failure))
        {
            error = "'" + path + "' already exists";
            return false;
        }
        if (!std::filesystem::create_directories(directory, failure))
        {
            error = "cannot create '" + path + "': " + failure.message();
            return false;
        }
        return true;
    }

    bool import_file(assets::asset_database& database,
                     const std::filesystem::path& source,
                     const std::string& folder,
                     std::string& imported,
                     std::string& error)
    {
        std::error_code failure;
        if (!std::filesystem::is_regular_file(source, failure))
        {
            error = "'" + core::os::path_to_utf8(source) + "' is not a file";
            return false;
        }
        const std::filesystem::path directory = folder.empty() ? database.root() : under_root(database, folder);
        if (directory.empty() || !std::filesystem::is_directory(directory, failure))
        {
            error = "'" + folder + "' is not a folder under the content root";
            return false;
        }
        const std::filesystem::path target = directory / source.filename();
        if (std::filesystem::exists(target, failure))
        {
            error = "'" + relative_to_root(database, target) + "' already exists";
            return false;
        }
        if (!std::filesystem::copy_file(source, target, failure))
        {
            error = "cannot copy '" + core::os::path_to_utf8(source) + "': " + failure.message();
            return false;
        }
        database.scan();
        imported = relative_to_root(database, target);
        return true;
    }

    bool
    move_asset(assets::asset_database& database, const std::string& from, const std::string& to, std::string& error)
    {
        const std::filesystem::path source = under_root(database, from);
        const std::filesystem::path target = under_root(database, to);
        if (source.empty() || target.empty() || from.empty() || to.empty())
        {
            error = "both paths must be under the content root";
            return false;
        }
        std::error_code failure;
        if (!std::filesystem::exists(source, failure))
        {
            error = "'" + from + "' does not exist";
            return false;
        }
        if (std::filesystem::exists(target, failure))
        {
            error = "'" + to + "' already exists";
            return false;
        }
        std::filesystem::create_directories(target.parent_path(), failure);
        std::filesystem::rename(source, target, failure);
        if (failure)
        {
            error = "cannot move '" + from + "': " + failure.message();
            return false;
        }
        // A folder carries its assets' metas inside it; a file's sits beside it.
        const std::filesystem::path source_meta = assets::meta_path_for(source);
        if (std::filesystem::is_regular_file(source_meta, failure))
        {
            std::filesystem::rename(source_meta, assets::meta_path_for(target), failure);
        }
        database.scan();
        return true;
    }
} // namespace editor
