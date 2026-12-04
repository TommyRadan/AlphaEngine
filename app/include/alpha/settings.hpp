// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file settings.hpp
 * @brief Settings sections of the game's own, which resolve with the engine's settings: @c application::add_settings
 * and the section it returns (app/game_settings.hpp has an example).
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <alpha/application.hpp>
#include <app/game_settings.hpp>

namespace alpha
{
    /// A section of the game's own settings, which @c application::add_settings adds.
    using app::settings_section;
    /// One field of a @c settings_section, as it is added: its environment variable, flag and help.
    using app::settings_entry;
} // namespace alpha
