// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/component.hpp>

#include <mutex>
#include <unordered_map>
#include <vector>

namespace
{
    // Every component type that has asked for an id, indexed by it, and
    // the ids by type key: the one table in the process, which every
    // binary's component_type_id reaches. Ids are handed out from
    // function-local statics, which may run on any thread, so the table is
    // guarded.
    struct component_type_table
    {
        std::mutex mutex;
        std::vector<std::type_index> types;
        std::vector<core::type_key> keys;
        std::unordered_map<core::type_key, uint32_t> ids;
    };

    component_type_table& table()
    {
        static component_type_table instance;
        return instance;
    }
} // namespace

uint32_t runtime::detail::register_component_type(std::type_index type)
{
    const core::type_key key = core::type_key_of(type);
    component_type_table& registered = table();
    const std::lock_guard<std::mutex> lock{registered.mutex};
    const auto [it, added] = registered.ids.try_emplace(key, static_cast<uint32_t>(registered.types.size()));
    if (added)
    {
        registered.types.push_back(type);
        registered.keys.push_back(key);
    }
    return it->second;
}

std::type_index runtime::component_type_info(uint32_t id)
{
    component_type_table& registered = table();
    const std::lock_guard<std::mutex> lock{registered.mutex};
    return id < registered.types.size() ? registered.types[id] : std::type_index{typeid(void)};
}

core::type_key runtime::component_type_key(uint32_t id)
{
    component_type_table& registered = table();
    const std::lock_guard<std::mutex> lock{registered.mutex};
    return id < registered.keys.size() ? registered.keys[id] : core::type_key{};
}
