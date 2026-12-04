// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file linked_module_libraries.hpp
 * @brief The game module libraries linked into the executable: the same
 *        libraries a project names in @c module_libraries, built into the
 *        executable with the static engine instead of loaded at run time.
 *
 * A game module library (@c ALPHA_GAME_MODULE_LIBRARY(name),
 * alpha/module.hpp) builds in one of two forms, chosen by the engine's
 * form (@c ALPHAENGINE_SHARED, cmake/shared_engine.cmake). With the shared
 * engine it is a shared library the application loads
 * (app/module_libraries.hpp). With the static engine it is linked into the
 * game's executable: its block defines an entry point of a name of its own
 * in place of the exported @c alpha_module_entry, and the code
 * @c alpha_add_game() writes for the executable (cmake/AlphaEngineGame.cmake)
 * links that entry point here under the library's name, as the program
 * starts. When the project names the library, the application finds it here
 * before it looks for a file, checks its descriptor as it checks a loaded
 * library's and has it offer its modules, so the same @c project.json runs
 * either form.
 *
 * The list is process-wide, in the engine; it is filled by static
 * initialisers of the executable and read once the application runs.
 */

#pragma once

#include <string_view>

#include <core/export.hpp>
#include <runtime/game_module_library.hpp>

namespace app
{
    /**
     * @brief Links the module library @p name, whose entry point is
     *        @p entry, into the executable: a project's @c module_libraries
     *        entry @p name names it from then on. A library linked under a
     *        name already linked replaces it. Called by the code
     *        @c alpha_add_game() writes, before @c main runs.
     */
    ALPHA_API void link_module_library(std::string_view name, alpha_game_module_library_entry entry);

    /** @brief Takes back @ref link_module_library for @p name; no-op when none is linked. */
    ALPHA_API void unlink_module_library(std::string_view name);

    /**
     * @brief The entry point of the module library linked as @p name, or
     *        null when none is: a project's entry is linked when it names a
     *        library by its name alone.
     */
    ALPHA_API alpha_game_module_library_entry linked_module_library(std::string_view name);
} // namespace app
