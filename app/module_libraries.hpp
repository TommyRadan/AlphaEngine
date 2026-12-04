// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file module_libraries.hpp
 * @brief The game module libraries an application loads: the shared
 *        libraries of game modules a project names, checked against the
 *        engine, offering their modules, and taken back before they unload.
 *
 * A project names its libraries in @c module_libraries (app/project.hpp).
 * Before the engine comes up the application loads each through the
 * platform's loader (platform/dynamic_library.hpp), calls its entry point
 * (runtime/game_module_library.hpp) and checks the descriptor it returns:
 * a library built against another engine version, with another toolset or
 * configuration, or for another descriptor layout is refused with the
 * reason, before any of its modules is offered. A library that passes
 * offers its modules to the application's registry, where the project's
 * @c modules find them as they find the executable's own.
 *
 * Unloading runs in the reverse of the loading order, after the engine is
 * gone — every scene with them, so every component, behaviour, system and
 * listener a module made: each library's modules are withdrawn from the
 * registry and the types it registered (its @c REFLECT_TYPES() blocks, which
 * run as the library loads, and its registration function) are
 * unregistered from @c runtime::default_type_registry, the component types
 * it defines lose the type information its image holds
 * (@c runtime::forget_component_types), and then the library is closed. A library's static initialisers run as it loads, before its
 * descriptor can be read, so a library built against an incompatible engine
 * may misbehave there; the check stops everything after.
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <app/project.hpp>
#include <platform/dynamic_library.hpp>
#include <runtime/game_module_library.hpp>

namespace runtime
{
    struct game_module_registry;
} // namespace runtime

namespace app
{
    /**
     * @brief The files a project's @c module_libraries entry @p name names,
     *        in the order they are tried: for a bare name, the platform's
     *        file name for it (@c Gameplay.dll, @c Gameplay.so,
     *        @c Gameplay.dylib) in @p executable_directory, then in the
     *        project file's directory; for a name with a directory or an
     *        extension, that path, relative to the project file's directory.
     *        An empty directory is left out.
     */
    std::vector<std::filesystem::path> module_library_candidates(const project& value,
                                                                 std::string_view name,
                                                                 const std::filesystem::path& executable_directory);

    /**
     * @brief Why this engine refuses a library whose entry point returned
     *        @p descriptor, or an empty string when it takes it: the layout,
     *        the engine version and the build ID must be this engine's, and
     *        the descriptor must name a registration function.
     */
    std::string check_module_library(const alpha_game_module_library& descriptor);

    /**
     * @brief The module libraries one application loaded, which offer their
     *        modules to one registry. See the file notes. Main-thread-only;
     *        not copyable or movable.
     */
    class module_libraries
    {
    public:
        /** @brief Loads into @p registry, which must outlive this object. */
        explicit module_libraries(runtime::game_module_registry& registry) noexcept;

        /** @brief Unloads every library (@ref unload_all). */
        ~module_libraries();

        module_libraries(const module_libraries&) = delete;
        module_libraries& operator=(const module_libraries&) = delete;
        module_libraries(module_libraries&&) = delete;
        module_libraries& operator=(module_libraries&&) = delete;

        /**
         * @brief Loads the library at @p file, checks its descriptor and
         *        offers its modules.
         * @return false, with the reason in @p error and nothing of the
         *         library left behind, when it cannot be opened, exports no
         *         entry point or is refused (@ref check_module_library).
         */
        bool load(const std::filesystem::path& file, std::string& error);

        /**
         * @brief Loads every library @p value names, in order, each from the
         *        first of its @ref module_library_candidates that exists.
         * @return false, with the library and the reason in @p error, at the
         *         first that cannot be found or loaded; the ones loaded
         *         before it stay loaded.
         */
        bool load_project(const project& value, const std::filesystem::path& executable_directory, std::string& error);

        /**
         * @brief Withdraws every library's modules and types and closes it,
         *        the last loaded first.
         */
        void unload_all() noexcept;

        /** @brief How many libraries are loaded. */
        std::size_t size() const noexcept
        {
            return m_libraries.size();
        }

    private:
        struct library
        {
            std::string name;
            std::filesystem::path file;
            platform::dynamic_library handle;
            std::vector<std::string> modules;
            std::vector<std::string> types;
        };

        void unload(library& loaded) noexcept;

        runtime::game_module_registry* m_registry;
        std::vector<library> m_libraries;
    };
} // namespace app
