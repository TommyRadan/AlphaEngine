// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file settings_bindings.hpp
 * @brief What Lua's @c settings table keeps from scripts, for the engine's
 *        own checks: it reaches no game and no tool.
 */

#pragma once

#include <span>
#include <string_view>

namespace runtime::scripting
{
    /**
     * @brief The keys of the settings Lua's @c settings table keeps from scripts in the sections it reaches: the
     *        developer's switches an options screen does not offer.
     */
    std::span<const std::string_view> script_hidden_settings();
} // namespace runtime::scripting
