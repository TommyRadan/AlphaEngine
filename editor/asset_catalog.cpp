// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <editor/asset_catalog.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <system_error>

#include <assets/asset_database.hpp>
#include <core/os/os.hpp>

namespace editor
{
    namespace
    {
        char lower(char c)
        {
            return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }

        bool contains_ignoring_case(std::string_view text, std::string_view part)
        {
            if (part.empty())
            {
                return true;
            }
            const auto found = std::search(text.begin(),
                                           text.end(),
                                           part.begin(),
                                           part.end(),
                                           [](char a, char b) { return lower(a) == lower(b); });
            return found != text.end();
        }

        // The file name of @p path, its part after the last '/'.
        std::string_view file_name(std::string_view path)
        {
            const std::size_t slash = path.rfind('/');
            return slash == std::string_view::npos ? path : path.substr(slash + 1);
        }

        void collect_folders(const assets::asset_database& database,
                             const std::string& folder,
                             std::vector<std::string>& folders)
        {
            for (const folder_entry& entry : list_folder(database, folder))
            {
                if (entry.is_folder)
                {
                    folders.push_back(entry.path);
                    collect_folders(database, entry.path, folders);
                }
            }
        }
    } // namespace

    asset_kind kind_of_importer(std::string_view importer) noexcept
    {
        static constexpr std::array<std::pair<std::string_view, asset_kind>, 9> kinds = {{
            {"texture", asset_kind::texture},
            {"model", asset_kind::model},
            {"scene", asset_kind::scene},
            {"prefab", asset_kind::prefab},
            {"ui", asset_kind::ui},
            {"script", asset_kind::script},
            {"audio", asset_kind::audio},
            {"font", asset_kind::font},
            {"shader", asset_kind::shader},
        }};
        for (const auto& [name, kind] : kinds)
        {
            if (importer == name)
            {
                return kind;
            }
        }
        return asset_kind::other;
    }

    asset_kind kind_of(const folder_entry& entry) noexcept
    {
        return entry.is_folder ? asset_kind::folder : kind_of_importer(entry.importer);
    }

    const char* kind_label(asset_kind kind) noexcept
    {
        switch (kind)
        {
        case asset_kind::folder:
            return "Folders";
        case asset_kind::texture:
            return "Textures";
        case asset_kind::model:
            return "Models";
        case asset_kind::scene:
            return "Scenes";
        case asset_kind::prefab:
            return "Prefabs";
        case asset_kind::ui:
            return "UI documents";
        case asset_kind::script:
            return "Scripts";
        case asset_kind::audio:
            return "Audio";
        case asset_kind::font:
            return "Fonts";
        case asset_kind::shader:
            return "Shaders";
        case asset_kind::other:
            return "Other files";
        }
        return "Other files";
    }

    bool matches(const folder_entry& entry, const asset_filter& filter)
    {
        if (!contains_ignoring_case(entry.name, filter.search))
        {
            return false;
        }
        return entry.is_folder || (filter.kinds & kind_bit(kind_of(entry))) != 0;
    }

    std::vector<folder_entry>
    filter_assets(const assets::asset_database& database, const std::string& folder, const asset_filter& filter)
    {
        std::vector<folder_entry> entries;
        if (filter.search.empty())
        {
            for (folder_entry& entry : list_folder(database, folder))
            {
                if (matches(entry, filter))
                {
                    entries.push_back(std::move(entry));
                }
            }
            return entries;
        }
        for (const assets::asset_record& record : database.records())
        {
            folder_entry entry;
            entry.path = record.path;
            entry.name = std::string{file_name(record.path)};
            entry.importer = record.importer;
            if (matches(entry, filter))
            {
                entries.push_back(std::move(entry));
            }
        }
        return entries;
    }

    std::vector<std::string> list_folders(const assets::asset_database& database)
    {
        std::vector<std::string> folders;
        collect_folders(database, "", folders);
        return folders;
    }

    std::optional<std::string>
    field_reference(std::string_view asset_type, const std::string& path, std::string_view importer)
    {
        if (path.empty() || importer.empty())
        {
            return std::nullopt;
        }
        if (asset_type == "mesh")
        {
            return importer == "model" ? std::optional<std::string>{"gltf:" + path + "#mesh0/prim0"} : std::nullopt;
        }
        return asset_type == importer ? std::optional<std::string>{path} : std::nullopt;
    }

    std::string thumbnail_key(const assets::asset_database& database, const assets::asset_record& record)
    {
        std::error_code error;
        const auto written =
            std::filesystem::last_write_time(database.root() / core::os::utf8_path(record.path), error);
        if (error)
        {
            return {};
        }
        // In nanoseconds as a long long: the file clock's own count may be a
        // wider integer than std::to_string takes (libc++'s is 128 bits).
        const long long stamp =
            std::chrono::duration_cast<std::chrono::nanoseconds>(written.time_since_epoch()).count();
        return record.guid.to_string() + ":" + std::to_string(stamp) + ":" + record.settings.dump();
    }
} // namespace editor
