// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file project_modules.hpp
 * @brief Which of a project's game modules an application installs, and
 *        what it does about the ones its executable lacks.
 *
 * @c app::application::run checks the project's @c modules against the
 * game modules the executable offers (its own and its project's module
 * libraries') with @ref resolve_project_modules before the engine comes
 * up. A game's executable refuses a project that names one it lacks; an
 * executable that opted in with @c app::application::allow_missing_modules
 * — an editor, which opens projects whose code it does not hold — skips
 * it, and its tools see what it skipped
 * (@c runtime::project_info::skipped_modules). A module library a reload
 * request loads later brings modules that were skipped, which
 * @ref split_skipped_modules picks out for the application to install.
 *
 * Not part of the public API: game code never installs a project.
 */

#pragma once

#include <optional>
#include <string>
#include <vector>

#include <app/project.hpp>
#include <runtime/game_module.hpp>

namespace app
{
    /** @brief A project's game modules, split by whether the executable offers them. */
    struct project_modules
    {
        /** @brief The project's modules the executable offers, in the project's order: the ones to install. */
        std::vector<std::string> installed;

        /** @brief The project's modules the executable lacks, in the project's order. */
        std::vector<std::string> skipped;
    };

    /**
     * @brief Splits @p value's game modules into those @p modules offers and
     *        those it lacks.
     *
     * Every module present: no message. A module missing and
     * @p allow_missing false: logs an error naming the missing modules and
     * the ones @p modules has, and returns @c std::nullopt, so the
     * application does not start. A module missing and @p allow_missing
     * true: logs a warning with the same names, and the missing modules are
     * left out of @ref project_modules::installed.
     */
    std::optional<project_modules>
    resolve_project_modules(const project& value, const runtime::game_module_registry& modules, bool allow_missing);

    /**
     * @brief Splits @p skipped, the modules a project named that were
     *        skipped, into those @p modules offers now — a module library a
     *        reload request loaded brought them — and those it still lacks,
     *        each in the order of @p skipped (the project's). Logs nothing.
     */
    project_modules split_skipped_modules(const std::vector<std::string>& skipped,
                                          const runtime::game_module_registry& modules);
} // namespace app
