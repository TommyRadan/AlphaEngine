// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene_state.hpp
 * @brief A loaded scene's difference against its file, in a save game's
 *        form (runtime/save_game.hpp), taken and applied on its own: how the
 *        world streamer keeps what a cell holds while it is unloaded
 *        (runtime/world_streaming.hpp).
 *
 * Engine internals, reached through the tools API; not part of the public
 * API game code includes.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <core/export.hpp>

namespace runtime
{
    struct scene;

    /**
     * @brief What @p target holds that differs from its baseline
     *        (@ref mark_save_baseline), as a save writes a level's
     *        difference without its @c level and @c active: compact JSON
     *        text of @c nodes, @c removed and @c spawned, each script's
     *        @c on_save state included. @c std::nullopt, logged, when a
     *        script's @c on_save fails; @ref scene_state_empty tells a
     *        difference with nothing in it.
     *
     * The world streamer keeps a cell's this way as the cell unloads.
     */
    ALPHA_API std::optional<std::string> capture_scene_state(scene& target);

    /** @brief Whether @p state, from @ref capture_scene_state, holds no difference. */
    ALPHA_API bool scene_state_empty(std::string_view state);

    /**
     * @brief Applies @p state, from @ref capture_scene_state, to @p target,
     *        built again from its file with its baseline marked: as a
     *        save's load applies a level's difference, the scripts' states
     *        handed the game data version @p game_version. False, logged,
     *        when @p state is not such a difference.
     */
    ALPHA_API bool apply_scene_state(scene& target, std::string_view state, std::int64_t game_version);
} // namespace runtime
