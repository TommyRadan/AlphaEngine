// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file streaming_bindings.cpp
 * @brief The @c world table: the streamed world, its cells and their states
 *        (runtime/scripting/lua_behavior.hpp lists the API).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <span>
#include <string>

#include <assets/asset_database.hpp>
#include <assets/world_layout.hpp>
#include <assets/world_partition.hpp>
#include <core/math/dvec3.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/world_streaming.hpp>

namespace
{
    using runtime::scripting::raise;

    // The engine's world streamer; an error when the host has none.
    runtime::world_streamer& streamer_of(const runtime::script_host::state& host)
    {
        if (host.services == nullptr || host.services->world == nullptr)
        {
            raise("there is no world streamer to stream a world with");
        }
        return *host.services->world;
    }
} // namespace

void runtime::scripting::bind_world_streaming(script_host::state& host)
{
    const script_host::state* owner = &host;
    sol::table table = host.lua.create_named_table("world");
    // world.load(reference): loads the world file a GUID or path names, in place of any world, at the next update;
    // false, with an error logged, when it cannot be read or parsed.
    table["load"] = [owner](const std::string& reference) { return streamer_of(*owner).load_world(reference); };
    // world.partition(path): sorts the objects of the world file at path, under the loose content root, into its
    // cells and persistent level and writes them and the world (assets/world_partition.hpp); an error when there
    // is no loose content or it fails.
    table["partition"] = [owner](const std::string& path)
    {
        const assets::asset_database* database = owner->services != nullptr ? owner->services->asset_database : nullptr;
        if (database == nullptr || database->cooked())
        {
            raise("world.partition: there is no loose content to partition a world in");
        }
        std::string error;
        if (!assets::partition_world_file(database->root(), path, {}, &error))
        {
            raise("world.partition: " + error);
        }
    };
    // world.unload(): unloads the world's cells and persistent level at the next update.
    table["unload"] = [owner]() { streamer_of(*owner).unload_world(); };
    // world.loaded(): whether a world is loaded or asked for.
    table["loaded"] = [owner]() { return streamer_of(*owner).has_world(); };
    // world.add_source(position, radius, options): a source with no node at a world position, loading the cells
    // within radius on a grid without a loading range; options may give activation_radius (negative: activates
    // all it loads) and priority. Returns its id, which move_source, set_source and remove_source take.
    table["add_source"] = [owner](const core::math::dvec3& position, float radius, sol::optional<sol::table> options)
    {
        runtime::streaming_source_settings settings;
        settings.radius = radius;
        if (options)
        {
            settings.activation_radius = options->get_or("activation_radius", settings.activation_radius);
            settings.priority = options->get_or("priority", settings.priority);
        }
        return streamer_of(*owner).add_source(position, settings);
    };
    // world.move_source(id, position): moves a node-less source; false for an id that names none.
    table["move_source"] = [owner](runtime::streaming_source_id id, const core::math::dvec3& position)
    { return streamer_of(*owner).move_source(id, position); };
    // world.set_source(id, radius, options): gives a node-less source new settings, as add_source takes them.
    table["set_source"] = [owner](runtime::streaming_source_id id, float radius, sol::optional<sol::table> options)
    {
        runtime::streaming_source_settings settings;
        settings.radius = radius;
        if (options)
        {
            settings.activation_radius = options->get_or("activation_radius", settings.activation_radius);
            settings.priority = options->get_or("priority", settings.priority);
        }
        return streamer_of(*owner).set_source_settings(id, settings);
    };
    // world.remove_source(id): takes a node-less source away; false for an id that names none.
    table["remove_source"] = [owner](runtime::streaming_source_id id) { return streamer_of(*owner).remove_source(id); };
    // world.set_layer(name, state): sets a data layer of the world loaded or asked for to "unloaded", "loaded" or
    // "activated"; false for a layer it has not; an error for another state.
    table["set_layer"] = [owner](const std::string& name, const std::string& layer_state)
    {
        const std::optional<assets::data_layer_state> parsed = assets::parse_data_layer_state(layer_state);
        if (!parsed)
        {
            throw sol::error{"world.set_layer: '" + layer_state + R"(' is not "unloaded", "loaded" or "activated")"};
        }
        return streamer_of(*owner).set_layer_state(name, *parsed);
    };
    // world.layer(name): a data layer's state, "unloaded", "loaded" or "activated"; nil for a layer the world has not.
    table["layer"] = [owner](const std::string& name) -> std::optional<std::string>
    {
        const std::optional<assets::data_layer_state> found = streamer_of(*owner).layer_state(name);
        if (!found)
        {
            return std::nullopt;
        }
        return std::string{assets::to_string(*found)};
    };
    // world.cells(): every cell of the loaded world, in its order, as { name, grid, scene, state, activated, hlod,
    // gap, priority, min, max }: state reads "loaded" for a cell instantiated, activated or not.
    table["cells"] = [owner](sol::this_state state)
    {
        const runtime::world_streamer& streamer = streamer_of(*owner);
        sol::state_view lua{state};
        const assets::world_layout* layout = streamer.layout();
        const std::span<const runtime::cell_status> statuses = streamer.cells();
        const runtime::world_streaming_stats& stats = streamer.stats();
        const std::size_t count = layout != nullptr ? layout->cells.size() : 0;
        sol::table out = lua.create_table(static_cast<int>(count), 0);
        for (std::size_t index = 0; index < count; ++index)
        {
            const assets::world_cell& cell = layout->cells[index];
            sol::table entry = lua.create_table(0, 10);
            entry["name"] = cell.name;
            entry["grid"] = stats.grids.empty() ? std::string{} : stats.grids[statuses[index].grid].name;
            entry["scene"] = runtime::world_streamer::scene_name(cell).c_str();
            // A disabled cell and an activated one both read as "loaded", told apart by "activated".
            const bool activated = statuses[index].state == runtime::cell_state::activated;
            entry["state"] =
                std::string{runtime::to_string(activated ? runtime::cell_state::loaded : statuses[index].state)};
            entry["activated"] = activated;
            entry["hlod"] = std::string{runtime::to_string(statuses[index].hlod)};
            entry["gap"] = statuses[index].gap;
            entry["priority"] = statuses[index].priority;
            entry["min"] = cell.min;
            entry["max"] = cell.max;
            out[index + 1] = entry;
        }
        return out;
    };
    // world.stats(): what the streamer did, as { ms, peak_ms, loaded, activated, pending, hlods, peak_hlods,
    // peak_loaded, cells_loaded, cells_unloaded, sources, parts, parts_activated, hlod_nodes, grids }, grids holding
    // each grid's { name, ms, peak_ms, loaded, activated, pending, peak_loaded } in the world's order.
    table["stats"] = [owner](sol::this_state state)
    {
        const runtime::world_streaming_stats& stats = streamer_of(*owner).stats();
        sol::state_view lua{state};
        sol::table out = lua.create_table(0, 15);
        out["ms"] = stats.last_ms;
        out["peak_ms"] = stats.peak_ms;
        out["loaded"] = stats.loaded;
        out["activated"] = stats.activated;
        out["pending"] = stats.pending;
        out["hlods"] = stats.hlods;
        out["peak_hlods"] = stats.peak_hlods;
        out["peak_loaded"] = stats.peak_loaded;
        out["cells_loaded"] = stats.cells_loaded;
        out["cells_unloaded"] = stats.cells_unloaded;
        out["sources"] = stats.sources;
        out["parts"] = stats.parts;
        out["parts_activated"] = stats.parts_activated;
        out["hlod_nodes"] = stats.hlod_nodes;
        sol::table grids = lua.create_table(static_cast<int>(stats.grids.size()), 0);
        for (std::size_t index = 0; index < stats.grids.size(); ++index)
        {
            const runtime::grid_streaming_stats& grid = stats.grids[index];
            sol::table entry = lua.create_table(0, 7);
            entry["name"] = grid.name;
            entry["ms"] = grid.last_ms;
            entry["peak_ms"] = grid.peak_ms;
            entry["loaded"] = grid.loaded;
            entry["activated"] = grid.activated;
            entry["pending"] = grid.pending;
            entry["peak_loaded"] = grid.peak_loaded;
            grids[index + 1] = entry;
        }
        out["grids"] = grids;
        return out;
    };
}
