// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/game_module.hpp>

#include <algorithm>
#include <utility>

#include <core/log.hpp>

bool runtime::game_module_registry::add(std::string name, game_module_bootstrap bootstrap)
{
    if (name.empty() || bootstrap == nullptr)
    {
        LOG_WRN("game modules: a module needs a name and a bootstrap; '%s' not added", name.c_str());
        return false;
    }
    if (find(name) != nullptr)
    {
        LOG_WRN("game modules: a module named '%s' is already added; the second is not", name.c_str());
        return false;
    }
    m_modules.push_back(entry{std::move(name), bootstrap});
    return true;
}

bool runtime::game_module_registry::remove(std::string_view name)
{
    const auto found =
        std::find_if(m_modules.begin(), m_modules.end(), [name](const entry& module) { return module.name == name; });
    if (found == m_modules.end())
    {
        return false;
    }
    m_modules.erase(found);
    return true;
}

bool runtime::game_module_registry::has(std::string_view name) const noexcept
{
    return find(name) != nullptr;
}

std::vector<std::string> runtime::game_module_registry::names() const
{
    std::vector<std::string> names;
    names.reserve(m_modules.size());
    for (const entry& module : m_modules)
    {
        names.push_back(module.name);
    }
    return names;
}

bool runtime::game_module_registry::install(std::string_view name, scene& scene, const engine_services& services) const
{
    const entry* found = find(name);
    if (found == nullptr)
    {
        return false;
    }
    // Copied out, so the bootstrap stays callable even if it were to add a
    // module to this registry.
    const game_module_bootstrap bootstrap = found->bootstrap;
    LOG_INF("Installing game module: %.*s", static_cast<int>(name.size()), name.data());
    bootstrap(scene, services);
    return true;
}

const runtime::game_module_registry::entry* runtime::game_module_registry::find(std::string_view name) const noexcept
{
    for (const entry& module : m_modules)
    {
        if (module.name == name)
        {
            return &module;
        }
    }
    return nullptr;
}
