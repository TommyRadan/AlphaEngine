// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file utility_asset.hpp
 * @brief Utility assets: a set of options, each an action scored by
 *        considerations (assets/utility.hpp), read from a
 *        @c .utility.json file as the behaviour tree that runs it.
 *
 * A utility file is a JSON object:
 * @code
 * {
 *     "format": "alphaengine.utility",
 *     "version": 1,
 *     "blackboard": { "hunger": 0, "energy": 100 },
 *     "hysteresis": 0.1,
 *     "cooldown": 2,
 *     "options": [
 *         { "name": "eat", "action": { "script": "scripts/ai/eat.lua" },
 *           "weight": 1.2,
 *           "considerations": [ { "input": "blackboard", "key": "hunger", "range": [0, 100] } ] },
 *         { "name": "work", "action": { "task": "log", "args": { "message": "working" } } }
 *     ]
 * }
 * @endcode
 *
 * Each option has a @c name (what a tool shows, unique in the file), an
 * @c action, a behaviour tree leaf without its @c type (a registered task
 * named by @c "task" or a Lua script by @c "script", with @c args; the
 * tasks are the behaviour trees', runtime/ai/behavior_tree.hpp), and the
 * @c weight and @c considerations of a @c "utility" object. The file reads
 * as a behaviour tree whose root is a @c utility_selector of the file's
 * @c hysteresis and @c cooldown (0 by default) over one task leaf per
 * option, named as the option, with the blackboard's defaults: so the
 * @c behavior_tree component runs it, choosing an option on every tick and
 * running its action until it finishes or a rival takes its place
 * (runtime/ai/utility.hpp).
 *
 * The asset database claims the file by its @c .utility.json extension for
 * the @c behavior_tree importer (it is one), and the cook step checks it
 * with @ref parse_utility_asset and copies it as it is (assets/cook.hpp).
 */

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include <assets/behavior_tree.hpp>
#include <core/export.hpp>

namespace assets
{
    /** @brief The format name a utility file carries. */
    inline constexpr std::string_view utility_format = "alphaengine.utility";

    /** @brief The version of the utility file this build reads. */
    inline constexpr int utility_version = 1;

    /** @brief The extension the asset database claims a utility file by. */
    inline constexpr std::string_view utility_extension = ".utility.json";

    /** @brief The most options a utility file holds. */
    inline constexpr std::size_t max_utility_options = 256;

    /**
     * @brief Reads a utility file's text (see the file notes) as the
     *        behaviour tree that runs it; @c std::nullopt with @p error set
     *        when non-null on an error. @p label names the file in the
     *        warnings logged.
     */
    ALPHA_API std::optional<behavior_tree>
    parse_utility_asset(std::string_view text, std::string_view label, std::string* error = nullptr);

    /** @brief Whether @p path names a utility file, by its extension. */
    ALPHA_API bool is_utility_asset_path(std::string_view path) noexcept;
} // namespace assets
