// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <app/module_libraries.hpp>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <typeinfo>
#include <system_error>
#include <utility>

#include <alpha/version.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <runtime/component.hpp>
#include <runtime/game_module.hpp>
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

    bool module_libraries::load(const std::filesystem::path& file, std::string& error)
    {
        // Static initialisers of the library (its REFLECT_TYPES() blocks) run
        // as it opens, so what the registry holds is noted first. Reading it
        // also registers the engine's own types, which names their component
        // ids from the engine: a library that names one first would leave
        // the id's std::type_index in its unloaded image.
        const std::vector<std::string> types_before = registered_type_names();
        library loaded;
        loaded.file = file;
        if (!loaded.handle.open(file))
        {
            error = "cannot be loaded: " + loaded.handle.last_error();
            return false;
        }
        loaded.types = added_since(types_before, registered_type_names());

        const auto refuse = [&](std::string reason)
        {
            error = std::move(reason);
            unload(loaded);
            return false;
        };

        // The loader hands back a data pointer; the entry point is a function.
        const auto entry = reinterpret_cast<alpha_game_module_library_entry>( // NOLINT(*-reinterpret-cast)
            loaded.handle.symbol(runtime::game_module_library_entry_name));
        if (entry == nullptr)
        {
            return refuse(std::string{"is not a game module library: it exports no "} +
                          runtime::game_module_library_entry_name);
        }
        const alpha_game_module_library* descriptor = entry();
        if (descriptor == nullptr)
        {
            return refuse("its entry point returned no descriptor");
        }
        if (std::string reason = check_module_library(*descriptor); !reason.empty())
        {
            return refuse("is refused: " + reason);
        }
        loaded.name = descriptor->name != nullptr ? descriptor->name : core::os::path_to_utf8(file.stem());

        const std::vector<std::string> modules_before = m_registry->names();
        const std::vector<std::string> types_before_registration = registered_type_names();
        descriptor->register_modules(*m_registry);
        loaded.modules = added_since(modules_before, m_registry->names());
        for (std::string& type : added_since(types_before_registration, registered_type_names()))
        {
            loaded.types.push_back(std::move(type));
        }

        std::string module_names;
        for (const std::string& module : loaded.modules)
        {
            module_names += module_names.empty() ? module : ", " + module;
        }
        LOG_INF("Module library '%s' loaded from %s: modules [%s], %zu reflected type(s)",
                loaded.name.c_str(),
                core::os::path_to_utf8(file).c_str(),
                module_names.c_str(),
                loaded.types.size());
        m_libraries.push_back(std::move(loaded));
        return true;
    }

    bool module_libraries::load_project(const project& value,
                                        const std::filesystem::path& executable_directory,
                                        std::string& error)
    {
        for (const std::string& name : value.module_libraries)
        {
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
                return false;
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
                return false;
            }
        }
        return true;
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

    void module_libraries::unload(library& loaded) noexcept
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
        loaded.handle.close();
    }
} // namespace app
