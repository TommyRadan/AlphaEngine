// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file project.hpp
 * @brief A project: the file that says which game the engine runs — its
 *        name, where its content is, the scene it starts in, its default
 *        settings and the native game modules it installs.
 *
 * A project file is a JSON object:
 * @code
 * {
 *     "format": "alphaengine.project",
 *     "version": 1,
 *     "name": "Native sample",
 *     "content_root": "../../content",
 *     "startup_scene": "scenes/native_sample.scene.json",
 *     "modules": ["native_sample"],
 *     "module_libraries": ["Gameplay"],
 *     "settings": { "window": { "title": "Native sample" } }
 * }
 * @endcode
 *
 * - @c format and @c version are required: the file says it is a project,
 *   in a version this build reads.
 * - @c name is required and names the game in the log.
 * - @c content_root is the directory the engine mounts as the root of the
 *   virtual filesystem, relative to the directory the project file is in;
 *   @c content beside the file when left out.
 * - @c startup_scene is a scene file (runtime/scene_serializer.hpp), loaded
 *   once the engine is up: its GUID in the content root's asset database
 *   (32 hex digits), which survives the file being renamed or moved, or its
 *   path under the content root; none when left out or empty.
 * - @c modules names the native game modules to install, in the order their
 *   bootstraps run (see runtime/game_module.hpp); none when left out.
 * - @c module_libraries names the shared libraries of game modules to load
 *   before the modules are installed (runtime/game_module_library.hpp,
 *   app/module_libraries.hpp), in order; none when left out. A bare name,
 *   @c "Gameplay", is the library @c Gameplay.dll, @c Gameplay.so or
 *   @c Gameplay.dylib, looked for beside the executable, then in the
 *   project file's directory; a name with a directory or an extension is a
 *   path, relative to the project file's directory.
 * - @c plugin_content maps the name of each plugin the game is built with
 *   to its content directory, relative to the project file's directory
 *   (cmake/plugins.cmake): the engine mounts each read-only under the VFS
 *   prefix of the plugin's name, so its files are @c <name>:/<path>
 *   (core/vfs/vfs.hpp), and lists its assets under that prefix, in place of
 *   a directory the executable registered under the same name
 *   (@c application::add_plugin_content, which an executable built with
 *   alpha_add_game() calls for each plugin it names, whichever project it
 *   runs). alpha_add_game() writes it into the project the packaging cooks,
 *   which cooks each plugin's content under @c <name>/ in the cooked
 *   content root, where the same paths read with no mount, and leaves it
 *   out of the cooked project. None when left out.
 * - @c chunks names the content's parts besides the base one, which the cook
 *   writes one content root each and the engine mounts as they are installed
 *   (assets/content_chunks.hpp has the form); none when left out.
 * - @c content_version names the version of the content (letters, digits,
 *   @c . , @c _ and @c -), which the cook records in its release manifest
 *   (assets/release_manifest.hpp) and a content patch is named by; none
 *   when left out.
 * - @c settings holds default settings in the shape of @c settings.json.
 *   They sit between the compiled defaults, with the graphics backend's
 *   preset over them (rendering_engine/graphics_preset.hpp), and the user's
 *   settings file, so the settings file, the environment and the command
 *   line still override them (see @c core::load_settings).
 *
 * Any other key is warned about and ignored.
 */

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <core/export.hpp>

namespace app
{
    /** @brief The file name a project directory holds its project file under. */
    inline constexpr const char* k_project_file_name = "project.json";

    /** @brief The content directory of a plugin a game is built with (see the file notes). */
    struct plugin_content_root
    {
        /** @brief The plugin's name, the VFS prefix its content is read under. */
        std::string name;

        /** @brief Its content directory, absolute for a project read from a file. */
        std::filesystem::path root;
    };

    /** @brief A project as read from its file, with its paths resolved. See the file notes for the fields. */
    struct project
    {
        /** @brief The game's name. */
        std::string name;

        /** @brief The project file this was read from; empty for a project built in code. */
        std::filesystem::path file;

        /** @brief The content root, absolute (for a project read from a file). */
        std::filesystem::path content_root;

        /** @brief The scene file loaded at start-up, a path under the content root; empty for none. */
        std::string startup_scene;

        /** @brief The native game modules to install, by name, in the order their bootstraps run. */
        std::vector<std::string> modules;

        /** @brief The game module libraries to load, as the file names them, in order. */
        std::vector<std::string> module_libraries;

        /** @brief The content directories of the plugins the game is built with, by name. */
        std::vector<plugin_content_root> plugin_content;

        /** @brief The project's default settings as a @c settings.json document; empty for none. */
        std::string settings;

        /**
         * @brief The project's content chunks besides the base one, as the
         *        JSON of its @c chunks (assets/content_chunks.hpp); empty for
         *        none.
         */
        std::string chunks;

        /** @brief The project's content version (assets/release_manifest.hpp); empty for none. */
        std::string content_version;
    };

    /**
     * @brief Reads the project at @p path: a project file, or a directory
     *        holding one named @ref k_project_file_name. A relative path is
     *        taken from the working directory.
     *
     * Paths in the file are resolved against the file's own directory, so
     * the project reads the same from any working directory. A content root
     * that is not a directory is warned about but kept.
     *
     * @return The project, or @c std::nullopt with the reason in @p error when
     *         the file cannot be read or is not a project this build reads.
     */
    ALPHA_API std::optional<project> read_project(const std::filesystem::path& path, std::string& error);

    /** @brief A command line with the @c --project option taken out (see @ref split_project_option). */
    struct project_command_line
    {
        /** @brief @c argv[0] and every other argument, in their order; the pointers are the caller's. */
        std::vector<char*> arguments;

        /** @brief The value of the last @c --project option, if any. */
        std::optional<std::string> project;
    };

    /**
     * @brief Takes @c --project out of a command line.
     *
     * The option picks the project, and the project provides one of the
     * layers the settings resolve through, so it is read before them and the
     * settings registry never sees it. Both @c --project @c <path> and
     * @c --project=<path> are read; an option that only starts with
     * @c --project is left in place, and one with no value is warned about
     * and dropped. @c argv[0] is always kept, even when it reads
     * @c --project.
     */
    ALPHA_API project_command_line split_project_option(int argc, char* argv[]);

    /**
     * @brief The settings layers @p value provides, in the order they apply
     *        (see @c core::load_settings): its content root as
     *        @c content.root, then its own default settings. A layer is
     *        left out when the project has nothing for it.
     */
    ALPHA_API std::vector<std::string> project_settings_layers(const project& value);
} // namespace app
