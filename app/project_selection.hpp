// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file project_selection.hpp
 * @brief How an application picks the project it runs, and the view of it
 *        it hands the engine's tools.
 *
 * @ref select_project is the order @c app::application::run documents:
 * the @c --project option, then @c ALPHAENGINE_PROJECT, then
 * @c <executable name>.project.json and @c project.json beside the
 * executable, then the project the executable set. @ref make_project_info turns the result into the runtime's
 * @c runtime::project_info, which the application hands to the engine
 * (@c engine::set_project) before it comes up, so every tool reads the
 * same project from @c tool_context::project.
 *
 * Not part of the public API: game code never picks a project.
 */

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <app/project.hpp>
#include <runtime/tool.hpp>

namespace app
{
    /** @brief The environment variable that names the project to run (see @ref select_project). */
    inline constexpr const char* k_project_variable = "ALPHAENGINE_PROJECT";

    /** @brief A project an application picked, with what named it. */
    struct selected_project
    {
        /** @brief The project. */
        project value;

        /** @brief What named it. */
        runtime::project_source source{runtime::project_source::none};
    };

    /**
     * @brief Picks the project to run, the first of: @p option (the value of
     *        @c --project), the @ref k_project_variable environment
     *        variable when set and not empty, @c <executable_name>.project.json
     *        in @p executable_directory (when @p executable_name is not
     *        empty), @c project.json there, and @p fallback (the project the
     *        executable set).
     *
     * The file named after the executable is the project of that executable
     * alone, so two executables built into one directory (a game and its
     * dedicated server, @c alpha_add_game(... SERVER)) each find their own.
     *
     * A source that names a project ends the search, even when the project
     * cannot be read: a broken @c --project is an error, not a reason to run
     * another game. An empty @p executable_directory has no project beside
     * it.
     *
     * @return The project and its source, or @c std::nullopt with the reason
     *         in @p error when no source names one or the one named cannot
     *         be read.
     */
    std::optional<selected_project> select_project(const std::optional<std::string>& option,
                                                   const std::optional<project>& fallback,
                                                   const std::filesystem::path& executable_directory,
                                                   std::string& error,
                                                   std::string_view executable_name = {});

    /**
     * @brief The tools' view of @p selected (see @c runtime::project_info):
     *        its source, name, file, the file's directory as its root, its
     *        content root, startup scene, modules and module libraries.
     */
    runtime::project_info make_project_info(const selected_project& selected);

    /**
     * @brief The plugin content directories the engine mounts for @p value:
     *        those the executable registered (@c application::add_plugin_content,
     *        which alpha_add_game() writes for each plugin the game names)
     *        whose directory exists, then those @p value names in its
     *        @c plugin_content, which take the place of a registered one of
     *        the same name. A registered directory that does not exist (the
     *        build machine's, in a package that runs elsewhere, where the
     *        plugin's content is cooked into the game's) is left out.
     */
    std::vector<plugin_content_root> plugin_content_to_mount(const project& value,
                                                             const std::vector<plugin_content_root>& registered);
} // namespace app
