// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_navigation.cpp
 * @brief Registers the navigation components (with the engine's physics).
 *
 * - @c "navmesh": the agent a scene's navigation mesh is built for and its
 *   voxel and tile sizes; @c "nav_agent": an agent's radius, height, speed,
 *   acceleration and whether it avoids the others (its destination is not
 *   saved), the agent type whose mesh it walks, the flags its paths keep
 *   and leave out and the costs it puts on areas; @c "nav_link": a link's
 *   end, radius, direction and area; @c "nav_area": a box's area, centre and
 *   half extents; @c "nav_volume": a flying volume's box, voxel size, agent
 *   radius and baked volume; an agent's @c flying.
 */

#include <runtime/components/component_types_areas.hpp>

#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <core/log.hpp>
#include <core/settings_parse.hpp>
#include <runtime/components/nav_agent_component.hpp>
#include <runtime/components/nav_area_component.hpp>
#include <runtime/components/nav_link_component.hpp>
#include <runtime/components/nav_volume_component.hpp>
#include <runtime/components/navmesh_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene_assets.hpp>

namespace
{
    // The names in @p text, apart by spaces or commas.
    std::vector<std::string> split_words(const std::string& text)
    {
        std::vector<std::string> words;
        std::string word;
        for (const char c : text)
        {
            if (c == ' ' || c == ',' || c == '\t')
            {
                if (!word.empty())
                {
                    words.push_back(std::move(word));
                    word.clear();
                }
                continue;
            }
            word += c;
        }
        if (!word.empty())
        {
            words.push_back(std::move(word));
        }
        return words;
    }

    std::string join_words(const std::vector<std::string>& words)
    {
        std::string text;
        for (const std::string& word : words)
        {
            text += text.empty() ? word : " " + word;
        }
        return text;
    }

    // An agent's area costs as @c "swamp=5 road=0.5", and back.
    std::string format_costs(const std::vector<std::pair<std::string, float>>& costs)
    {
        std::string text;
        for (const auto& [name, cost] : costs)
        {
            std::ostringstream entry;
            entry << name << '=' << cost;
            text += text.empty() ? entry.str() : " " + entry.str();
        }
        return text;
    }

    std::vector<std::pair<std::string, float>> parse_costs(const std::string& text)
    {
        std::vector<std::pair<std::string, float>> costs;
        for (const std::string& word : split_words(text))
        {
            const std::size_t equals = word.find('=');
            const std::optional<float> cost =
                equals == std::string::npos || equals == 0
                    ? std::nullopt
                    : core::parse_float(std::string_view{word}.substr(equals + 1), 0.0f, 1.0e6f);
            if (!cost.has_value())
            {
                LOG_WRN("runtime::nav_agent_component: area cost '%s' is not name=cost; it is ignored", word.c_str());
                continue;
            }
            costs.emplace_back(word.substr(0, equals), *cost);
        }
        return costs;
    }

    // A member of an agent's filter, read and written as text through it.
    void add_filter_field(runtime::type_builder<runtime::nav_agent_component>& type,
                          std::string name,
                          std::string (*read)(const runtime::navigation::query_filter&),
                          void (*write)(runtime::navigation::query_filter&, const std::string&))
    {
        type.field(
            std::move(name),
            [read](const runtime::nav_agent_component& agent) { return read(agent.filter()); },
            [write](runtime::nav_agent_component& agent, const std::string& value)
            {
                runtime::navigation::query_filter filter = agent.filter();
                write(filter, value);
                agent.set_filter(filter);
            });
    }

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
        using filter = runtime::navigation::query_filter;
        auto agent_type = registry.register_component<agent>("nav_agent");
        agent_type.field("radius", &agent::radius, &agent::set_radius)
            .field("height", &agent::height, &agent::set_height)
            .field("max_speed", &agent::max_speed, &agent::set_max_speed)
            .field("max_acceleration", &agent::max_acceleration, &agent::set_max_acceleration)
            .field("avoid_others", &agent::avoid_others, &agent::set_avoid_others)
            .field("flying", &agent::flying, &agent::set_flying);
        add_filter_field(
            agent_type,
            "agent_type",
            [](const filter& value) { return value.agent_type; },
            [](filter& value, const std::string& text) { value.agent_type = text; });
        add_filter_field(
            agent_type,
            "include_flags",
            [](const filter& value) { return join_words(value.include); },
            [](filter& value, const std::string& text) { value.include = split_words(text); });
        add_filter_field(
            agent_type,
            "exclude_flags",
            [](const filter& value) { return join_words(value.exclude); },
            [](filter& value, const std::string& text) { value.exclude = split_words(text); });
        add_filter_field(
            agent_type,
            "area_costs",
            [](const filter& value) { return format_costs(value.costs); },
            [](filter& value, const std::string& text) { value.costs = parse_costs(text); });

        using link = runtime::nav_link_component;
        registry.register_component<link>("nav_link")
            .field("end", &link::end)
            .field("radius", &link::radius)
            .field("bidirectional", &link::bidirectional)
            .field("area", &link::area);

        using volume = runtime::nav_volume_component;
        registry.register_component<volume>("nav_volume")
            .field("half_extents", &volume::half_extents, &volume::set_half_extents)
            .field("voxel_size", &volume::voxel_size, &volume::set_voxel_size)
            .field("agent_radius", &volume::agent_radius, &volume::set_agent_radius)
            .field(
                "baked",
                &volume::baked,
                &volume::set_baked,
                [](const std::shared_ptr<const runtime::baked_nav_volume>& baked)
                { return baked != nullptr ? baked->path : std::string{}; },
                [](const std::string& reference, const runtime::engine_services* services)
                    -> std::optional<std::shared_ptr<const runtime::baked_nav_volume>>
                {
                    if (reference.empty())
                    {
                        return std::shared_ptr<const runtime::baked_nav_volume>{};
                    }
                    std::string error;
                    std::shared_ptr<const runtime::baked_nav_volume> baked = runtime::load_baked_nav_volume(
                        reference, services != nullptr ? services->asset_database : nullptr, &error);
                    if (baked == nullptr)
                    {
                        LOG_WRN("runtime::nav_volume_component: baked volume '%s' was not read (%s); it is built",
                                reference.c_str(),
                                error.c_str());
                        return std::nullopt;
                    }
                    return baked;
                })
            .asset("navvolume");

        using area = runtime::nav_area_component;
        registry.register_component<area>("nav_area")
            .field("area", &area::area)
            .field("center", &area::center)
            .field("half_extents", &area::half_extents);
    }
} // namespace

void runtime::register_navigation_component_types(type_registry& registry)
{
    register_navigation(registry);
}
