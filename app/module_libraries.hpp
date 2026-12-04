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
 * @c modules find them as they find the executable's own. A library linked
 * into the executable, as the static engine builds one
 * (app/linked_module_libraries.hpp), is found by its name instead of
 * loaded, and checked and offered the same way.
 *
 * Unloading runs in the reverse of the loading order, after the engine is
 * gone — every scene with them, so every component, behaviour, system and
 * listener a module made: each library's modules are withdrawn from the
 * registry and the types it registered (its @c REFLECT_TYPES() blocks, which
 * run as the library loads, and its registration function) are
 * unregistered from @c runtime::default_type_registry, the component types
 * it defines lose the type information its image holds
 * (@c runtime::forget_component_types), and then the library is closed.
 * A library's static initialisers run as it loads, before its descriptor
 * can be read, so a library built against an incompatible engine may
 * misbehave there; the check stops everything after.
 *
 * In a tools build a library can be reloaded while the game runs
 * (@ref module_libraries::enable_hot_reload): when a tool emits
 * @c runtime::reload_module_libraries and, with @c modules.hot_reload, when
 * its file is rebuilt or the reload key is pressed, the application reloads
 * it between two frames (@ref module_libraries::update). The components and
 * behaviours of the library's types leave the scenes with their fields, the
 * library unloads, its new build loads and offers its modules, and they
 * come back as objects of the new build's types (runtime/module_objects.hpp).
 * A reload request also loads the libraries the project names that
 * @ref module_libraries::load_project skipped, once they exist: an editor
 * that opened a game whose code is not built yet runs it once it has built
 * it, without a restart.
 *
 * That is the contract of a reloadable library: whatever its code runs in
 * belongs to its components and behaviours, which let go of it as they are
 * taken out (their @c on_disable and @c on_destroy: a system's
 * registration, a listener's subscription, a render pass they added) and
 * take it again as they come back (@c on_enable). Before the old build is
 * unloaded, the reload looks for what still holds its code (an event
 * listener, a system, a render pass, a material or a mesh source of its
 * code; @c runtime::code_left_in_image lists what is looked into) and,
 * finding any, refuses the reload: the objects go back into the build that
 * is still loaded, which keeps running, and the reload says what held it.
 * A bootstrap that subscribes, adds a system or a render pass directly
 * makes its library one whose reloads are refused, as does a shared
 * material its own code made (@c std::make_shared, or from a
 * @c std::unique_ptr), whose control block is the library's code: a module
 * takes shared materials from the engine
 * (@c material_library::create_shared_material). An engine object with
 * virtual functions the library's code constructed (a light, a camera, a
 * UI element, a mesh source) may point to the library's copy of its
 * virtual table, as a light does on MSVC, and refuses the reload as well:
 * a module makes such objects through their @c create() factories
 * (@c ambient_light::create(), ...), which construct them in the engine.
 * A module must not hand a mesh component a plain @c material* that its
 * own objects own: the reload takes those objects out and the material goes
 * with them, leaving the mesh a dangling pointer, which the reload cannot
 * see; it hands mesh components shared materials instead. A callback
 * handed where nothing can be looked into (an asset or I/O completion, a
 * job) must go with the objects that hold it. A build that cannot be
 * loaded or is refused leaves the old one running too.
 */

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <app/project.hpp>
#include <platform/dynamic_library.hpp>
#include <runtime/game_module_library.hpp>

namespace runtime
{
    struct engine_services;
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
         * @brief Takes the library linked into the executable as @p name,
         *        whose entry point is @p entry (app/linked_module_libraries.hpp):
         *        checks its descriptor as @ref load does and offers its
         *        modules; unloading it withdraws them and the types it
         *        registered, and closes nothing.
         * @return false, with the reason in @p error, when it is refused.
         */
        bool link(std::string_view name, alpha_game_module_library_entry entry, std::string& error);

        /**
         * @brief Loads every library @p value names, in order: one linked
         *        into the executable under that name (@ref link), else from
         *        the first of its @ref module_library_candidates that exists.
         *        With @p skip_missing, a library that is neither linked in
         *        nor found is skipped with a warning (an executable that
         *        allows missing game modules, an editor, opens a project whose
         *        libraries another executable links in, or that are not built
         *        yet) and kept in @ref skipped, for a reload request to load
         *        once it exists (@ref update); one that is found and cannot be
         *        loaded still fails.
         * @return false, with the library and the reason in @p error, at the
         *         first that cannot be found or loaded; the ones loaded
         *         before it stay loaded.
         */
        bool load_project(const project& value,
                          const std::filesystem::path& executable_directory,
                          std::string& error,
                          bool skip_missing = false);

        /**
         * @brief Withdraws every library's modules and types and closes it,
         *        the last loaded first.
         */
        void unload_all() noexcept;

        /**
         * @brief The libraries the project names that @ref load_project
         *        skipped and no reload request has loaded since, by name, in
         *        the project's order.
         */
        const std::vector<std::string>& skipped() const noexcept
        {
            return m_skipped;
        }

        /**
         * @brief The skipped libraries the reload requests since the last
         *        call loaded (@ref update), by name, in the order they loaded;
         *        the list starts empty again.
         */
        std::vector<std::string> take_loaded_late() noexcept;

        /** @brief How many libraries are loaded. */
        std::size_t size() const noexcept
        {
            return m_libraries.size();
        }

        /**
         * @brief Makes every library loaded from here on reloadable: it is
         *        loaded from a copy of its file in @p copy_directory (its
         *        PDB, on Windows, copied beside it), so its file can be
         *        rebuilt while it runs — Windows locks a loaded DLL — and
         *        each reload loads a new copy, which the platform's loader
         *        takes for a new library. The copies are deleted as their
         *        libraries unload. With @p watch_files, @ref update also
         *        reloads a library whose file was rebuilt; without it, only a
         *        reload request (@ref request_reload) reloads.
         */
        void enable_hot_reload(std::filesystem::path copy_directory, bool watch_files = true);

        /** @brief Whether @ref enable_hot_reload was called. */
        bool hot_reload_enabled() const noexcept
        {
            return !m_copy_directory.empty();
        }

        /**
         * @brief Has the next @ref update reload every library and load the
         *        skipped ones that exist now.
         */
        void request_reload() noexcept
        {
            m_reload_requested = true;
        }

        /**
         * @brief What a frame boundary does with reloadable libraries (the
         *        application calls it between two ticks). When
         *        @ref request_reload asked, it reloads every loaded library
         *        (none linked into the executable), in @p services' scenes
         *        (see @ref reload), then loads each @ref skipped library that
         *        is linked in or found now, with the checks of
         *        @ref load_project, and adds it to @ref take_loaded_late; one
         *        still missing stays skipped with a warning, one refused with
         *        an error. Otherwise, when files are watched
         *        (@ref enable_hot_reload), it reloads each library whose file
         *        changed and has stayed the same for a moment (a link
         *        finished writing it).
         *        Nothing without @ref enable_hot_reload.
         * @return How many libraries were reloaded; the ones loaded for the
         *         first time are not counted.
         */
        std::size_t update(const runtime::engine_services* services);

        /**
         * @brief Reloads the library at @p index, its file's current build:
         *        takes every component and behaviour of its types out of
         *        @p services' scenes (none for null) with their fields
         *        (@c runtime::take_module_objects), unloads it, loads the new
         *        build, which offers its modules again, and puts them back
         *        (@c runtime::restore_module_objects). The modules' bootstraps
         *        do not run again: what they made is still there.
         * @return false, with the reason in @p error, and the game running
         *         on as it was:
         *         - when something still holds the old build's code once its
         *           objects are out (@c runtime::code_left_in_image): the old
         *           build is not unloaded, and its objects are put back;
         *         - when the new build cannot be loaded or is refused: the old
         *           build is loaded again and its objects put back;
         *         - for a library linked into the executable, which has no
         *           file to load again.
         */
        bool reload(std::size_t index, const runtime::engine_services* services, std::string& error);

        /** @brief The file the library at @p index was loaded from (a copy, with hot reload). */
        const std::filesystem::path& loaded_file(std::size_t index) const
        {
            return m_libraries.at(index).file;
        }

    private:
        struct library
        {
            std::string name;
            // The file the project names, which a rebuild writes.
            std::filesystem::path source;
            // The file loaded: the source, or a copy of it with hot reload.
            std::filesystem::path file;
            platform::dynamic_library handle;
            std::vector<std::string> modules;
            std::vector<std::string> types;
            // The source as it was loaded, to tell a rebuild by.
            std::filesystem::file_time_type write_time{};
            std::uintmax_t file_size{0};
        };

        bool open_library(const std::filesystem::path& source,
                          const std::filesystem::path& file,
                          library& loaded,
                          std::string& error);
        bool adopt(library& loaded, alpha_game_module_library_entry entry, std::string& error);
        enum class named_outcome
        {
            loaded,
            missing,
            failed,
        };
        named_outcome load_named(const project& value,
                                 const std::string& name,
                                 const std::filesystem::path& executable_directory,
                                 std::string& error);
        std::vector<std::string> load_skipped();
        static void log_offered(const library& offered, const std::string& origin);
        std::filesystem::path copy_of(const std::filesystem::path& source, std::string& error);
        void unload(library& loaded, bool keep_copy = false) noexcept;

        runtime::game_module_registry* m_registry;
        std::vector<library> m_libraries;
        std::filesystem::path m_copy_directory;
        unsigned int m_copies{0};
        bool m_reload_requested{false};
        bool m_watch_files{true};
        // The project load_project read, and where it looked, for the
        // libraries it skipped.
        project m_project;
        std::filesystem::path m_executable_directory;
        std::vector<std::string> m_skipped;
        std::vector<std::string> m_loaded_late;
        // A change seen in a library's source and when it was first seen as
        // it is, which a reload waits to see settle.
        struct pending_change
        {
            std::string source;
            std::filesystem::file_time_type write_time{};
            std::uintmax_t file_size{0};
            std::chrono::steady_clock::time_point since{};
        };
        std::vector<pending_change> m_pending;
        std::chrono::steady_clock::time_point m_last_check{};
    };
} // namespace app
