// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file engine_content.hpp
 * @brief The engine's built-in content: the files the engine itself loads,
 *        apart from any game's content, and where to find them.
 *
 * The engine's source tree keeps them in @c engine_content/, which the
 * install stages beside the executable as @c engine_content/. The engine
 * mounts that directory read-only under the VFS prefix @c engine (see
 * core/vfs/vfs.hpp), below the game's content root, so every engine asset
 * is read as @c engine:/<path> and a game overrides one by placing its own
 * file at @c engine/<path> under its content root. The asset database
 * lists them under the same paths (assets/asset_database.hpp), and the
 * cook copies into a game's cooked content the ones that game uses
 * (assets/cook.hpp).
 *
 * What the directory holds:
 * - @c fonts/DejaVuSans-ascii.ttf, the font a UI label takes when it names
 *   none (@ref default_font_path).
 */

#pragma once

#include <filesystem>
#include <string_view>

namespace assets
{
    /** @brief The VFS and asset-database prefix of the engine's content: @c engine:/<path>. */
    inline constexpr std::string_view engine_content_prefix = "engine";

    /** @brief The name of the engine's content directory, beside an installed executable. */
    inline constexpr std::string_view engine_content_directory = "engine_content";

    /** @brief The font a UI label draws with when it names none. */
    inline constexpr std::string_view default_font_path = "engine:/fonts/DejaVuSans-ascii.ttf";

    /**
     * @brief The engine's content directory: @c engine_content beside
     *        @p executable_directory when there is one (an installed build),
     *        else the source tree's @c engine_content/ the engine was built
     *        from (a build run from its build tree, or a game that adds the
     *        engine as a subproject); an empty path when neither exists.
     */
    std::filesystem::path find_engine_content(const std::filesystem::path& executable_directory);
} // namespace assets
