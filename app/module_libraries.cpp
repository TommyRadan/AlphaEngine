// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <app/module_libraries.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <random>
#include <system_error>
#include <typeinfo>
#include <utility>

#include <alpha/version.hpp>
#include <app/linked_module_libraries.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/game_module.hpp>
#include <runtime/module_objects.hpp>
#include <runtime/reflection.hpp>

namespace app
{
    namespace
    {
#if defined(_WIN32)
        constexpr const char* k_library_suffix = ".dll";
#elif defined(__APPLE__)
        constexpr const char* k_library_suffix = ".dylib";
#else
        constexpr const char* k_library_suffix = ".so";
#endif

        std::string version_text(std::uint32_t major, std::uint32_t minor, std::uint32_t patch)
        {
            return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
        }

        // The names of every type the process-wide registry holds.
        std::vector<std::string> registered_type_names()
        {
            std::vector<std::string> names;
            for (const runtime::type_info* info : runtime::default_type_registry().types())
            {
                names.push_back(info->name);
            }
            std::sort(names.begin(), names.end());
            return names;
        }

        // The entries of @p after that @p before lacks; both sorted for types,
        // in registration order for modules.
        std::vector<std::string> added_since(const std::vector<std::string>& before,
                                             const std::vector<std::string>& after)
        {
            std::vector<std::string> added;
            for (const std::string& name : after)
            {
                if (std::find(before.begin(), before.end(), name) == before.end())
                {
                    added.push_back(name);
                }
            }
            return added;
        }

        // How often a reloadable library's file is looked at, and how long a
        // change must stay as it is before it counts as a finished build.
        constexpr std::chrono::milliseconds k_check_interval{250};
        constexpr std::chrono::milliseconds k_settle_time{500};

        // Deletes @p file, a copy of @p source a library was loaded from, and
        // the PDB copied beside it; nothing when it is the source itself.
        void remove_copy(const std::filesystem::path& source, const std::filesystem::path& file) noexcept
        {
            if (file.empty() || file == source)
            {
                return;
            }
            std::error_code ignored;
            std::filesystem::remove(file, ignored);
            std::filesystem::path symbols = file;
            symbols.replace_extension(".pdb");
            std::filesystem::remove(symbols, ignored);
        }

        // @p text with its first letter upper-case, to open a log line.
        std::string sentence(std::string text)
        {
            if (!text.empty() && text[0] >= 'a' && text[0] <= 'z')
            {
                text[0] = static_cast<char>(text[0] - 'a' + 'A');
            }
            return text;
        }

        void unregister_types(const std::vector<std::string>& types)
        {
            runtime::type_registry& registry = runtime::default_type_registry();
            for (const std::string& name : types)
            {
                registry.unregister(name);
            }
        }
    } // namespace

    std::vector<std::filesystem::path> module_library_candidates(const project& value,
                                                                 std::string_view name,
                                                                 const std::filesystem::path& executable_directory)
    {
        const std::filesystem::path named = core::os::utf8_path(std::string{name});
        const std::filesystem::path project_directory = value.file.parent_path();
        std::vector<std::filesystem::path> candidates;
        if (named.has_parent_path() || named.has_extension() || named.is_absolute())
        {
            candidates.push_back(named.is_absolute() || project_directory.empty()
                                     ? named
                                     : (project_directory / named).lexically_normal());
            return candidates;
        }
        std::filesystem::path file = named;
        file += k_library_suffix;
        if (!executable_directory.empty())
        {
            candidates.push_back(executable_directory / file);
        }
        if (!project_directory.empty())
        {
            candidates.push_back(project_directory / file);
        }
        return candidates;
    }

    std::string check_module_library(const alpha_game_module_library& descriptor)
    {
        if (descriptor.layout != runtime::game_module_library_layout)
        {
            return "its descriptor has layout " + std::to_string(descriptor.layout) + "; this engine reads layout " +
                   std::to_string(runtime::game_module_library_layout);
        }
        const alpha::version_number built{
            descriptor.engine_version_major, descriptor.engine_version_minor, descriptor.engine_version_patch};
        if (built != alpha::engine_version)
        {
            return "it was built against AlphaEngine " +
                   version_text(built.major_version, built.minor_version, built.patch_version) +
                   "; this is AlphaEngine " + std::string{alpha::engine_version_string};
        }
        const std::string_view engine_build{ALPHA_GAME_MODULE_BUILD_ID};
        if (descriptor.build_id == nullptr || engine_build != descriptor.build_id)
        {
            return "it was built as '" + std::string{descriptor.build_id != nullptr ? descriptor.build_id : ""} +
                   "'; this engine is '" + std::string{engine_build} + "'";
        }
        if (descriptor.register_modules == nullptr)
        {
            return "its descriptor names no registration function";
        }
        return {};
    }

    module_libraries::module_libraries(runtime::game_module_registry& registry) noexcept : m_registry{&registry} {}

    module_libraries::~module_libraries()
    {
        unload_all();
    }

    bool module_libraries::open_library(const std::filesystem::path& source,
                                        const std::filesystem::path& file,
                                        library& loaded,
                                        std::string& error)
    {
        // Static initialisers of the library (its REFLECT_TYPES() blocks) run
        // as it opens, so what the registry holds is noted first. Reading it
        // also registers the engine's own types, which names their component
        // ids from the engine: a library that names one first would leave
        // the id's std::type_index in its unloaded image.
        const std::vector<std::string> types_before = registered_type_names();
        loaded.source = source;
        loaded.file = file;
        if (!loaded.handle.open(file))
        {
            error = "cannot be loaded: " + loaded.handle.last_error();
            return false;
        }
        loaded.types = added_since(types_before, registered_type_names());

        // The loader hands back a data pointer; the entry point is a function.
        const auto entry = reinterpret_cast<alpha_game_module_library_entry>( // NOLINT(*-reinterpret-cast)
            loaded.handle.symbol(runtime::game_module_library_entry_name));
        if (entry == nullptr)
        {
            error =
                std::string{"is not a game module library: it exports no "} + runtime::game_module_library_entry_name;
            unload(loaded, true);
            return false;
        }
        if (!adopt(loaded, entry, error))
        {
            return false;
        }

        std::error_code ignored;
        loaded.write_time = std::filesystem::last_write_time(source, ignored);
        loaded.file_size = std::filesystem::file_size(source, ignored);
        return true;
    }

    bool module_libraries::adopt(library& loaded, alpha_game_module_library_entry entry, std::string& error)
    {
        const auto refuse = [&](std::string reason)
        {
            error = std::move(reason);
            unload(loaded, true);
            return false;
        };

        const alpha_game_module_library* descriptor = entry();
        if (descriptor == nullptr)
        {
            return refuse("its entry point returned no descriptor");
        }
        if (std::string reason = check_module_library(*descriptor); !reason.empty())
        {
            return refuse("is refused: " + reason);
        }
        if (descriptor->name != nullptr)
        {
            loaded.name = descriptor->name;
        }
        else if (loaded.name.empty())
        {
            loaded.name = core::os::path_to_utf8(loaded.source.stem());
        }

        const std::vector<std::string> modules_before = m_registry->names();
        const std::vector<std::string> types_before_registration = registered_type_names();
        descriptor->register_modules(*m_registry);
        loaded.modules = added_since(modules_before, m_registry->names());
        for (std::string& type : added_since(types_before_registration, registered_type_names()))
        {
            loaded.types.push_back(std::move(type));
        }
        return true;
    }

    std::filesystem::path module_libraries::copy_of(const std::filesystem::path& source, std::string& error)
    {
        std::error_code failure;
        std::filesystem::create_directories(m_copy_directory, failure);
        // A name no earlier copy of this process or another has: the source's,
        // the copy's number and a random token.
        std::random_device random;
        char token[9] = {};
        std::snprintf(token, sizeof token, "%08x", static_cast<unsigned int>(random()));
        std::filesystem::path copy = m_copy_directory / source.stem();
        copy += "-" + std::to_string(++m_copies) + "-" + token;
        copy += source.extension();
        if (!std::filesystem::copy_file(source, copy, std::filesystem::copy_options::overwrite_existing, failure))
        {
            error = "cannot be copied to " + core::os::path_to_utf8(copy) + ": " + failure.message();
            return {};
        }
        // The debugger finds a DLL's PDB beside it by its name.
        std::filesystem::path symbols = source;
        symbols.replace_extension(".pdb");
        if (std::filesystem::exists(symbols, failure))
        {
            std::filesystem::path copied_symbols = copy;
            copied_symbols.replace_extension(".pdb");
            std::filesystem::copy_file(
                symbols, copied_symbols, std::filesystem::copy_options::overwrite_existing, failure);
        }
        return copy;
    }

    bool module_libraries::load(const std::filesystem::path& file, std::string& error)
    {
        std::filesystem::path loaded_from = file;
        if (hot_reload_enabled())
        {
            loaded_from = copy_of(file, error);
            if (loaded_from.empty())
            {
                return false;
            }
        }
        library loaded;
        if (!open_library(file, loaded_from, loaded, error))
        {
            remove_copy(file, loaded_from);
            return false;
        }
        log_offered(loaded, "loaded from " + core::os::path_to_utf8(loaded_from));
        m_libraries.push_back(std::move(loaded));
        return true;
    }

    bool module_libraries::link(std::string_view name, alpha_game_module_library_entry entry, std::string& error)
    {
        library linked;
        linked.name = name;
        if (!adopt(linked, entry, error))
        {
            return false;
        }
        log_offered(linked, "linked into the executable");
        m_libraries.push_back(std::move(linked));
        return true;
    }

    void module_libraries::log_offered(const library& offered, const std::string& origin)
    {
        std::string module_names;
        for (const std::string& module : offered.modules)
        {
            module_names += module_names.empty() ? module : ", " + module;
        }
        LOG_INF("Module library '%s' %s: modules [%s], %zu reflected type(s)",
                offered.name.c_str(),
                origin.c_str(),
                module_names.c_str(),
                offered.types.size());
    }

    module_libraries::named_outcome module_libraries::load_named(const project& value,
                                                                 const std::string& name,
                                                                 const std::filesystem::path& executable_directory,
                                                                 std::string& error)
    {
        // A library linked into the executable (the static engine) is
        // found by its name, not loaded.
        if (const alpha_game_module_library_entry linked = linked_module_library(name); linked != nullptr)
        {
            if (std::string reason; !link(name, linked, reason))
            {
                error = "module library '";
                error += name;
                error += "' (linked into the executable) ";
                error += reason;
                return named_outcome::failed;
            }
            return named_outcome::loaded;
        }
        const std::vector<std::filesystem::path> candidates =
            module_library_candidates(value, name, executable_directory);
        const auto found = std::find_if(candidates.begin(),
                                        candidates.end(),
                                        [](const std::filesystem::path& candidate)
                                        {
                                            std::error_code ignored;
                                            return std::filesystem::is_regular_file(candidate, ignored);
                                        });
        if (found == candidates.end())
        {
            std::string tried;
            for (const std::filesystem::path& candidate : candidates)
            {
                if (!tried.empty())
                {
                    tried += ", ";
                }
                tried += core::os::path_to_utf8(candidate);
            }
            error = "module library '";
            error += name;
            error += "' not found (looked for ";
            error += tried;
            error += ")";
            return named_outcome::missing;
        }
        std::string reason;
        if (!load(*found, reason))
        {
            error = "module library '";
            error += name;
            error += "' (";
            error += core::os::path_to_utf8(*found);
            error += ") ";
            error += reason;
            return named_outcome::failed;
        }
        return named_outcome::loaded;
    }

    bool module_libraries::load_project(const project& value,
                                        const std::filesystem::path& executable_directory,
                                        std::string& error,
                                        bool skip_missing)
    {
        m_project = value;
        m_executable_directory = executable_directory;
        m_skipped.clear();
        for (const std::string& name : value.module_libraries)
        {
            std::string reason;
            const named_outcome outcome = load_named(value, name, executable_directory, reason);
            if (outcome == named_outcome::missing && skip_missing)
            {
                LOG_WRN("%s, which this executable skips", sentence(reason).c_str());
                m_skipped.push_back(name);
                continue;
            }
            if (outcome != named_outcome::loaded)
            {
                error = std::move(reason);
                return false;
            }
        }
        return true;
    }

    std::vector<std::string> module_libraries::load_skipped()
    {
        std::vector<std::string> loaded;
        std::vector<std::string> still_skipped;
        for (const std::string& name : m_skipped)
        {
            std::string reason;
            switch (load_named(m_project, name, m_executable_directory, reason))
            {
            case named_outcome::loaded:
                loaded.push_back(name);
                break;
            case named_outcome::missing:
                LOG_WRN("%s, which this executable still skips", sentence(reason).c_str());
                still_skipped.push_back(name);
                break;
            case named_outcome::failed:
                LOG_ERR("%s; it stays skipped", sentence(reason).c_str());
                still_skipped.push_back(name);
                break;
            }
        }
        m_skipped = std::move(still_skipped);
        return loaded;
    }

    std::vector<std::string> module_libraries::take_loaded_late() noexcept
    {
        return std::exchange(m_loaded_late, {});
    }

    void module_libraries::unload_all() noexcept
    {
        while (!m_libraries.empty())
        {
            library& last = m_libraries.back();
            LOG_INF("Module library '%s' unloading", last.name.c_str());
            unload(last);
            m_libraries.pop_back();
        }
    }

    void module_libraries::unload(library& loaded, bool keep_copy) noexcept
    {
        for (const std::string& module : loaded.modules)
        {
            m_registry->remove(module);
        }
        loaded.modules.clear();
        unregister_types(loaded.types);
        loaded.types.clear();
        // The component types the library defines keep their ids, without
        // the type information that goes with its image; its next build
        // hands its own.
        const platform::dynamic_library& handle = loaded.handle;
        runtime::forget_component_types([&handle](const std::type_info& type) { return handle.contains(&type); });
        // The behaviour tree tasks and conditions its code registered.
        runtime::ai::leaf_registry::instance().forget([&handle](const void* address)
                                                      { return handle.contains(address); });
        loaded.handle.close();
        if (!keep_copy)
        {
            remove_copy(loaded.source, loaded.file);
        }
    }

    void module_libraries::enable_hot_reload(std::filesystem::path copy_directory, bool watch_files)
    {
        m_copy_directory = std::move(copy_directory);
        m_watch_files = watch_files;
    }

    bool module_libraries::reload(std::size_t index, const runtime::engine_services* services, std::string& error)
    {
        if (index >= m_libraries.size())
        {
            error = "no such library";
            return false;
        }
        library& old = m_libraries[index];
        // A library linked into the executable has no file to load again,
        // and its code is the executable's.
        if (!old.handle.is_open())
        {
            error = "it is linked into the executable";
            return false;
        }
        const std::string name = old.name;
        const std::filesystem::path source = old.source;
        const std::filesystem::path old_file = old.file;

        std::filesystem::path fresh_file = source;
        if (hot_reload_enabled())
        {
            fresh_file = copy_of(source, error);
            if (fresh_file.empty())
            {
                return false;
            }
        }

        // What the library's code runs in leaves the scenes while that code
        // is still loaded.
        const platform::dynamic_library& handle = old.handle;
        const auto in_image = [&handle](const void* address) { return handle.contains(address); };
        runtime::scene_manager* scenes = services != nullptr ? services->scenes : nullptr;
        const runtime::held_module_objects held =
            scenes != nullptr ? runtime::take_module_objects(*scenes, in_image) : runtime::held_module_objects{};

        // Nothing may run the old build's code once it is unloaded: what
        // still holds it keeps it loaded, and the reload is refused.
        if (services != nullptr)
        {
            const std::vector<std::string> left = runtime::code_left_in_image(*services, in_image);
            if (!left.empty())
            {
                std::string holders;
                for (const std::string& holder : left)
                {
                    holders += holders.empty() ? holder : ", " + holder;
                }
                runtime::restore_module_objects(held);
                remove_copy(source, fresh_file);
                // The same build is not tried again until the file changes.
                std::error_code ignored;
                old.write_time = std::filesystem::last_write_time(source, ignored);
                old.file_size = std::filesystem::file_size(source, ignored);
                error = "its build still runs in what its objects do not hold (";
                error += holders;
                error += ")";
                return false;
            }
        }
        unload(old, true);

        library fresh;
        const bool loaded = open_library(source, fresh_file, fresh, error);
        if (loaded)
        {
            remove_copy(source, old_file);
            m_libraries[index] = std::move(fresh);
        }
        else
        {
            remove_copy(source, fresh_file);
            // The build it had comes back, so the game runs on as it was.
            library again;
            std::string again_error;
            if (!open_library(source, old_file, again, again_error))
            {
                LOG_ERR("Module library '%s' cannot be loaded again either (%s); its modules are gone",
                        name.c_str(),
                        again_error.c_str());
                remove_copy(source, old_file);
                m_libraries.erase(m_libraries.begin() + static_cast<std::ptrdiff_t>(index));
                return false;
            }
            // Its write time stays the rebuild's, so the same build is not
            // tried again until the file changes once more.
            std::error_code ignored;
            again.write_time = std::filesystem::last_write_time(source, ignored);
            again.file_size = std::filesystem::file_size(source, ignored);
            m_libraries[index] = std::move(again);
        }

        const std::size_t restored = runtime::restore_module_objects(held);
        if (loaded)
        {
            LOG_INF("Module library '%s' reloaded from %s: %zu object(s) restored, %zu not",
                    name.c_str(),
                    core::os::path_to_utf8(fresh_file).c_str(),
                    restored,
                    held.objects.size() - restored + held.dropped);
        }
        return loaded;
    }

    std::size_t module_libraries::update(const runtime::engine_services* services)
    {
        if (!hot_reload_enabled() || (m_libraries.empty() && m_skipped.empty()))
        {
            m_reload_requested = false;
            return 0;
        }
        std::vector<std::size_t> due;
        const bool requested = m_reload_requested;
        if (requested)
        {
            m_reload_requested = false;
            // The libraries there now are reloaded; the ones the project
            // names that were skipped and exist now load for the first time,
            // after them.
            const std::size_t loaded_before = m_libraries.size();
            for (std::size_t i = 0; i < loaded_before; ++i)
            {
                // Libraries linked into the executable are not reloaded.
                if (m_libraries[i].handle.is_open())
                {
                    due.push_back(i);
                }
            }
        }
        else if (m_watch_files)
        {
            // The files are looked at a few times a second, not every frame.
            const auto now = std::chrono::steady_clock::now();
            if (now - m_last_check < k_check_interval)
            {
                return 0;
            }
            m_last_check = now;
            for (std::size_t i = 0; i < m_libraries.size(); ++i)
            {
                const library& candidate = m_libraries[i];
                if (!candidate.handle.is_open())
                {
                    continue;
                }
                const std::string key = core::os::path_to_utf8(candidate.source);
                std::error_code failure;
                const std::filesystem::file_time_type write_time =
                    std::filesystem::last_write_time(candidate.source, failure);
                const std::uintmax_t file_size = failure ? 0 : std::filesystem::file_size(candidate.source, failure);
                const auto pending = std::find_if(
                    m_pending.begin(), m_pending.end(), [&](const pending_change& seen) { return seen.source == key; });
                if (failure || (write_time == candidate.write_time && file_size == candidate.file_size))
                {
                    // Unchanged, or not there right now (a link may be
                    // writing it): nothing to do yet.
                    if (!failure && pending != m_pending.end())
                    {
                        m_pending.erase(pending);
                    }
                    continue;
                }
                if (pending == m_pending.end())
                {
                    m_pending.push_back(pending_change{key, write_time, file_size, now});
                }
                else if (pending->write_time != write_time || pending->file_size != file_size)
                {
                    *pending = pending_change{key, write_time, file_size, now};
                }
                else if (now - pending->since >= k_settle_time)
                {
                    m_pending.erase(pending);
                    due.push_back(i);
                }
            }
        }

        std::size_t reloaded = 0;
        // Last first: a library that cannot come back is erased, which
        // moves only the ones after it.
        for (auto it = due.rbegin(); it != due.rend(); ++it)
        {
            const std::string name = m_libraries[*it].name;
            std::string error;
            if (reload(*it, services, error))
            {
                ++reloaded;
            }
            else
            {
                LOG_ERR(
                    "Module library '%s' was not reloaded: %s; it keeps the build it had", name.c_str(), error.c_str());
            }
        }
        if (requested && !m_skipped.empty())
        {
            for (std::string& name : load_skipped())
            {
                m_loaded_late.push_back(std::move(name));
            }
        }
        return reloaded;
    }
} // namespace app
