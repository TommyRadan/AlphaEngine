// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <app/project_selection.hpp>

#include <algorithm>
#include <system_error>
#include <utility>

#include <core/log.hpp>
#include <core/os/os.hpp>

namespace app
{
    namespace
    {
        // The project at @p path named by @p source, or std::nullopt with the
        // reason in @p error.
        std::optional<selected_project>
        read_selected(const std::filesystem::path& path, runtime::project_source source, std::string& error)
        {
            std::optional<project> value = read_project(path, error);
            if (!value.has_value())
            {
                return std::nullopt;
            }
            return selected_project{std::move(*value), source};
        }
    } // namespace

    std::optional<selected_project> select_project(const std::optional<std::string>& option,
                                                   const std::optional<project>& fallback,
                                                   const std::filesystem::path& executable_directory,
                                                   std::string& error,
                                                   std::string_view executable_name)
    {
        if (option.has_value())
        {
            return read_selected(core::os::utf8_path(*option), runtime::project_source::command_line, error);
        }
        if (const std::optional<std::string> variable = core::os::environment_variable(k_project_variable);
            variable.has_value() && !variable->empty())
        {
            return read_selected(core::os::utf8_path(*variable), runtime::project_source::environment, error);
        }
        if (!executable_directory.empty() && !executable_name.empty())
        {
            const std::filesystem::path own =
                executable_directory / core::os::utf8_path(std::string{executable_name} + "." + k_project_file_name);
            if (core::os::file_exists(own))
            {
                return read_selected(own, runtime::project_source::beside_executable, error);
            }
        }
        if (!executable_directory.empty() && core::os::file_exists(executable_directory / k_project_file_name))
        {
            return read_selected(
                executable_directory / k_project_file_name, runtime::project_source::beside_executable, error);
        }
        if (fallback.has_value())
        {
            return selected_project{*fallback, runtime::project_source::executable_default};
        }
        error = "there is no project to run: name one with --project <path> or " + std::string{k_project_variable} +
                ", or place " + std::string{k_project_file_name} + " beside the executable";
        return std::nullopt;
    }

    std::vector<plugin_content_root> plugin_content_to_mount(const project& value,
                                                             const std::vector<plugin_content_root>& registered)
    {
        std::vector<plugin_content_root> mounted;
        for (const plugin_content_root& plugin : registered)
        {
            const bool named =
                std::any_of(value.plugin_content.begin(),
                            value.plugin_content.end(),
                            [&plugin](const plugin_content_root& other) { return other.name == plugin.name; });
            if (named)
            {
                continue;
            }
            if (std::error_code ec; !std::filesystem::is_directory(plugin.root, ec))
            {
                LOG_DBG("Plugin content: %s has no directory %s here; its content is read from the content root",
                        plugin.name.c_str(),
                        core::os::path_to_utf8(plugin.root).c_str());
                continue;
            }
            mounted.push_back(plugin);
        }
        mounted.insert(mounted.end(), value.plugin_content.begin(), value.plugin_content.end());
        return mounted;
    }

    runtime::project_info make_project_info(const selected_project& selected)
    {
        const project& value = selected.value;
        runtime::project_info info;
        info.source = selected.source;
        info.name = value.name;
        info.file = value.file;
        info.root = value.file.empty() ? std::filesystem::path{} : value.file.parent_path();
        info.content_root = value.content_root;
        info.startup_scene = value.startup_scene;
        info.modules = value.modules;
        info.module_libraries = value.module_libraries;
        info.chunks = value.chunks;
        info.content_version = value.content_version;
        return info;
    }
} // namespace app
