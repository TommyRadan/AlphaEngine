// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_navigation.cpp
 * @brief Registers the navigation components (with the engine's physics).
 *
 * - @c "navmesh": the agent a scene's navigation mesh is built for and its
 *   voxel and tile sizes; @c "nav_agent": an agent's radius, height, speed,
 *   acceleration and whether it avoids the others (its destination is not
 *   saved); @c "nav_link": a link's end, radius and direction.
 */

#include <runtime/components/component_types_areas.hpp>

#include <memory>
#include <optional>
#include <string>

#include <core/log.hpp>
#include <runtime/components/nav_agent_component.hpp>
#include <runtime/components/nav_link_component.hpp>
#include <runtime/components/navmesh_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    // A member of a navigation mesh's build settings, read and written through them.
    template<typename V>
    void add_navmesh_field(runtime::type_builder<runtime::navmesh_component>& type,
                           std::string name,
                           V assets::navmesh::build_settings::*member)
    {
        type.field(
            std::move(name),
            [member](const runtime::navmesh_component& mesh) { return mesh.settings().*member; },
            [member](runtime::navmesh_component& mesh, const V& value)
            {
                assets::navmesh::build_settings settings = mesh.settings();
                settings.*member = value;
                mesh.set_settings(settings);
            });
    }

    void register_navigation(runtime::type_registry& registry)
    {
        using assets::navmesh::build_settings;
        auto navmesh = registry.register_component<runtime::navmesh_component>("navmesh");
        add_navmesh_field(navmesh, "agent_radius", &build_settings::agent_radius);
        add_navmesh_field(navmesh, "agent_height", &build_settings::agent_height);
        add_navmesh_field(navmesh, "agent_max_climb", &build_settings::agent_max_climb);
        add_navmesh_field(navmesh, "agent_max_slope", &build_settings::agent_max_slope);
        add_navmesh_field(navmesh, "cell_size", &build_settings::cell_size);
        add_navmesh_field(navmesh, "cell_height", &build_settings::cell_height);
        add_navmesh_field(navmesh, "tile_size", &build_settings::tile_size);
        navmesh
            .field(
                "baked",
                &runtime::navmesh_component::baked,
                &runtime::navmesh_component::set_baked,
                [](const std::shared_ptr<const runtime::baked_navmesh>& baked)
                { return baked != nullptr ? baked->path : std::string{}; },
                [](const std::string& reference, const runtime::engine_services* services)
                    -> std::optional<std::shared_ptr<const runtime::baked_navmesh>>
                {
                    if (reference.empty())
                    {
                        return std::shared_ptr<const runtime::baked_navmesh>{};
                    }
                    std::string error;
                    std::shared_ptr<const runtime::baked_navmesh> baked = runtime::load_baked_navmesh(
                        reference, services != nullptr ? services->asset_database : nullptr, &error);
                    if (baked == nullptr)
                    {
                        LOG_WRN("runtime::navmesh_component: baked mesh '%s' was not read (%s); the mesh is built",
                                reference.c_str(),
                                error.c_str());
                        return std::nullopt;
                    }
                    return baked;
                })
            .asset("navmesh");

        using agent = runtime::nav_agent_component;
        registry.register_component<agent>("nav_agent")
            .field("radius", &agent::radius, &agent::set_radius)
            .field("height", &agent::height, &agent::set_height)
            .field("max_speed", &agent::max_speed, &agent::set_max_speed)
            .field("max_acceleration", &agent::max_acceleration, &agent::set_max_acceleration)
            .field("avoid_others", &agent::avoid_others, &agent::set_avoid_others);

        using link = runtime::nav_link_component;
        registry.register_component<link>("nav_link")
            .field("end", &link::end)
            .field("radius", &link::radius)
            .field("bidirectional", &link::bidirectional);
    }
} // namespace

void runtime::register_navigation_component_types(type_registry& registry)
{
    register_navigation(registry);
}
