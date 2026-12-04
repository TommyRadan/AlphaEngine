// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <app/project_modules.hpp>

#include <string>
#include <vector>

#include <core/log.hpp>

namespace app
{
    namespace
    {
        std::string join(const std::vector<std::string>& names)
        {
            std::string joined;
            for (const std::string& name : names)
            {
                joined += joined.empty() ? name : ", " + name;
            }
            return joined;
        }
    } // namespace

    std::optional<project_modules>
    resolve_project_modules(const project& value, const runtime::game_module_registry& modules, bool allow_missing)
    {
        project_modules result;
        for (const std::string& name : value.modules)
        {
            (modules.has(name) ? result.installed : result.skipped).push_back(name);
        }
        if (result.skipped.empty())
        {
            return result;
        }
        const std::string missing = join(result.skipped);
        const std::string available = join(modules.names());
        const char* has = available.empty() ? "none" : available.c_str();
        if (!allow_missing)
        {
            LOG_ERR("Project '%s' names game modules this executable does not have: %s (it has: %s)",
                    value.name.c_str(),
                    missing.c_str(),
                    has);
            return std::nullopt;
        }
        LOG_WRN("Project '%s' names game modules this executable does not have, which it skips: %s (it has: %s)",
                value.name.c_str(),
                missing.c_str(),
                has);
        return result;
    }

    project_modules split_skipped_modules(const std::vector<std::string>& skipped,
                                          const runtime::game_module_registry& modules)
    {
        project_modules result;
        for (const std::string& name : skipped)
        {
            (modules.has(name) ? result.installed : result.skipped).push_back(name);
        }
        return result;
    }
} // namespace app
