// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <app/project.hpp>

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>

#include <nlohmann/json.hpp>

#include <assets/content_chunks.hpp>
#include <assets/release_manifest.hpp>

#include <assets/engine_content.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

namespace app
{
    namespace
    {
        using json = nlohmann::json;

        constexpr const char* k_format = "alphaengine.project";
        constexpr std::string_view k_project_option = "--project";
        constexpr std::int64_t k_version = 1;

        // The keys a version 1 project file may hold.
        constexpr const char* k_known_keys[] = {"format",
                                                "version",
                                                "name",
                                                "content_root",
                                                "startup_scene",
                                                "modules",
                                                "module_libraries",
                                                "plugin_content",
                                                "chunks",
                                                "content_version",
                                                "settings"};

        // The project file @p path names: the path itself, or the project file
        // inside it when it is a directory.
        std::filesystem::path project_file_at(const std::filesystem::path& path)
        {
            std::error_code error;
            if (std::filesystem::is_directory(path, error))
            {
                return path / k_project_file_name;
            }
            return path;
        }

        // The text of the optional string member @p key of @p document: false,
        // with @p error set, when it is present but not a string.
        bool read_optional_string(const json& document, const char* key, std::string& out, std::string& error)
        {
            const auto member = document.find(key);
            if (member == document.end())
            {
                return true;
            }
            if (!member->is_string())
            {
                error = std::string{"\""} + key + "\" is not a string";
                return false;
            }
            out = member->get<std::string>();
            return true;
        }
    } // namespace

    std::optional<project> read_project(const std::filesystem::path& path, std::string& error)
    {
        std::error_code filesystem_error;
        const std::filesystem::path file =
            std::filesystem::absolute(project_file_at(path), filesystem_error).lexically_normal();
        const std::string file_text = core::os::path_to_utf8(file);
        auto fail = [&](const std::string& reason) -> std::optional<project>
        {
            error = file_text + ": " + reason;
            return std::nullopt;
        };
        if (filesystem_error)
        {
            return fail(filesystem_error.message());
        }

        std::string text;
        std::string read_error;
        if (!core::os::read_text_file(file, text, &read_error))
        {
            return fail(read_error.empty() ? std::string{"cannot be read"} : read_error);
        }

        const json document = json::parse(text, nullptr, false);
        if (document.is_discarded())
        {
            return fail("not valid JSON");
        }
        if (!document.is_object())
        {
            return fail("not a JSON object");
        }
        const auto format = document.find("format");
        if (format == document.end() || !format->is_string() || format->get<std::string>() != k_format)
        {
            return fail(std::string{"\"format\" is not \""} + k_format + "\"");
        }
        const auto version = document.find("version");
        if (version == document.end() || !version->is_number_integer())
        {
            return fail("\"version\" is missing or not an integer");
        }
        if (version->get<std::int64_t>() > k_version || version->get<std::int64_t>() < 1)
        {
            return fail("version " + std::to_string(version->get<std::int64_t>()) +
                        " is not one this build reads (1 to " + std::to_string(k_version) + ")");
        }

        project result;
        result.file = file;

        std::string reason;
        if (!read_optional_string(document, "name", result.name, reason))
        {
            return fail(reason);
        }
        if (result.name.empty())
        {
            return fail("\"name\" is missing or empty");
        }

        std::string content_root = "content";
        if (!read_optional_string(document, "content_root", content_root, reason) ||
            !read_optional_string(document, "startup_scene", result.startup_scene, reason))
        {
            return fail(reason);
        }
        std::filesystem::path root = core::os::utf8_path(content_root);
        if (root.is_relative())
        {
            root = file.parent_path() / root;
        }
        result.content_root = root.lexically_normal();

        if (const auto modules = document.find("modules"); modules != document.end())
        {
            if (!modules->is_array())
            {
                return fail("\"modules\" is not an array");
            }
            for (const json& entry : *modules)
            {
                if (!entry.is_string() || entry.get<std::string>().empty())
                {
                    return fail("\"modules\" holds an entry that is not a module name");
                }
                std::string name = entry.get<std::string>();
                if (std::find(result.modules.begin(), result.modules.end(), name) != result.modules.end())
                {
                    LOG_WRN("Project %s lists the module '%s' more than once; it is installed once",
                            file_text.c_str(),
                            name.c_str());
                    continue;
                }
                result.modules.push_back(std::move(name));
            }
        }

        if (const auto libraries = document.find("module_libraries"); libraries != document.end())
        {
            if (!libraries->is_array())
            {
                return fail("\"module_libraries\" is not an array");
            }
            for (const json& entry : *libraries)
            {
                if (!entry.is_string() || entry.get<std::string>().empty())
                {
                    return fail("\"module_libraries\" holds an entry that is not a library name");
                }
                std::string name = entry.get<std::string>();
                if (std::find(result.module_libraries.begin(), result.module_libraries.end(), name) !=
                    result.module_libraries.end())
                {
                    LOG_WRN("Project %s lists the module library '%s' more than once; it is loaded once",
                            file_text.c_str(),
                            name.c_str());
                    continue;
                }
                result.module_libraries.push_back(std::move(name));
            }
        }

        if (const auto plugins = document.find("plugin_content"); plugins != document.end())
        {
            if (!plugins->is_object())
            {
                return fail("\"plugin_content\" is not an object");
            }
            for (const auto& [plugin, directory] : plugins->items())
            {
                if (!core::vfs::valid_prefix(plugin) || assets::reserved_content_prefix(plugin))
                {
                    return fail("\"plugin_content\" names the plugin \"" + plugin +
                                "\", which is not a plugin name (a lowercase identifier of two or more characters, "
                                "and not a prefix the engine keeps: engine, cooked)");
                }
                if (!directory.is_string() || directory.get<std::string>().empty())
                {
                    return fail("\"plugin_content\" gives the plugin \"" + plugin + "\" no directory");
                }
                std::filesystem::path plugin_root = core::os::utf8_path(directory.get<std::string>());
                if (plugin_root.is_relative())
                {
                    plugin_root = file.parent_path() / plugin_root;
                }
                result.plugin_content.push_back(plugin_content_root{plugin, plugin_root.lexically_normal()});
            }
        }

        if (const auto chunks = document.find("chunks"); chunks != document.end())
        {
            std::string error;
            if (!assets::parse_content_chunks(*chunks, error).has_value())
            {
                return fail(error);
            }
            result.chunks = chunks->dump();
        }

        if (const auto version = document.find("content_version"); version != document.end())
        {
            if (!version->is_string() || !assets::valid_content_version(version->get<std::string>()))
            {
                return fail("\"content_version\" is not a content version (letters, digits, '.', '_' and '-')");
            }
            result.content_version = version->get<std::string>();
        }

        if (const auto settings = document.find("settings"); settings != document.end())
        {
            if (!settings->is_object())
            {
                return fail("\"settings\" is not an object");
            }
            result.settings = settings->dump();
        }

        for (const auto& [key, value] : document.items())
        {
            (void)value;
            if (std::find_if(std::begin(k_known_keys),
                             std::end(k_known_keys),
                             [&key](const char* known) { return key == known; }) == std::end(k_known_keys))
            {
                LOG_WRN("Project %s: unknown key \"%s\" ignored", file_text.c_str(), key.c_str());
            }
        }

        if (std::error_code root_error; !std::filesystem::is_directory(result.content_root, root_error) &&
                                        !std::filesystem::is_regular_file(result.content_root, root_error))
        {
            LOG_WRN("Project %s: the content root %s is neither a directory nor an archive",
                    file_text.c_str(),
                    core::os::path_to_utf8(result.content_root).c_str());
        }
        return result;
    }

    project_command_line split_project_option(int argc, char* argv[])
    {
        project_command_line result;
        for (int index = 0; index < argc; ++index)
        {
            char* argument = argv[index];
            if (argument == nullptr)
            {
                continue;
            }
            const std::string_view text{argument};
            if (index == 0 || !text.starts_with(k_project_option))
            {
                result.arguments.push_back(argument);
                continue;
            }
            std::string_view value;
            if (text.size() == k_project_option.size())
            {
                if (index + 1 < argc && argv[index + 1] != nullptr)
                {
                    value = argv[++index];
                }
            }
            else if (text[k_project_option.size()] == '=')
            {
                value = text.substr(k_project_option.size() + 1);
            }
            else
            {
                // Some other option that merely starts with "--project".
                result.arguments.push_back(argument);
                continue;
            }
            if (value.empty())
            {
                LOG_WRN("--project needs a path; ignoring it");
                continue;
            }
            result.project = std::string{value};
        }
        return result;
    }

    std::vector<std::string> project_settings_layers(const project& value)
    {
        std::vector<std::string> layers;
        if (!value.content_root.empty())
        {
            json content;
            content["content"]["root"] = core::os::path_to_utf8(value.content_root);
            layers.push_back(content.dump());
        }
        if (!value.settings.empty())
        {
            layers.push_back(value.settings);
        }
        return layers;
    }
} // namespace app
