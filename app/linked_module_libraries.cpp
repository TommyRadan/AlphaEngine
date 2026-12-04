// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <app/linked_module_libraries.hpp>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace app
{
    namespace
    {
        struct linked_library
        {
            std::string name;
            alpha_game_module_library_entry entry;
        };

        // Constructed on first use, which may be a static initialiser of
        // the executable's.
        std::vector<linked_library>& linked_libraries()
        {
            static std::vector<linked_library> libraries;
            return libraries;
        }

        std::vector<linked_library>::iterator find_library(std::string_view name)
        {
            std::vector<linked_library>& libraries = linked_libraries();
            return std::find_if(libraries.begin(),
                                libraries.end(),
                                [name](const linked_library& library) { return library.name == name; });
        }
    } // namespace

    void link_module_library(std::string_view name, alpha_game_module_library_entry entry)
    {
        if (const auto found = find_library(name); found != linked_libraries().end())
        {
            found->entry = entry;
            return;
        }
        linked_libraries().push_back(linked_library{std::string{name}, entry});
    }

    void unlink_module_library(std::string_view name)
    {
        if (const auto found = find_library(name); found != linked_libraries().end())
        {
            linked_libraries().erase(found);
        }
    }

    alpha_game_module_library_entry linked_module_library(std::string_view name)
    {
        const auto found = find_library(name);
        return found != linked_libraries().end() ? found->entry : nullptr;
    }
} // namespace app
