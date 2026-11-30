// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/component.hpp>

#include <mutex>
#include <vector>

namespace
{
    // Every component type that has asked for an id, indexed by it. Ids are
    // handed out once per type from function-local statics, which may run on
    // any thread, so the table is guarded.
    std::mutex& registry_mutex()
    {
        static std::mutex mutex;
        return mutex;
    }

    std::vector<std::type_index>& registered_types()
    {
        static std::vector<std::type_index> types;
        return types;
    }
} // namespace

uint32_t runtime::detail::register_component_type(std::type_index type)
{
    const std::lock_guard<std::mutex> lock{registry_mutex()};
    std::vector<std::type_index>& types = registered_types();
    types.push_back(type);
    return static_cast<uint32_t>(types.size() - 1);
}

std::type_index runtime::component_type_info(uint32_t id)
{
    const std::lock_guard<std::mutex> lock{registry_mutex()};
    const std::vector<std::type_index>& types = registered_types();
    return id < types.size() ? types[id] : std::type_index{typeid(void)};
}
