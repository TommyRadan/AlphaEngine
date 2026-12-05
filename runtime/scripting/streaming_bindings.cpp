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

#include <assets/world_layout.hpp>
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
    // world.unload(): unloads the world's cells and persistent level at the next update.
    table["unload"] = [owner]() { streamer_of(*owner).unload_world(); };
    // world.loaded(): whether a world is loaded or asked for.
    table["loaded"] = [owner]() { return streamer_of(*owner).has_world(); };
    // world.cells(): every cell of the loaded world, in its order, as { name, scene, state, hlod, gap, min, max }.
    table["cells"] = [owner](sol::this_state state)
    {
        const runtime::world_streamer& streamer = streamer_of(*owner);
        sol::state_view lua{state};
        const assets::world_layout* layout = streamer.layout();
        const std::span<const runtime::cell_status> statuses = streamer.cells();
        const std::size_t count = layout != nullptr ? layout->cells.size() : 0;
        sol::table out = lua.create_table(static_cast<int>(count), 0);
        for (std::size_t index = 0; index < count; ++index)
        {
            const assets::world_cell& cell = layout->cells[index];
            sol::table entry = lua.create_table(0, 7);
            entry["name"] = cell.name;
            entry["scene"] = runtime::world_streamer::scene_name(cell).c_str();
            entry["state"] = std::string{runtime::to_string(statuses[index].state)};
            entry["hlod"] = std::string{runtime::to_string(statuses[index].hlod)};
            entry["gap"] = statuses[index].gap;
            entry["min"] = cell.min;
            entry["max"] = cell.max;
            out[index + 1] = entry;
        }
        return out;
    };
    // world.stats(): what the streamer did, as { ms, peak_ms, loaded, pending, hlods, peak_hlods, peak_loaded,
    // cells_loaded, cells_unloaded }.
    table["stats"] = [owner](sol::this_state state)
    {
        const runtime::world_streaming_stats& stats = streamer_of(*owner).stats();
        sol::state_view lua{state};
        sol::table out = lua.create_table(0, 9);
        out["ms"] = stats.last_ms;
        out["peak_ms"] = stats.peak_ms;
        out["loaded"] = stats.loaded;
        out["pending"] = stats.pending;
        out["hlods"] = stats.hlods;
        out["peak_hlods"] = stats.peak_hlods;
        out["peak_loaded"] = stats.peak_loaded;
        out["cells_loaded"] = stats.cells_loaded;
        out["cells_unloaded"] = stats.cells_unloaded;
        return out;
    };
}
