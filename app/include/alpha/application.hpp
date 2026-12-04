// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file application.hpp
 * @brief The application a game's executable runs, the project it runs and the game's entry point, @c
 * app::register_modules.
 *
 * @par Stability
 * Stable: changes only through deprecation (@c ALPHA_DEPRECATED), within a major version (app/CLAUDE.md); but for
 * @c application::add_settings and the section it returns, and @c application::add_plugin_content, which are unstable,
 * as alpha/settings.hpp is.
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <app/application.hpp>
#include <app/project.hpp>

namespace alpha
{
    using app::application;
    using app::project;
    using app::read_project;
    /// The game's entry point: the game defines it as @c app::register_modules, and calls it as either name.
    using app::register_modules;
    /// The plugins' entry point: @c alpha_add_game() defines it as @c app::register_plugins from the game's
    /// @c PLUGINS; the runner calls it, and a game with a @c main of its own calls it after @c register_modules.
    using app::register_plugins;
} // namespace alpha
