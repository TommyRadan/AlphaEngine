// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene_files.hpp
 * @brief The scenes the editor edits and the files they save to: which
 *        loaded scenes belong to the project, saving them, and opening or
 *        starting a scene in their place.
 *
 * Device-free and ImGui-free: the unit tests save, open and reload scenes
 * with no engine.
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace runtime
{
    struct scene;
    struct scene_manager;
} // namespace runtime

namespace editor
{
    /**
     * @brief The loaded scenes the editor saves: every one but the
     *        persistent scene (what the game modules build in code, which is
     *        not a scene file) and @p editor_scene (the editor's own), in
     *        load order.
     */
    std::vector<runtime::scene*> project_scenes(runtime::scene_manager& scenes, const runtime::scene* editor_scene);

    /** @brief What @ref save_project_scenes did. */
    struct save_report
    {
        /** @brief The files written, as given to the VFS. */
        std::vector<std::filesystem::path> saved;
        /** @brief The scenes that could not be written (the error is logged). */
        std::size_t failed{0};
    };

    /**
     * @brief Saves every scene @ref project_scenes lists to the file it was
     *        loaded from, or to @c scenes/<name>.scene.json under the content
     *        root (@c runtime::default_scene_path), and makes that file the
     *        scene's source.
     */
    save_report save_project_scenes(runtime::scene_manager& scenes, const runtime::scene* editor_scene);

    /**
     * @brief Saves @p scene to @p path and makes it the scene's source, so
     *        the next save writes there too; false, with the error logged,
     *        when it cannot be written.
     */
    bool save_scene_as(runtime::scene& scene, const std::filesystem::path& path);

    /**
     * @brief Opens the scene file @p path as the active scene in place of the
     *        project scenes loaded now (@ref project_scenes), which are
     *        unloaded; the persistent scene and @p editor_scene stay.
     * @return The scene, or @c nullptr (with the error logged, and nothing
     *         unloaded) when the file cannot be loaded.
     */
    runtime::scene*
    open_scene(runtime::scene_manager& scenes, const std::filesystem::path& path, const runtime::scene* editor_scene);

    /**
     * @brief Starts an empty scene named @p name as the active scene in place
     *        of the project scenes loaded now, as @ref open_scene does; it
     *        saves to @c scenes/<name>.scene.json until saved elsewhere.
     */
    runtime::scene&
    new_scene(runtime::scene_manager& scenes, const std::string& name, const runtime::scene* editor_scene);
} // namespace editor
