// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file game_module.hpp
 * @brief The game modules an executable offers, by name, and the hook that
 *        installs one.
 *
 * A game module (a translation unit of the game's) is a bootstrap: it
 * spawns nodes and attaches their components and behaviours, and from then
 * on the game runs as those objects' hooks, owned and torn down by the
 * scenes. Nothing registers itself: the executable's game names each module
 * it offers in a @ref runtime::game_module_registry — the application's,
 * filled by the game's @c register_modules entry point before the engine
 * comes up (app/application.hpp) — and the project it runs names the ones
 * to install (app/project.hpp), which the application installs through
 * @ref runtime::game_module_registry::install once the engine is up. A
 * module compiled into a shared library registers the same way, from the
 * library's entry point (runtime/game_module_library.hpp), which the
 * application calls once it has loaded the library.
 */

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace runtime
{
    struct engine_services;
    struct scene;

    /**
     * @brief A game module's bootstrap: spawns the module's nodes into
     *        @p scene (or into scenes it loads through @p services) and
     *        attaches their behaviours, reaching the engine's subsystems
     *        through @p services.
     */
    using game_module_bootstrap = void (*)(scene& scene, const engine_services& services);

    /**
     * @brief The game modules one executable offers: each a name and the
     *        bootstrap that installs it, in the order they were added.
     *
     * Main-thread-only.
     */
    struct ALPHA_API game_module_registry
    {
        /**
         * @brief Offers @p bootstrap as the module named @p name. False, with
         *        a warning, when @p name is empty or already taken (the first
         *        keeps it) or @p bootstrap is null.
         */
        bool add(std::string name, game_module_bootstrap bootstrap);

        /**
         * @brief Withdraws the module named @p name, as a module library's
         *        do before the library is unloaded. False when none is
         *        offered under @p name.
         */
        bool remove(std::string_view name);

        /** @brief Whether a module is offered under @p name. */
        bool has(std::string_view name) const noexcept;

        /** @brief The name of every module offered, in the order they were added. */
        std::vector<std::string> names() const;

        /**
         * @brief The install hook: runs the bootstrap of the module named
         *        @p name against @p scene, handing it @p services.
         *
         * Called by the application once every subsystem is up, once per
         * module its project names, in the project's order, with the
         * persistent scene and the engine's services
         * (@c engine::services()). An exception thrown by the bootstrap
         * propagates to the caller.
         *
         * @return false, having run nothing, when no module is offered under
         *         @p name.
         */
        bool install(std::string_view name, scene& scene, const engine_services& services) const;

    private:
        struct entry
        {
            std::string name;
            game_module_bootstrap bootstrap;
        };

        const entry* find(std::string_view name) const noexcept;

        std::vector<entry> m_modules;
    };
} // namespace runtime
