// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_ai.cpp
 * @brief Registers the behaviour tree and state tree components.
 *
 * - @c "behavior_tree": the tree as an asset reference (a @c .btree.json)
 *   and whether it runs; its blackboard and running nodes are not saved.
 * - @c "state_tree": the tree as an asset reference (a @c .statetree.json)
 *   and whether it runs; its blackboard and active states are not saved.
 */

#include <runtime/components/component_types_areas.hpp>

#include <memory>
#include <optional>
#include <string>

#include <core/log.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/state_tree_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    // A behaviour tree field's value: the tree and the asset reference a
    // scene file saves for it.
    struct behavior_tree_asset
    {
        std::shared_ptr<const assets::behavior_tree> tree;
        std::string reference;
    };

    void register_behavior_tree(runtime::type_registry& registry)
    {
        using component = runtime::behavior_tree_component;
        registry.register_component<component>("behavior_tree")
            .field(
                "tree",
                [](const component& c) { return behavior_tree_asset{c.tree(), c.reference()}; },
                [](component& c, const behavior_tree_asset& value) { c.set_tree(value.tree, value.reference); },
                [](const behavior_tree_asset& value)
                { return value.tree != nullptr ? value.reference : std::string{}; },
                [](const std::string& reference,
                   const runtime::engine_services* services) -> std::optional<behavior_tree_asset>
                {
                    if (reference.empty())
                    {
                        return behavior_tree_asset{};
                    }
                    std::string error;
                    std::shared_ptr<const assets::behavior_tree> tree = runtime::ai::load_behavior_tree(
                        reference, services != nullptr ? services->asset_database : nullptr, &error);
                    if (tree == nullptr)
                    {
                        LOG_WRN("runtime::behavior_tree_component: %s", error.c_str());
                        return std::nullopt;
                    }
                    return behavior_tree_asset{std::move(tree), reference};
                })
            .asset("behavior_tree")
            .field("enabled", &component::enabled, &component::set_enabled);
    }
    // A state tree field's value: the tree and the asset reference a scene
    // file saves for it.
    struct state_tree_asset
    {
        std::shared_ptr<const assets::state_tree> tree;
        std::string reference;
    };

    void register_state_tree(runtime::type_registry& registry)
    {
        using component = runtime::state_tree_component;
        registry.register_component<component>("state_tree")
            .field(
                "tree",
                [](const component& c) { return state_tree_asset{c.tree(), c.reference()}; },
                [](component& c, const state_tree_asset& value) { c.set_tree(value.tree, value.reference); },
                [](const state_tree_asset& value) { return value.tree != nullptr ? value.reference : std::string{}; },
                [](const std::string& reference,
                   const runtime::engine_services* services) -> std::optional<state_tree_asset>
                {
                    if (reference.empty())
                    {
                        return state_tree_asset{};
                    }
                    std::string error;
                    std::shared_ptr<const assets::state_tree> tree = runtime::ai::load_state_tree(
                        reference, services != nullptr ? services->asset_database : nullptr, &error);
                    if (tree == nullptr)
                    {
                        LOG_WRN("runtime::state_tree_component: %s", error.c_str());
                        return std::nullopt;
                    }
                    return state_tree_asset{std::move(tree), reference};
                })
            .asset("state_tree")
            .field("enabled", &component::enabled, &component::set_enabled);
    }
} // namespace

void runtime::register_ai_component_types(type_registry& registry)
{
    register_behavior_tree(registry);
    register_state_tree(registry);
}
