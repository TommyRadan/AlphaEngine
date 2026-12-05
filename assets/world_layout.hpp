// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file world_layout.hpp
 * @brief A streamed world: its persistent level and the cells, each a scene
 *        file with its bounds, that stream in and out around the streaming
 *        sources (a @c .world.json asset).
 *
 * The file:
 * @code{.json}
 * {
 *     "format": "alphaengine.world",
 *     "version": 1,
 *     "persistent_level": "scenes/world.scene.json",
 *     "cell_size": 64.0,
 *     "streaming": { "unload_margin": 8.0, "max_loaded_cells": 32, "budget_ms": 2.0,
 *                    "hlod_distance": 512.0, "max_loaded_hlods": 64 },
 *     "cells": [
 *         { "name": "0_0", "scene": "4f0c...", "bounds": { "min": [0, 0, 0], "max": [64, 64, 16] },
 *           "hlod": "worlds/main.hlod/0_0.scene.json" }
 *     ]
 * }
 * @endcode
 * A scene is named by GUID (32 hex digits) or by path, as a project's
 * startup scene is; @c persistent_level, @c cell_size and @c streaming are
 * optional. A cell's @c hlod, the scene that draws its simplified stand-in
 * (assets/hlod_build.hpp), is what the cook writes into the world it cooks;
 * a source world names none.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    /** @brief One cell of a world: a scene file and the box it covers. */
    struct world_cell
    {
        std::string name;  ///< unique within the world; no path separator or ':' (it names a scene)
        std::string scene; ///< the cell's scene file, by GUID or path
        core::math::vec3 min{};
        core::math::vec3 max{};
        std::string hlod; ///< the scene drawing the cell's HLOD, by path; empty for none (an uncooked world)
    };

    /** @brief How a world streams its cells. */
    struct world_streaming_settings
    {
        /** @brief How far past a source's radius a loaded cell stays loaded, in metres, so it does not flicker. */
        float unload_margin{8.0f};
        /** @brief The most cells loaded or loading at once; the nearest win. */
        std::uint32_t max_loaded_cells{32};
        /** @brief The main-thread milliseconds an update spends unloading and instantiating cells, after the first of
         * each. */
        float budget_ms{2.0f};
        /** @brief How far from a source a cell out of reach draws its HLOD, in metres; 0 for none. */
        float hlod_distance{0.0f};
        /** @brief The most HLODs drawn or loading at once; the nearest win. */
        std::uint32_t max_loaded_hlods{64};
    };

    /** @brief A world: its persistent level, its grid's cell size and its cells. */
    struct world_layout
    {
        std::string persistent_level; ///< a scene file by GUID or path; empty for none
        float cell_size{0.0f};        ///< the grid the cells were cut on, for tools; 0 when they follow none
        world_streaming_settings streaming{};
        std::vector<world_cell> cells;
    };

    /** @brief The extension a world file carries. */
    inline constexpr std::string_view k_world_extension = ".world.json";

    /**
     * @brief Parses a world file's text; @c std::nullopt, with @p error set
     *        when it is not null, for text that is not a world of a version
     *        this build reads, a cell with no name or scene, a name used
     *        twice, or bounds whose minimum exceeds their maximum.
     */
    ALPHA_API std::optional<world_layout> parse_world_layout(std::string_view text, std::string* error = nullptr);

    /** @brief @p layout as a world file's text, indented and ending in a newline. */
    ALPHA_API std::string to_json(const world_layout& layout);
} // namespace assets
