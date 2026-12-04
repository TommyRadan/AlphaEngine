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
        // The same, as the std::type_info whose address says which image
        // holds it (forget_component_types).
        std::vector<const std::type_info*> type_infos;
        std::vector<core::type_key> keys;
        // Per id, the factory of its pools, the first binary's to name it.
        std::vector<runtime::detail::component_pool_factory> factories;
        // Per id, whether its type information was forgotten (its image
        // unloaded); the next binary to name the type hands its own.
        std::vector<bool> forgotten;
        std::unordered_map<core::type_key, uint32_t> ids;
    };

    component_type_table& table()
    {
        static component_type_table instance;
        return instance;
    }
} // namespace

uint32_t runtime::detail::register_component_type(const std::type_info& type, component_pool_factory make_pool)
{
    const core::type_key key = core::type_key_of(std::type_index{type});
    component_type_table& registered = table();
    const std::lock_guard<std::mutex> lock{registered.mutex};
    const auto [it, added] = registered.ids.try_emplace(key, static_cast<uint32_t>(registered.types.size()));
    if (added)
    {
        registered.types.emplace_back(type);
        registered.type_infos.push_back(&type);
        registered.keys.push_back(key);
        registered.factories.push_back(make_pool);
        registered.forgotten.push_back(false);
    }
    else if (registered.forgotten[it->second])
    {
        registered.types[it->second] = std::type_index{type};
        registered.type_infos[it->second] = &type;
        registered.factories[it->second] = make_pool;
        registered.forgotten[it->second] = false;
    }
    return it->second;
}

void* runtime::detail::make_component_pool(uint32_t type)
{
    component_pool_factory make_pool = nullptr;
    {
        component_type_table& registered = table();
        const std::lock_guard<std::mutex> lock{registered.mutex};
        make_pool = type < registered.factories.size() ? registered.factories[type] : nullptr;
    }
    return make_pool != nullptr ? make_pool() : nullptr;
}

std::type_index runtime::component_type_info(uint32_t id)
{
    component_type_table& registered = table();
    const std::lock_guard<std::mutex> lock{registered.mutex};
    return id < registered.types.size() ? registered.types[id] : std::type_index{typeid(void)};
}

const std::type_info& runtime::component_type_information(uint32_t id)
{
    component_type_table& registered = table();
    const std::lock_guard<std::mutex> lock{registered.mutex};
    return id < registered.type_infos.size() ? *registered.type_infos[id] : typeid(void);
}

std::size_t runtime::forget_component_types(const std::function<bool(const std::type_info&)>& owned)
{
    component_type_table& registered = table();
    const std::lock_guard<std::mutex> lock{registered.mutex};
    std::size_t count = 0;
    for (std::size_t id = 0; id < registered.types.size(); ++id)
    {
        if (!registered.forgotten[id] && owned && owned(*registered.type_infos[id]))
        {
            registered.types[id] = std::type_index{typeid(void)};
            registered.type_infos[id] = &typeid(void);
            registered.factories[id] = nullptr;
            registered.forgotten[id] = true;
            ++count;
        }
    }
    return count;
}

core::type_key runtime::component_type_key(uint32_t id)
{
    component_type_table& registered = table();
    const std::lock_guard<std::mutex> lock{registered.mutex};
    return id < registered.keys.size() ? registered.keys[id] : core::type_key{};
}
