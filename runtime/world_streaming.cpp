// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "world"

#include <runtime/world_streaming.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <assets/scene_objects.hpp>
#include <core/event_engine.hpp>
#include <core/guid.hpp>
#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/streaming_source_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/save_game.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/scene_state.hpp>

namespace
{
    namespace math = core::math;
    using clock = std::chrono::steady_clock;

    // What a parse job hands back, shared with it so a cell dropped meanwhile leaves it nothing to touch.
    struct parse_slot
    {
        std::atomic<bool> done{false};
        std::optional<runtime::scene_document> document;
        std::string error;
    };

    // One source: where it is, how far around it cells load on a grid without a range of its own, and how far
    // they activate on a grid without an activation range (negative: as far as they load).
    struct source
    {
        math::dvec3 position{};
        float radius{0.0f};
        float activation{-1.0f};
        std::int32_t priority{0};
    };

    // Whether cell @p a goes before cell @p b among those wanted: the higher priority, then the nearer.
    bool wanted_before(const runtime::cell_status& a, const runtime::cell_status& b) noexcept
    {
        return a.priority != b.priority ? a.priority > b.priority : a.gap < b.gap;
    }

    // How far @p point lies from the box [@p min, @p max]; 0 inside it. Measured in doubles and given as a float,
    // so a source far from the origin measures as one near it.
    float distance_to_box(const math::dvec3& point, const math::dvec3& min, const math::dvec3& max) noexcept
    {
        const math::dvec3 nearest{
            std::clamp(point.x, min.x, max.x), std::clamp(point.y, min.y, max.y), std::clamp(point.z, min.z, max.z)};
        return math::length(math::vec3{point - nearest});
    }

    // Which slot of a cell a log line names: the cell's own, its HLOD's, or (from 0) one of its parts'.
    constexpr int k_cell_slot = -1;
    constexpr int k_hlod_slot = -2;
    constexpr int k_node_slot = -3; // a coarser level's HLOD, its index a node's

    double milliseconds_since(clock::time_point start) noexcept
    {
        return std::chrono::duration<double, std::milli>(clock::now() - start).count();
    }
} // namespace

std::string_view runtime::to_string(cell_state state) noexcept
{
    switch (state)
    {
    case cell_state::unloaded:
        return "unloaded";
    case cell_state::reading:
        return "reading";
    case cell_state::parsing:
        return "parsing";
    case cell_state::ready:
        return "ready";
    case cell_state::loaded:
        return "loaded";
    case cell_state::activated:
        return "activated";
    case cell_state::failed:
        return "failed";
    }
    return {};
}

// A world asked for: its layout, the world file it came from (empty for a layout in memory), and the differences
// a save restores into its persistent level and cells.
struct runtime::saved_world::request
{
    // A difference a scene holds against its file (runtime/save_game.hpp), with the game data version it was
    // written in.
    struct kept_state
    {
        std::string state;
        std::int64_t game_version{1};
    };

    assets::world_layout layout;
    std::string reference;
    // The file @c reference resolves to, normalised (empty for a layout in memory): what tells the same world,
    // however its reference is spelled (a GUID, a path with "./").
    std::string source_file;
    std::optional<kept_state> persistent;
    std::unordered_map<std::string, kept_state> cells;
    // Whether the persistent level is made the active scene as it loads.
    bool persistent_active{false};
    // Whether the differences of the same world, loaded when this one starts, go over to it.
    bool carry{false};
    // The data layers' states it starts with, by name, in place of their initial states.
    std::unordered_map<std::string, assets::data_layer_state> layers;
    // The layers a game set while the world was asked for and not yet started: each is announced once it has
    // settled, as a layer set on the loaded world is.
    std::set<std::string> layers_set;
};

runtime::saved_world::saved_world(std::unique_ptr<request> held) noexcept : m_request{std::move(held)} {}

runtime::saved_world::saved_world(saved_world&& other) noexcept = default;

runtime::saved_world& runtime::saved_world::operator=(saved_world&& other) noexcept = default;

runtime::saved_world::~saved_world() = default;

struct runtime::world_streamer::state
{
    // One scene file on its way in or loaded: a cell's own, or its HLOD's. Its state is the cell status's
    // matching field.
    struct load_slot
    {
        core::io_ticket ticket;
        std::shared_ptr<parse_slot> parse;
        core::string_id scene;
        std::filesystem::path path;
    };

    // One of a cell's parts of a set of data layers: its scene file on its way in or loaded, where it stands, the
    // layers of its set (indices into the layout's data layers) and the name its kept difference goes by.
    struct part_work
    {
        load_slot slot;
        cell_state state{cell_state::unloaded};
        std::vector<std::size_t> layers;
        std::string key;
    };

    // What the main thread keeps of one cell besides its status.
    struct cell_work
    {
        load_slot cell;
        load_slot hlod;
        std::vector<part_work> parts;
    };

    state(scene_manager& scene_set, core::async_io& reader, core::job_pool& workers)
        : scenes{scene_set}, io{reader}, jobs{workers}
    {
    }

    scene_manager& scenes;
    core::async_io& io;
    core::job_pool& jobs;
    const assets::asset_database* database{nullptr};

    using kept_state = saved_world::request::kept_state;
    using world_request = saved_world::request;

    // The world asked for, applied at the next update, and whether an unload was asked for.
    std::optional<world_request> requested;
    bool unload_requested{false};

    // The loaded world's file as its reference names it and as it resolves (both empty for a layout in memory),
    // and the difference each cell held as it unloaded (or as a save restored it), by cell name, applied as the
    // cell loads again.
    std::string reference;
    std::string source_file;
    std::unordered_map<std::string, kept_state> cell_states;

    std::optional<assets::world_layout> layout;
    // The layout's grids with their defaults filled in (assets::resolved_grids), and each grid's cells, in the
    // layout's order.
    std::vector<assets::world_grid> grids;
    std::vector<std::vector<std::size_t>> grid_cells;
    // Whether the last update found any source: without one, the cells stay as they are.
    bool has_sources{false};
    // The sources with no node, which outlive the worlds they stream, and the id the next one gets.
    struct free_source
    {
        streaming_source_id id{0};
        math::dvec3 position{};
        streaming_source_settings settings{};
    };
    std::vector<free_source> free_sources;
    streaming_source_id next_source_id{1};
    // Per cell, whether neither its grid nor any source gives an activation range, so that it runs whenever it is
    // loaded, as every cell of a world without activation ranges does.
    std::vector<bool> activates_on_load;
    // Per cell, whether it waited an update to unload for its HLOD, not yet read, so that it waits only once: by
    // then stream_hlods has started that read, or will not.
    std::vector<bool> hlod_waited;
    core::string_id persistent_scene;
    std::vector<cell_status> statuses;
    std::vector<cell_work> work;
    // What an update asks of a node (plan_nodes): nothing; to stand for its region; to open into the level below,
    // which stands for it; or to stay as it is, under a node that stands for its region but is not yet ready.
    enum class node_role : std::uint8_t
    {
        none,
        chosen,
        opened,
        kept,
    };
    // An HLOD of a level above the cells' own (assets::world_hlod_node): its scene on its way in or loaded, where it
    // stands, the cells it covers (indices into the layout's), the nodes of the level below it covers, the node of
    // the level above that covers it, how far the nearest source is from its box, what this update asks of it, and
    // whether it is drawn now.
    struct node_work
    {
        load_slot slot;
        cell_state state{cell_state::unloaded};
        std::uint32_t level{1};
        std::vector<std::size_t> cells;
        std::vector<std::size_t> children;
        std::size_t parent{std::numeric_limits<std::size_t>::max()};
        float distance{std::numeric_limits<float>::infinity()};
        node_role role{node_role::none};
        bool drawn{false};
    };
    std::vector<node_work> nodes;
    // What the nodes ask of each cell's HLOD this update: nothing more than its distance asks; to be loaded,
    // standing for its cell under a node that opened; or to stay as it is, under a node not yet ready.
    enum class cell_need : std::uint8_t
    {
        none,
        needed,
        kept,
    };
    std::vector<cell_need> cell_needs;
    // Each data layer's state, in the layout's order, and whether it was set since it last settled.
    std::vector<assets::data_layer_state> layer_states;
    std::vector<bool> layer_unsettled;
    world_streaming_stats stats;

    // The path the scene file @p reference names reads from: by GUID through the database, else as it is.
    std::optional<std::filesystem::path> resolve(const std::string& reference) const
    {
        if (const std::optional<core::guid> id = core::guid::parse(reference))
        {
            if (database == nullptr)
            {
                return std::nullopt;
            }
            const std::optional<std::string> path = database->path_of(*id);
            if (!path)
            {
                return std::nullopt;
            }
            return core::os::utf8_path(*path);
        }
        return core::os::utf8_path(reference);
    }

    // A cell's scene instantiated, enabled or not.
    static bool instantiated(cell_state state) noexcept
    {
        return state == cell_state::loaded || state == cell_state::activated;
    }

    // A scene file on its way in: its read or parse under way, or parsed and waiting.
    static bool in_flight(cell_state state) noexcept
    {
        return state == cell_state::reading || state == cell_state::parsing || state == cell_state::ready;
    }

    // Drops what @p slot has on its way in: its read cancelled, its parse left to finish into nothing.
    static void drop(load_slot& slot, cell_state& state)
    {
        if (slot.ticket.valid())
        {
            slot.ticket.cancel();
        }
        slot.ticket = {};
        slot.parse.reset();
        state = cell_state::unloaded;
    }

    // Unloads the scene @p slot loaded, if it is still there.
    void unload(load_slot& slot, cell_state& state)
    {
        if (scenes.find(slot.scene) != nullptr)
        {
            scenes.unload(slot.scene);
        }
        state = cell_state::unloaded;
    }

    // How the log names cell @p index's scene file, its HLOD's or a part's (@p which: k_cell_slot, k_hlod_slot or
    // the part's index); built only for a line it logs.
    std::string label(std::size_t index, int which) const
    {
        if (which == k_node_slot)
        {
            return "the level " + std::to_string(nodes[index].level) + " HLOD " + layout->hlod_nodes[index].hlod;
        }
        const assets::world_cell& cell = layout->cells[index];
        if (which >= 0)
        {
            return "the part " + cell.parts[static_cast<std::size_t>(which)].layers + " of cell '" + cell.name + "'";
        }
        return (which == k_hlod_slot ? "the HLOD of cell '" : "cell '") + cell.name + "'";
    }

    // Starts reading the scene file @p reference names into @p slot, of cell @p index (@p which, as for label).
    // A cell of parts alone names no scene file: its own scene is empty, ready at once.
    void start_read(load_slot& slot, cell_state& state, const std::string& reference, std::size_t index, int which)
    {
        if (reference.empty())
        {
            slot.parse = std::make_shared<parse_slot>();
            slot.parse->document.emplace();
            slot.parse->done.store(true, std::memory_order_release);
            state = cell_state::ready;
            return;
        }
        const std::optional<std::filesystem::path> path = resolve(reference);
        if (!path)
        {
            LOG_ERR("world: %s names the scene '%s', which the asset database does not know",
                    label(index, which).c_str(),
                    reference.c_str());
            state = cell_state::failed;
            return;
        }
        slot.path = *path;
        slot.ticket = io.read({.path = *path});
        state = cell_state::reading;
    }

    // Moves @p slot's read or parse along: a read file goes to the job pool to parse, a parsed one is ready.
    void advance(load_slot& slot, cell_state& state, std::size_t index, int which)
    {
        if (state == cell_state::reading && slot.ticket.ready())
        {
            if (slot.ticket.status() != core::io_status::done)
            {
                LOG_ERR("world: %s could not be read: %s", label(index, which).c_str(), slot.ticket.error().c_str());
                slot.ticket = {};
                state = cell_state::failed;
                return;
            }
            auto parsed = std::make_shared<parse_slot>();
            slot.parse = parsed;
            jobs.dispatch(
                [parsed, path = slot.path, bytes = std::make_shared<std::vector<std::byte>>(slot.ticket.take_bytes())]
                {
                    const std::string_view text{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
                    // A cell of the split form reads its object files here,
                    // on the job, as it joins them.
                    parsed->document = assets::is_split_scene(text) ? scene_document::read(path, &parsed->error)
                                                                    : scene_document::parse(text, &parsed->error);
                    parsed->done.store(true, std::memory_order_release);
                });
            slot.ticket = {};
            state = cell_state::parsing;
        }
        else if (state == cell_state::parsing && slot.parse->done.load(std::memory_order_acquire))
        {
            if (slot.parse->document)
            {
                state = cell_state::ready;
                return;
            }
            LOG_ERR("world: %s could not be parsed: %s", label(index, which).c_str(), slot.parse->error.c_str());
            slot.parse.reset();
            state = cell_state::failed;
        }
    }

    // Instantiates @p slot's parsed scene file as its additive scene. A cell's scene remembers its file, as a level
    // does; an HLOD's does not, so a save game, which saves the scenes loaded from files, leaves it out.
    scene& instantiate_slot(load_slot& slot, cell_state& state, bool from_file)
    {
        PROFILE_SCOPE("world_streaming: instantiate");
        scene& target = scenes.load(slot.scene, load_mode::additive);
        if (from_file && !slot.path.empty())
        {
            target.set_source_path(slot.path);
        }
        instantiate(*slot.parse->document, target.root);
        slot.parse.reset();
        state = cell_state::loaded;
        return target;
    }

    // Whether cell @p index can draw an HLOD: the cooked world names one and gives a distance to draw it at.
    bool has_hlod(std::size_t index) const
    {
        return !layout->cells[index].hlod.empty() && layout->streaming.hlod_distance > 0.0f;
    }

    void clear_world()
    {
        if (!layout)
        {
            return;
        }
        for (std::size_t index = 0; index < work.size(); ++index)
        {
            for (auto [slot, state] : {std::pair{&work[index].cell, &statuses[index].state},
                                       std::pair{&work[index].hlod, &statuses[index].hlod}})
            {
                if (instantiated(*state))
                {
                    unload(*slot, *state);
                }
                drop(*slot, *state);
            }
            for (part_work& part : work[index].parts)
            {
                if (instantiated(part.state))
                {
                    unload(part.slot, part.state);
                }
                drop(part.slot, part.state);
            }
        }
        if (!persistent_scene.empty() && scenes.find(persistent_scene) != nullptr)
        {
            scenes.unload(persistent_scene);
        }
        persistent_scene = {};
        layout.reset();
        grids.clear();
        grid_cells.clear();
        activates_on_load.clear();
        hlod_waited.clear();
        statuses.clear();
        work.clear();
        for (node_work& node : nodes)
        {
            if (instantiated(node.state))
            {
                unload(node.slot, node.state);
            }
            drop(node.slot, node.state);
        }
        nodes.clear();
        layer_states.clear();
        layer_unsettled.clear();
        stats = {};
        reference.clear();
        source_file.clear();
        cell_states.clear();
    }

    // The normalised form of @p path, the file a world reference resolves to.
    static std::string source_file_of(const std::filesystem::path& path)
    {
        return core::os::generic_path_to_utf8(path.lexically_normal());
    }

    // Whether a world is loaded and still whole: its persistent level not taken by a single-mode load elsewhere,
    // which ends the world once the next update notices.
    bool world_intact() const
    {
        return layout.has_value() && (persistent_scene.empty() || scenes.find(persistent_scene) != nullptr);
    }

    // The game data version a difference kept now is written in: the save games', or 1 without them.
    std::int64_t game_version() const
    {
        const engine_services* services = scenes.services();
        return services != nullptr && services->saves != nullptr ? services->saves->game_version() : 1;
    }

    // @p kept as a save's entry, written in the game data version @p written: its own version beside it when that
    // differs (a cell's difference kept since an older save was restored, its cell not visited since).
    static nlohmann::json saved_entry(const kept_state& kept, std::int64_t written)
    {
        nlohmann::json entry = nlohmann::json::parse(kept.state);
        if (kept.game_version != written)
        {
            entry["game_version"] = kept.game_version;
        }
        return entry;
    }

    // A save's entry @p entry, of a save written in the game data version @p written, as a kept difference.
    static kept_state kept_entry(nlohmann::json entry, std::int64_t written)
    {
        kept_state kept{.game_version = written};
        if (const auto version = entry.find("game_version"); version != entry.end())
        {
            kept.game_version = version->get<std::int64_t>();
            entry.erase(version);
        }
        kept.state = entry.dump();
        return kept;
    }

    // Hands @p next, the same world loaded again, the differences the loaded world holds: each cell's, live for
    // a loaded one, and its persistent level's, its own differences taking precedence.
    void carry_differences(world_request& next)
    {
        for (std::size_t index = 0; index < statuses.size(); ++index)
        {
            if (instantiated(statuses[index].state))
            {
                keep_cell_state(index);
            }
            for (const part_work& part : work[index].parts)
            {
                if (instantiated(part.state))
                {
                    keep_scene_state(part.slot.scene, part.key);
                }
            }
        }
        for (auto& [name, kept] : cell_states)
        {
            next.cells.try_emplace(name, std::move(kept));
        }
        for (std::size_t layer = 0; layer < layer_states.size(); ++layer)
        {
            next.layers.try_emplace(layout->data_layers[layer].name, layer_states[layer]);
        }
        scene* level = persistent_scene.empty() ? nullptr : scenes.find(persistent_scene);
        if (level == nullptr || next.persistent)
        {
            return;
        }
        if (std::optional<std::string> held = capture_scene_state(*level))
        {
            next.persistent = kept_state{std::move(*held), game_version()};
        }
        next.persistent_active = next.persistent_active || level == &scenes.active_scene();
    }

    void start_world(world_request request)
    {
        clear_world();
        assets::world_layout next = std::move(request.layout);
        if (!next.persistent_level.empty())
        {
            if (scene* level = load_scene_reference(scenes, next.persistent_level, true))
            {
                persistent_scene = scenes.name_of(*level);
                if (request.persistent)
                {
                    apply_scene_state(*level, request.persistent->state, request.persistent->game_version);
                }
                if (request.persistent_active)
                {
                    scenes.set_active_scene(*level);
                }
            }
        }
        reference = std::move(request.reference);
        source_file = std::move(request.source_file);
        cell_states = std::move(request.cells);
        for (auto kept = cell_states.begin(); kept != cell_states.end();)
        {
            // A cell's by its name, a part's by "<cell>:<layers>".
            const bool known =
                std::any_of(next.cells.begin(),
                            next.cells.end(),
                            [&kept](const assets::world_cell& cell)
                            {
                                if (cell.name == kept->first)
                                {
                                    return true;
                                }
                                return std::any_of(cell.parts.begin(),
                                                   cell.parts.end(),
                                                   [&](const assets::world_cell_part& part)
                                                   { return cell.name + ":" + part.layers == kept->first; });
                            });
            if (known)
            {
                ++kept;
                continue;
            }
            LOG_WRN("world: the world has no cell '%s'; the state kept for it is dropped", kept->first.c_str());
            kept = cell_states.erase(kept);
        }
        statuses.assign(next.cells.size(), cell_status{});
        work.assign(next.cells.size(), cell_work{});
        grids = assets::resolved_grids(next);
        grid_cells.assign(grids.size(), {});
        stats.grids.assign(grids.size(), grid_streaming_stats{});
        for (std::size_t index = 0; index < grids.size(); ++index)
        {
            stats.grids[index].name = grids[index].name;
        }
        for (std::size_t index = 0; index < next.cells.size(); ++index)
        {
            work[index].cell.scene = world_streamer::scene_name(next.cells[index]);
            work[index].hlod.scene = world_streamer::hlod_scene_name(next.cells[index]);
            for (const assets::world_cell_part& made : next.cells[index].parts)
            {
                part_work part;
                part.slot.scene = world_streamer::part_scene_name(next.cells[index], made.layers);
                part.key = next.cells[index].name + ":" + made.layers;
                for (const std::string& name : assets::layer_set_names(made.layers))
                {
                    for (std::size_t layer = 0; layer < next.data_layers.size(); ++layer)
                    {
                        if (next.data_layers[layer].name == name)
                        {
                            part.layers.push_back(layer);
                        }
                    }
                }
                work[index].parts.push_back(std::move(part));
            }
            std::optional<std::size_t> grid = assets::grid_index(grids, next.cells[index]);
            if (!grid)
            {
                LOG_WRN("world: the cell '%s' names the grid '%s', which the world has not; it streams on '%s'",
                        next.cells[index].name.c_str(),
                        next.cells[index].grid.c_str(),
                        grids.front().name.c_str());
                grid = 0;
            }
            statuses[index].grid = static_cast<std::uint32_t>(*grid);
            grid_cells[*grid].push_back(index);
        }
        layer_states.clear();
        for (const assets::world_data_layer& layer : next.data_layers)
        {
            const auto asked = request.layers.find(layer.name);
            layer_states.push_back(asked != request.layers.end() ? asked->second : layer.initial_state);
        }
        layer_unsettled.assign(layer_states.size(), false);
        for (std::size_t layer = 0; layer < next.data_layers.size(); ++layer)
        {
            layer_unsettled[layer] = request.layers_set.contains(next.data_layers[layer].name);
        }
        for (const auto& [name, asked] : request.layers)
        {
            if (std::none_of(next.data_layers.begin(),
                             next.data_layers.end(),
                             [&name](const assets::world_data_layer& layer) { return layer.name == name; }))
            {
                LOG_WRN("world: the world has no data layer '%s'; the state kept for it is dropped", name.c_str());
            }
        }
        LOG_INF("world: streaming %zu cells on %zu grids", next.cells.size(), grids.size());
        layout = std::move(next);
        nodes.clear();
        // A layout handed in memory is held to what a parsed one is: its levels farther each than the one before,
        // the first beyond the HLOD distance, and each node of one of them.
        const std::vector<float>& levels = layout->streaming.hlod_levels;
        bool levels_valid = levels.empty() || layout->streaming.hlod_distance > 0.0f;
        for (std::size_t level = 0; level < levels.size(); ++level)
        {
            levels_valid =
                levels_valid && levels[level] > (level == 0 ? layout->streaming.hlod_distance : levels[level - 1]);
        }
        if (!levels_valid)
        {
            LOG_ERR("world: the HLOD levels are not each farther than the one before, the first beyond the HLOD "
                    "distance; no coarser level is drawn");
            layout->streaming.hlod_levels.clear();
        }
        // A node of no level the world has, or naming no HLOD scene, which would stand for its cells with nothing.
        const auto unusable = [this](const assets::world_hlod_node& node)
        { return node.level < 1 || node.level > layout->streaming.hlod_levels.size() || node.hlod.empty(); };
        const std::size_t invalid_nodes =
            static_cast<std::size_t>(std::count_if(layout->hlod_nodes.begin(), layout->hlod_nodes.end(), unusable));
        if (invalid_nodes > 0)
        {
            LOG_ERR(
                "world: %zu HLOD nodes are of no level from 1 to the world's %zu or name no HLOD; they are left out",
                invalid_nodes,
                layout->streaming.hlod_levels.size());
            std::erase_if(layout->hlod_nodes, unusable);
        }
        std::unordered_map<std::string, std::size_t> cell_index;
        for (std::size_t index = 0; index < layout->cells.size(); ++index)
        {
            cell_index.emplace(layout->cells[index].name, index);
        }
        for (std::size_t index = 0; index < layout->hlod_nodes.size(); ++index)
        {
            const assets::world_hlod_node& source = layout->hlod_nodes[index];
            node_work node;
            node.level = source.level;
            node.slot.scene =
                core::string_id{"world:hlod" + std::to_string(source.level) + ":" + std::to_string(index)};
            for (const std::string& name : source.cells)
            {
                if (const auto found = cell_index.find(name); found != cell_index.end())
                {
                    node.cells.push_back(found->second);
                }
            }
            nodes.push_back(std::move(node));
        }
        // A node's children: the nodes a level down whose cells it covers, found through the node of each level
        // that covers each cell.
        std::map<std::pair<std::uint32_t, std::size_t>, std::size_t> owner;
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            for (const std::size_t cell : nodes[index].cells)
            {
                owner.emplace(std::pair{nodes[index].level, cell}, index);
            }
        }
        for (std::size_t child = 0; child < nodes.size(); ++child)
        {
            if (nodes[child].cells.empty())
            {
                continue;
            }
            const auto found = owner.find(std::pair{nodes[child].level + 1, nodes[child].cells.front()});
            if (found != owner.end() && layout->hlod_nodes[found->second].grid == layout->hlod_nodes[child].grid)
            {
                nodes[child].parent = found->second;
                nodes[found->second].children.push_back(child);
            }
        }
        cell_needs.assign(layout->cells.size(), cell_need::none);
    }

    // Every source this update: the nodes', the node-less ones and, where the world asks for it, the active camera
    // as the last frame drew it (its pose in the render world is relative to the render origin).
    std::vector<source> gather_sources()
    {
        std::vector<source> sources;
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scenes.scene_at(index).each_visited<streaming_source_component>(
                [&sources](node& owner, streaming_source_component& component)
                {
                    sources.push_back({owner.world_position(),
                                       std::max(component.radius, 0.0f),
                                       component.activation_radius,
                                       component.priority});
                });
        }
        for (const free_source& free : free_sources)
        {
            sources.push_back({free.position,
                               std::max(free.settings.radius, 0.0f),
                               free.settings.activation_radius,
                               free.settings.priority});
        }
        const assets::world_streaming_settings& settings = layout->streaming;
        const rendering_engine::render_world* view = scenes.persistent_scene().world();
        if (settings.camera_radius > 0.0f && view != nullptr)
        {
            if (const rendering_engine::camera_proxy* camera = view->camera(view->active_camera()))
            {
                const float* m = camera->world.data();
                sources.push_back({view->render_origin() + math::dvec3{math::vec3{m[12], m[13], m[14]}},
                                   settings.camera_radius,
                                   settings.camera_activation_radius,
                                   settings.camera_priority});
            }
        }
        stats.sources = static_cast<std::uint32_t>(sources.size());
        return sources;
    }

    // Whether the scenes the world loaded are still there. A single-mode
    // load elsewhere (a script's, a save game's) unloads every scene but
    // the persistent one: a cell it took is unloaded again, to stream back
    // in while it is in range, as is an HLOD; without its persistent level,
    // the world has ended. Returns false when it has.
    bool notice_lost_scenes()
    {
        if (!persistent_scene.empty() && scenes.find(persistent_scene) == nullptr)
        {
            LOG_INF("world: the persistent level '%s' was unloaded; the world ends with it", persistent_scene.c_str());
            persistent_scene = {};
            clear_world();
            return false;
        }
        for (std::size_t index = 0; index < statuses.size(); ++index)
        {
            if (instantiated(statuses[index].state) && scenes.find(work[index].cell.scene) == nullptr)
            {
                statuses[index].state = cell_state::unloaded;
                ++stats.cells_unloaded;
            }
            if (statuses[index].hlod == cell_state::loaded && scenes.find(work[index].hlod.scene) == nullptr)
            {
                statuses[index].hlod = cell_state::unloaded;
            }
            for (part_work& part : work[index].parts)
            {
                if (instantiated(part.state) && scenes.find(part.slot.scene) == nullptr)
                {
                    part.state = cell_state::unloaded;
                }
            }
        }
        for (node_work& node : nodes)
        {
            if (instantiated(node.state) && scenes.find(node.slot.scene) == nullptr)
            {
                node.state = cell_state::unloaded;
                node.drawn = false;
            }
        }
        return true;
    }

    // Unloads loaded cell @p index, keeping what it holds that differs from its file for when it loads again.
    void unload_cell(std::size_t index)
    {
        keep_cell_state(index);
        unload(work[index].cell, statuses[index].state);
        for (part_work& part : work[index].parts)
        {
            unload_part(part);
        }
        ++stats.cells_unloaded;
    }

    // Unloads @p part, keeping what it holds as a cell does, or drops it on its way in.
    void unload_part(part_work& part)
    {
        if (instantiated(part.state))
        {
            keep_scene_state(part.slot.scene, part.key);
            unload(part.slot, part.state);
        }
        else if (in_flight(part.state))
        {
            drop(part.slot, part.state);
        }
    }

    // Keeps the difference loaded cell @p index holds against its file, or forgets it when there is none.
    void keep_cell_state(std::size_t index)
    {
        keep_scene_state(work[index].cell.scene, layout->cells[index].name);
    }

    // Keeps the difference the loaded scene @p scene_name holds against its file under @p name, or forgets it when
    // there is none.
    void keep_scene_state(core::string_id scene_name, const std::string& name)
    {
        scene* loaded = scenes.find(scene_name);
        if (loaded == nullptr)
        {
            return;
        }
        std::optional<std::string> state = capture_scene_state(*loaded);
        if (state && !scene_state_empty(*state))
        {
            cell_states[name] = kept_state{std::move(*state), game_version()};
        }
        else if (state)
        {
            cell_states.erase(name);
        }
    }

    // Moves the reads and parses under way along.
    void advance_in_flight()
    {
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            advance(nodes[index].slot, nodes[index].state, index, k_node_slot);
        }
        for (std::size_t index = 0; index < work.size(); ++index)
        {
            advance(work[index].cell, statuses[index].state, index, k_cell_slot);
            advance(work[index].hlod, statuses[index].hlod, index, k_hlod_slot);
            for (std::size_t part = 0; part < work[index].parts.size(); ++part)
            {
                part_work& each = work[index].parts[part];
                advance(each.slot, each.state, index, static_cast<int>(part));
            }
        }
    }

    // Decides what loads and unloads this update and does it, grid by grid
    // (stream_grid), then the HLODs by the HLOD distance (stream_hlods).
    void stream()
    {
        const std::vector<source> sources = gather_sources();
        const std::size_t count = layout->cells.size();

        advance_in_flight();

        // With no source anywhere (one destroyed and respawned, or disabled
        // for a frame), the cells and their HLODs stay as they are rather
        // than all unload.
        has_sources = !sources.empty();
        if (sources.empty())
        {
            for (cell_status& status : statuses)
            {
                status.gap = std::numeric_limits<float>::infinity();
                status.activation_gap = std::numeric_limits<float>::infinity();
            }
            // What arrives meanwhile runs, as it would have before the source went.
            activates_on_load.assign(count, true);
            return;
        }

        // How far each cell lies outside the nearest source's reach on its grid (its grid's loading range, or the
        // source's radius on a grid without one) and outside its activation reach (its grid's activation range,
        // else the source's, else its loading reach), and from the nearest source at all.
        std::vector<float> nearest(count, std::numeric_limits<float>::infinity());
        const bool sources_activate =
            std::any_of(sources.begin(), sources.end(), [](const source& from) { return from.activation >= 0.0f; });
        activates_on_load.assign(count, false);
        for (std::size_t index = 0; index < count; ++index)
        {
            const assets::world_grid& grid = grids[statuses[index].grid];
            activates_on_load[index] = grid.activation_range <= 0.0f && !sources_activate;
            float gap = std::numeric_limits<float>::infinity();
            float activation_gap = std::numeric_limits<float>::infinity();
            std::optional<std::int32_t> priority;
            for (const source& from : sources)
            {
                const float distance =
                    distance_to_box(from.position, layout->cells[index].min, layout->cells[index].max);
                const float range = grid.loading_range > 0.0f ? grid.loading_range : from.radius;
                const float activation = grid.activation_range > 0.0f ? grid.activation_range
                                         : from.activation >= 0.0f    ? std::min(from.activation, range)
                                                                      : range;
                gap = std::min(gap, distance - range);
                activation_gap = std::min(activation_gap, distance - activation);
                if (distance <= range)
                {
                    priority = std::max(priority.value_or(from.priority), from.priority);
                }
                nearest[index] = std::min(nearest[index], distance);
            }
            statuses[index].gap = gap;
            statuses[index].activation_gap = activation_gap;
            statuses[index].priority = priority.value_or(0);
        }

        // The plan before the grids stream, so a cell's unload waits for the HLOD the coarser levels ask of it now,
        // and again after, for what their unloads and loads changed.
        plan_nodes(sources);
        for (std::size_t grid = 0; grid < grids.size(); ++grid)
        {
            stream_grid(grid, nearest);
        }
        plan_nodes(sources);
        stream_hlods(nearest);
    }

    // One grid's part of an update: drops what is on its way in past the
    // margin, unloads what is loaded past it (the farthest first, the first
    // always and more while the grid's work this update is within its
    // budget), makes room at the grid's cell limit for a cell within reach
    // by evicting the cell kept farthest outside it, and starts the reads of
    // the cells within reach, nearest first.
    void stream_grid(std::size_t grid, const std::vector<float>& nearest)
    {
        const clock::time_point start = clock::now();
        const assets::world_streaming_settings& settings = layout->streaming;
        const assets::world_grid& rules = grids[grid];
        const std::vector<std::size_t>& members = grid_cells[grid];
        const auto farthest_first = [this](std::size_t a, std::size_t b) { return statuses[a].gap > statuses[b].gap; };

        // What is on its way in past the margin is dropped (cheap); what is
        // loaded past it waits its turn to unload.
        std::vector<std::size_t> unloads;
        std::uint32_t active = 0;
        for (const std::size_t index : members)
        {
            cell_status& status = statuses[index];
            const bool keep = status.gap <= settings.unload_margin;
            if (in_flight(status.state) && !keep)
            {
                drop(work[index].cell, status.state);
            }
            else if (instantiated(status.state) && !keep)
            {
                unloads.push_back(index);
            }
            if (status.state != cell_state::unloaded && status.state != cell_state::failed)
            {
                ++active;
            }
        }
        std::stable_sort(unloads.begin(), unloads.end(), farthest_first);

        // The cells within reach to start, nearest first.
        std::vector<std::size_t> wanted;
        for (const std::size_t index : members)
        {
            if (statuses[index].state == cell_state::unloaded && statuses[index].gap <= 0.0f)
            {
                wanted.push_back(index);
            }
        }
        std::stable_sort(wanted.begin(),
                         wanted.end(),
                         [this](std::size_t a, std::size_t b) { return wanted_before(statuses[a], statuses[b]); });

        // At the limit, each wanted cell, in order, takes a slot free or
        // freed by an unload already due; else it makes one by evicting the
        // grid's cell kept by the margin alone, the farthest first, and then
        // a cell within reach of sources of lower priority alone, the lowest
        // priority and then the farthest first: one on its way in is
        // dropped, a loaded one joins the unloads. A cell a source of the
        // wanted cell's priority or higher reaches is never evicted.
        const std::uint32_t limit = rules.max_loaded_cells;
        std::vector<std::size_t> evicted;
        std::size_t slots = (active < limit ? limit - active : 0) + unloads.size();
        if (wanted.size() > slots)
        {
            std::vector<std::size_t> kept;
            std::vector<std::size_t> reached;
            for (const std::size_t index : members)
            {
                const cell_status& status = statuses[index];
                if (!in_flight(status.state) && !instantiated(status.state))
                {
                    continue;
                }
                if (std::find(unloads.begin(), unloads.end(), index) != unloads.end())
                {
                    continue;
                }
                if (status.gap > 0.0f && status.gap <= settings.unload_margin)
                {
                    kept.push_back(index);
                }
                else if (status.gap <= 0.0f)
                {
                    reached.push_back(index);
                }
            }
            // Popped from the back: the farthest kept cell last, the lowest-priority, farthest reached cell last.
            std::stable_sort(kept.begin(),
                             kept.end(),
                             [this](std::size_t a, std::size_t b) { return statuses[a].gap < statuses[b].gap; });
            std::stable_sort(reached.begin(),
                             reached.end(),
                             [this](std::size_t a, std::size_t b) { return wanted_before(statuses[a], statuses[b]); });
            const auto evict = [&](std::size_t index)
            {
                if (in_flight(statuses[index].state))
                {
                    drop(work[index].cell, statuses[index].state);
                    --active;
                }
                else
                {
                    unloads.push_back(index);
                    evicted.push_back(index);
                }
            };
            for (const std::size_t index : wanted)
            {
                if (slots > 0)
                {
                    --slots;
                    continue;
                }
                if (!kept.empty())
                {
                    evict(kept.back());
                    kept.pop_back();
                }
                else if (!reached.empty() && statuses[reached.back()].priority < statuses[index].priority)
                {
                    evict(reached.back());
                    reached.pop_back();
                }
                else
                {
                    break;
                }
            }
        }

        // The unloads, within the grid's budget after the first. A cell that will draw its HLOD swaps to it in the
        // same update: its HLOD, read and parsed while the cell was beyond reach (stream_hlods), is instantiated as
        // the cell goes, so the distance never shows a hole. While that HLOD is being read or parsed the cell waits
        // to unload. While it is not yet read, a cell unloading by distance waits one update, which gives
        // stream_hlods the chance to start the read (it asks for it when it will draw the HLOD as the cell goes);
        // if it has not started by the next, at the HLOD limit or with an activation reach past the loading reach
        // and the margin, the cell unloads without it, a hole until it is read. A cell evicted for another never
        // waits for a read not started: stream_hlods does not ask for the HLOD of a cell within reach.
        if (hlod_waited.size() != statuses.size())
        {
            hlod_waited.assign(statuses.size(), false);
        }
        for (const std::size_t index : members)
        {
            if (std::find(unloads.begin(), unloads.end(), index) == unloads.end())
            {
                hlod_waited[index] = false;
            }
        }
        std::size_t done = 0;
        for (const std::size_t index : unloads)
        {
            if (done > 0 && milliseconds_since(start) >= static_cast<double>(rules.budget_ms))
            {
                break;
            }
            cell_state& hlod = statuses[index].hlod;
            const bool draws_hlod =
                has_hlod(index) && (nearest[index] <= settings.hlod_distance + settings.unload_margin ||
                                    cell_needs[index] == cell_need::needed);
            const bool read_coming = hlod == cell_state::unloaded && !hlod_waited[index] &&
                                     std::find(evicted.begin(), evicted.end(), index) == evicted.end();
            if (draws_hlod && (read_coming || hlod == cell_state::reading || hlod == cell_state::parsing))
            {
                hlod_waited[index] = hlod_waited[index] || read_coming;
                continue;
            }
            hlod_waited[index] = false;
            unload_cell(index);
            if (draws_hlod && hlod == cell_state::ready)
            {
                instantiate_slot(work[index].hlod, hlod, false);
            }
            --active;
            ++done;
        }

        for (const std::size_t index : wanted)
        {
            if (active >= limit)
            {
                break;
            }
            start_read(work[index].cell, statuses[index].state, layout->cells[index].scene, index, k_cell_slot);
            if (statuses[index].state == cell_state::reading)
            {
                ++active;
            }
        }
        stats.grids[grid].last_ms = milliseconds_since(start);
    }

    // The HLODs, the cells' and the coarser levels' nodes alike. A cell's shows while the cell is not loaded and a
    // source is within the HLOD distance of its box, and goes past that distance and the margin, or once its cell
    // is activated (hide_covered_hlods). A cell loaded but disabled draws its HLOD wherever it is, so a loading
    // reach past the HLOD distance leaves no hole. While a cell is activated but beyond every source's activation
    // reach, or loaded but beyond every source's radius, its HLOD is read and parsed ahead, left ready for the
    // update the cell is disabled or unloads in to swap it in (activate, stream). A node is read while plan_nodes
    // chose it, and while it opened but what lies under it cannot yet stand for its region (a stand-in until it
    // can); it unloads once nothing asks for it, or once it opened and what lies under it can stand for it, and a
    // kept one stays as it is. No more than the world's max_loaded_hlods are drawn, ready or loading: what a region
    // needs (a cell's HLOD, a chosen node) first, then the nearest; at that limit, what a region needs takes the
    // place of what only stands in meanwhile (an HLOD the margin alone keeps, the farthest first, then one kept under
    // a chosen node not yet in, then an opened node's stand-in), and a stand-in only of what the margin alone keeps.
    // A node that failed to load is not read again until the world loads again. An HLOD is a node of the scene
    // graph, so its unloads are not budgeted.
    void stream_hlods(const std::vector<float>& nearest)
    {
        const assets::world_streaming_settings& settings = layout->streaming;
        // What may be read (wanted) and what may give way to it (evictable, by rank: 0 the margin alone keeps it,
        // 1 kept under a chosen node not yet in, 2 an opened node's stand-in), a cell's HLOD or a node.
        struct entry
        {
            std::size_t index;
            bool node;
            bool needed;
            int rank;
            float distance;
        };
        std::vector<entry> wanted;
        std::vector<entry> evictable;
        std::uint32_t active = 0;
        for (std::size_t index = 0; index < layout->cells.size(); ++index)
        {
            if (!has_hlod(index))
            {
                continue;
            }
            cell_state& hlod = statuses[index].hlod;
            // A cell draws itself only while activated; a loaded one, disabled, leaves its HLOD drawn.
            const bool cell_drawn = statuses[index].state == cell_state::activated;
            const bool within = nearest[index] <= settings.hlod_distance;
            // An activated cell within activation reach stays so; its HLOD is neither drawn nor read ahead. One past
            // it that will be disabled rather than unloaded, and a loaded cell, disabled, need their HLOD wherever
            // they are. A cell under a node that opened needs its HLOD wherever it is, and one under a node not yet
            // ready keeps it.
            // An activated cell beyond reach that will draw its HLOD once it goes: one that will be disabled, or one
            // activated as it loads, in its unload band, within the HLOD distance and the margin or under a level 1
            // node that opened.
            const bool will_draw_hlod = activates_on_load[index]
                                            ? statuses[index].gap > 0.0f &&
                                                  (nearest[index] <= settings.hlod_distance + settings.unload_margin ||
                                                   cell_needs[index] == cell_need::needed)
                                            : statuses[index].activation_gap > 0.0f;
            const bool leaving = cell_drawn && will_draw_hlod;
            const cell_need need = leaving || statuses[index].state == cell_state::loaded ? cell_need::needed
                                   : cell_drawn                                           ? cell_need::none
                                                                                          : cell_needs[index];
            const bool keep = (nearest[index] <= settings.hlod_distance + settings.unload_margin &&
                               (!cell_drawn || statuses[index].activation_gap > 0.0f)) ||
                              need != cell_need::none;
            if (hlod == cell_state::loaded && (!keep || (cell_drawn && !leaving)))
            {
                unload(work[index].hlod, hlod);
            }
            else if (in_flight(hlod) && !keep)
            {
                drop(work[index].hlod, hlod);
            }
            if (hlod == cell_state::loaded || in_flight(hlod))
            {
                ++active;
                if (statuses[index].state == cell_state::unloaded && !within && need != cell_need::needed)
                {
                    evictable.push_back({index, false, false, need == cell_need::kept ? 1 : 0, nearest[index]});
                }
            }
            else if (hlod == cell_state::unloaded && ((keep && within) || need == cell_need::needed))
            {
                wanted.push_back({index, false, true, 0, nearest[index]});
            }
        }
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            node_work& node = nodes[index];
            const bool stand_in = node.role == node_role::opened && !children_ready(index);
            if (node.role == node_role::none || (node.role == node_role::opened && !stand_in))
            {
                if (instantiated(node.state))
                {
                    unload(node.slot, node.state);
                }
                else if (in_flight(node.state))
                {
                    drop(node.slot, node.state);
                }
                continue;
            }
            if (instantiated(node.state) || in_flight(node.state))
            {
                ++active;
                if (stand_in || node.role == node_role::kept)
                {
                    evictable.push_back({index, true, false, stand_in ? 2 : 1, node.distance});
                }
            }
            else if (node.state == cell_state::unloaded && (node.role == node_role::chosen || stand_in))
            {
                wanted.push_back({index, true, node.role == node_role::chosen, 0, node.distance});
            }
        }
        std::stable_sort(wanted.begin(),
                         wanted.end(),
                         [](const entry& a, const entry& b)
                         { return a.needed != b.needed ? a.needed : a.distance < b.distance; });
        std::stable_sort(evictable.begin(),
                         evictable.end(),
                         [](const entry& a, const entry& b)
                         { return a.rank != b.rank ? a.rank < b.rank : a.distance > b.distance; });
        std::size_t victim = 0;
        for (const entry& want : wanted)
        {
            if (active >= settings.max_loaded_hlods)
            {
                if (victim == evictable.size() || (!want.needed && evictable[victim].rank > 0))
                {
                    break;
                }
                const entry& evicted = evictable[victim++];
                load_slot& slot = evicted.node ? nodes[evicted.index].slot : work[evicted.index].hlod;
                cell_state& state = evicted.node ? nodes[evicted.index].state : statuses[evicted.index].hlod;
                if (instantiated(state))
                {
                    unload(slot, state);
                }
                else
                {
                    drop(slot, state);
                }
                --active;
            }
            if (want.node)
            {
                start_read(nodes[want.index].slot,
                           nodes[want.index].state,
                           layout->hlod_nodes[want.index].hlod,
                           want.index,
                           k_node_slot);
                ++active;
            }
            else
            {
                cell_state& hlod = statuses[want.index].hlod;
                start_read(work[want.index].hlod, hlod, layout->cells[want.index].hlod, want.index, k_hlod_slot);
                active += hlod == cell_state::reading ? 1U : 0U;
            }
        }
    }

    // The budgeted part: instantiating what is parsed, grid by grid, each grid's cells nearest first within its
    // budget after the first, then the HLODs nearest first within the world's first grid's budget, after the
    // first of them.
    void instantiate_ready()
    {
        const auto nearest_first = [this](std::size_t a, std::size_t b) { return statuses[a].gap < statuses[b].gap; };
        const auto first_wanted = [this](std::size_t a, std::size_t b)
        { return wanted_before(statuses[a], statuses[b]); };
        for (std::size_t grid = 0; grid < grids.size(); ++grid)
        {
            const clock::time_point start = clock::now();
            std::vector<std::size_t> cells;
            for (const std::size_t index : grid_cells[grid])
            {
                if (statuses[index].state == cell_state::ready)
                {
                    cells.push_back(index);
                }
            }
            std::stable_sort(cells.begin(), cells.end(), first_wanted);
            bool first = true;
            for (const std::size_t index : cells)
            {
                if (!first && milliseconds_since(start) >= static_cast<double>(grids[grid].budget_ms))
                {
                    break;
                }
                scene& target = instantiate_slot(work[index].cell, statuses[index].state, true);
                // Within activation reach it runs at once; else it waits disabled, neither updating nor drawing.
                if (activates_on_load[index] || statuses[index].activation_gap <= 0.0f)
                {
                    statuses[index].state = cell_state::activated;
                }
                else
                {
                    scenes.set_enabled(target, false);
                }
                // What the cell gave the nodes marked for save games, as a level loaded from its file records;
                // then what the cell held as it unloaded last, or as a save restored it.
                mark_save_baseline(target);
                if (const auto kept = cell_states.find(layout->cells[index].name); kept != cell_states.end())
                {
                    apply_scene_state(target, kept->second.state, kept->second.game_version);
                }
                ++stats.cells_loaded;
                first = false;
            }
            stats.grids[grid].last_ms += milliseconds_since(start);
        }

        const clock::time_point start = clock::now();
        std::vector<std::size_t> hlods;
        for (std::size_t index = 0; index < statuses.size(); ++index)
        {
            if (statuses[index].hlod == cell_state::ready)
            {
                hlods.push_back(index);
            }
        }
        std::stable_sort(hlods.begin(), hlods.end(), nearest_first);
        bool first = true;
        for (const std::size_t index : hlods)
        {
            // A cell activated, this update or before, draws itself: its HLOD stays ready for when it goes.
            if (statuses[index].state == cell_state::activated)
            {
                continue;
            }
            if (!first && milliseconds_since(start) >= static_cast<double>(grids.front().budget_ms))
            {
                return;
            }
            instantiate_slot(work[index].hlod, statuses[index].hlod, false);
            first = false;
        }
        // The coarser levels' nodes come in disabled; resolve_hlod_levels draws them.
        for (node_work& node : nodes)
        {
            if (node.state != cell_state::ready)
            {
                continue;
            }
            if (!first && milliseconds_since(start) >= static_cast<double>(grids.front().budget_ms))
            {
                return;
            }
            scenes.set_enabled(instantiate_slot(node.slot, node.state, false), false);
            first = false;
        }
    }

    // Enables each loaded cell a source has come within activation reach of, and disables each activated cell every
    // source is past that reach and the margin from. A cell that will draw its HLOD swaps to it as it is disabled,
    // the HLOD read ahead while the cell was beyond activation reach (stream_hlods); while that HLOD is still on its
    // way, the cell waits. With no source anywhere, the cells stay as they are.
    void activate()
    {
        if (!has_sources)
        {
            return;
        }
        const assets::world_streaming_settings& settings = layout->streaming;
        for (std::size_t index = 0; index < statuses.size(); ++index)
        {
            cell_status& status = statuses[index];
            scene* target = instantiated(status.state) ? scenes.find(work[index].cell.scene) : nullptr;
            if (target == nullptr)
            {
                continue;
            }
            if (status.state == cell_state::loaded && (activates_on_load[index] || status.activation_gap <= 0.0f))
            {
                scenes.set_enabled(*target, true);
                status.state = cell_state::activated;
            }
            else if (status.state == cell_state::activated && !activates_on_load[index] &&
                     status.activation_gap > settings.unload_margin)
            {
                const bool draws_hlod = has_hlod(index) && status.hlod != cell_state::unloaded;
                if (draws_hlod && (status.hlod == cell_state::reading || status.hlod == cell_state::parsing))
                {
                    continue;
                }
                scenes.set_enabled(*target, false);
                status.state = cell_state::loaded;
                if (draws_hlod && status.hlod == cell_state::ready)
                {
                    instantiate_slot(work[index].hlod, status.hlod, false);
                }
            }
        }
    }

    // The lowest state among the layers @p layers: a part streams as the least of its layers.
    assets::data_layer_state part_layer_state(const std::vector<std::size_t>& layers) const
    {
        assets::data_layer_state lowest = assets::data_layer_state::activated;
        for (const std::size_t layer : layers)
        {
            lowest = std::min(lowest, layer_states[layer]);
        }
        return lowest;
    }

    // Whether the part @p part of cell @p index stands where its layers and its cell ask: out, or in and enabled or
    // disabled as asked, or failed. A part waiting on its way in has not settled.
    bool part_settled(std::size_t index, const part_work& part) const
    {
        if (part.state == cell_state::failed)
        {
            return true;
        }
        const assets::data_layer_state wanted = part_layer_state(part.layers);
        // A wanted part of a cell on its way in follows the cell: it has not settled until the cell is in.
        if (in_flight(statuses[index].state) && wanted != assets::data_layer_state::unloaded)
        {
            return false;
        }
        if (!instantiated(statuses[index].state) || wanted == assets::data_layer_state::unloaded)
        {
            return part.state == cell_state::unloaded;
        }
        const bool enabled =
            statuses[index].state == cell_state::activated && wanted == assets::data_layer_state::activated;
        return instantiated(part.state) && (part.state == cell_state::activated) == enabled;
    }

    // The cells' parts: each follows its cell and its layers. A part of a loaded cell whose layers are all loaded or
    // activated starts reading, and once parsed is instantiated, within its cell's grid's budget after the first of
    // the grid's this update; it runs while its cell is activated and its layers are all activated, and waits
    // disabled otherwise. A part of a cell not loaded, or with a layer unloaded, unloads keeping what it holds, or
    // is dropped on its way in.
    void stream_parts()
    {
        std::vector<bool> made(grids.size(), false);
        const clock::time_point start = clock::now();
        for (std::size_t index = 0; index < work.size(); ++index)
        {
            const cell_status& status = statuses[index];
            for (std::size_t which = 0; which < work[index].parts.size(); ++which)
            {
                part_work& part = work[index].parts[which];
                const assets::data_layer_state wanted = part_layer_state(part.layers);
                if (!instantiated(status.state) || wanted == assets::data_layer_state::unloaded)
                {
                    unload_part(part);
                    continue;
                }
                const bool enabled =
                    status.state == cell_state::activated && wanted == assets::data_layer_state::activated;
                if (part.state == cell_state::unloaded)
                {
                    start_read(
                        part.slot, part.state, layout->cells[index].parts[which].scene, index, static_cast<int>(which));
                }
                if (part.state == cell_state::ready)
                {
                    if (made[status.grid] &&
                        milliseconds_since(start) >= static_cast<double>(grids[status.grid].budget_ms))
                    {
                        continue;
                    }
                    scene& target = instantiate_slot(part.slot, part.state, true);
                    if (!enabled)
                    {
                        scenes.set_enabled(target, false);
                    }
                    part.state = enabled ? cell_state::activated : cell_state::loaded;
                    mark_save_baseline(target);
                    if (const auto kept = cell_states.find(part.key); kept != cell_states.end())
                    {
                        apply_scene_state(target, kept->second.state, kept->second.game_version);
                    }
                    made[status.grid] = true;
                    continue;
                }
                if (instantiated(part.state) && (part.state == cell_state::activated) != enabled)
                {
                    if (scene* target = scenes.find(part.slot.scene))
                    {
                        scenes.set_enabled(*target, enabled);
                    }
                    part.state = enabled ? cell_state::activated : cell_state::loaded;
                }
            }
        }
        settle_layers();
    }

    // Emits data_layer_streamed for each layer set since it last settled whose parts have all settled.
    void settle_layers()
    {
        for (std::size_t layer = 0; layer < layer_unsettled.size(); ++layer)
        {
            if (!layer_unsettled[layer])
            {
                continue;
            }
            bool settled = true;
            for (std::size_t index = 0; index < work.size() && settled; ++index)
            {
                for (const part_work& part : work[index].parts)
                {
                    if (std::find(part.layers.begin(), part.layers.end(), layer) != part.layers.end() &&
                        !part_settled(index, part))
                    {
                        settled = false;
                        break;
                    }
                }
            }
            if (!settled)
            {
                continue;
            }
            layer_unsettled[layer] = false;
            const engine_services* services = scenes.services();
            if (services != nullptr && services->events != nullptr)
            {
                services->events->emit<data_layer_streamed>(layout->data_layers[layer].name, layer_states[layer]);
            }
        }
    }

    // The nearest a coarser level's node may be drawn at, @p level 1 or more: the level below's far distance.
    float node_near(std::uint32_t level) const
    {
        return level <= 1 ? layout->streaming.hlod_distance : layout->streaming.hlod_levels[level - 2];
    }

    // The farthest it is drawn at: its own level's distance.
    float node_far(std::uint32_t level) const
    {
        return layout->streaming.hlod_levels[level - 1];
    }

    // Whether @p state holds a node's or an HLOD's scene, loaded.
    static bool held(cell_state state)
    {
        return state == cell_state::loaded;
    }

    // Whether cell @p index stands for itself or its HLOD does: activated, its HLOD loaded, or with none to draw.
    bool cell_covered(std::size_t index) const
    {
        return statuses[index].state == cell_state::activated || held(statuses[index].hlod) || !has_hlod(index);
    }

    // Plans what the coarser levels ask of each node and cell this update, from the roots down: a root within its
    // level's distance of the nearest source, by the margin more (read ahead before it draws, and kept once drawn, held
    // or on its way in, so it does not flicker), is planned. A node stands for its region (chosen) while the nearest
    // source is beyond its near distance (by the margin less once drawn or on its way in) and no cell under it is
    // activated or about to be (within a source's activation reach and the margin), and otherwise opens into the level
    // below, as a node that failed to load does; under a level 1 node that opened, every cell needs its HLOD, wherever
    // it is (an activated one once it leaves), so the region is always drawn by something. Under a chosen node that is
    // not yet loaded what is there stays (kept) until it is; under one that is, nothing is asked. It runs before the
    // grids stream and again after.
    void plan_nodes(const std::vector<source>& sources)
    {
        std::fill(cell_needs.begin(), cell_needs.end(), cell_need::none);
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            node_work& node = nodes[index];
            const assets::world_hlod_node& placed = layout->hlod_nodes[index];
            node.distance = std::numeric_limits<float>::infinity();
            for (const source& from : sources)
            {
                node.distance = std::min(node.distance, distance_to_box(from.position, placed.min, placed.max));
            }
            node.role = node_role::none;
        }
        const float margin = layout->streaming.unload_margin;
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            const node_work& node = nodes[index];
            const bool in_band = node.distance <= node_far(node.level) + margin;
            if (node.parent == std::numeric_limits<std::size_t>::max() && in_band)
            {
                plan_node(index);
            }
        }
    }

    // Plans node @p index and what lies under it (plan_nodes).
    void plan_node(std::size_t index)
    {
        node_work& node = nodes[index];
        const float margin = layout->streaming.unload_margin;
        const bool cell_active = std::any_of(node.cells.begin(),
                                             node.cells.end(),
                                             [this, margin](std::size_t cell) {
                                                 return statuses[cell].state == cell_state::activated ||
                                                        statuses[cell].activation_gap <= margin;
                                             });
        const float near =
            node_near(node.level) - (node.drawn || in_flight(node.state) ? layout->streaming.unload_margin : 0.0f);
        if (!cell_active && node.distance > near && node.state != cell_state::failed)
        {
            node.role = node_role::chosen;
            if (!held(node.state))
            {
                keep_under(index);
            }
            return;
        }
        node.role = node_role::opened;
        for (const std::size_t child : node.children)
        {
            plan_node(child);
        }
        if (node.level <= 1)
        {
            for (const std::size_t cell : node.cells)
            {
                // An activated cell draws itself; it needs its HLOD once it leaves (stream_hlods reads it ahead).
                if (has_hlod(cell))
                {
                    cell_needs[cell] = cell_need::needed;
                }
            }
        }
    }

    // Keeps what lies under node @p index as it is, a chosen node not yet ready to stand for it.
    void keep_under(std::size_t index)
    {
        for (const std::size_t child : nodes[index].children)
        {
            nodes[child].role = node_role::kept;
            keep_under(child);
        }
        for (const std::size_t cell : nodes[index].cells)
        {
            if (cell_needs[cell] == cell_need::none)
            {
                cell_needs[cell] = cell_need::kept;
            }
        }
    }

    // Whether what lies under node @p index can stand for it now: each cell it covers drawn by itself or its HLOD
    // (or with none to draw), or, a level further up, each node it covers able to stand for its own region.
    bool children_ready(std::size_t index) const
    {
        const node_work& node = nodes[index];
        if (node.level <= 1)
        {
            return std::all_of(
                node.cells.begin(), node.cells.end(), [this](std::size_t cell) { return cell_covered(cell); });
        }
        return std::all_of(
            node.children.begin(), node.children.end(), [this](std::size_t child) { return can_cover(child); });
    }

    // Whether node @p index's region can be drawn now, by the node or by what lies under it.
    bool can_cover(std::size_t index) const
    {
        return held(nodes[index].state) || children_ready(index);
    }

    // Draws, for every region the nodes plan, what stands for it now: a chosen node, or a kept one, when it is
    // loaded, else what lies under it; an opened node's children, or the node itself while they cannot all stand
    // for it yet, so a region is never left undrawn for what is on its way in. A node never draws over a cell
    // activated under it (after this update's activate): the cell draws itself and the rest of the region what lies
    // under the node, a sibling with nothing loaded yet left undrawn until its HLOD is in, and the next update opens
    // the node. A root draws within its level's distance, by the margin more once drawn; between the two it is read
    // ahead. A drawn node disables every HLOD under it, of the cells' and of the levels between. An HLOD of a cell
    // is drawn while no node above it is and its cell is not activated.
    void resolve_hlod_levels()
    {
        if (nodes.empty())
        {
            return;
        }
        std::vector<bool> covered_cells(statuses.size(), false);
        std::vector<bool> was_drawn(nodes.size(), false);
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            was_drawn[index] = nodes[index].drawn;
            nodes[index].drawn = false;
        }
        const float margin = layout->streaming.unload_margin;
        for (std::size_t index = 0; index < nodes.size(); ++index)
        {
            const node_work& node = nodes[index];
            if (node.parent == std::numeric_limits<std::size_t>::max() && node.role != node_role::none &&
                node.distance <= node_far(node.level) + (was_drawn[index] ? margin : 0.0f))
            {
                draw_region(index, covered_cells);
            }
        }
        const auto set_drawn = [this](load_slot& slot, bool drawn)
        {
            if (scene* target = scenes.find(slot.scene); target != nullptr && scenes.is_enabled(*target) != drawn)
            {
                scenes.set_enabled(*target, drawn);
            }
        };
        for (node_work& node : nodes)
        {
            if (held(node.state))
            {
                set_drawn(node.slot, node.drawn);
            }
        }
        for (std::size_t index = 0; index < statuses.size(); ++index)
        {
            if (held(statuses[index].hlod))
            {
                set_drawn(work[index].hlod, !covered_cells[index]);
            }
        }
    }

    // Draws node @p index's region (resolve_hlod_levels), marking the cells a drawn node covers.
    void draw_region(std::size_t index, std::vector<bool>& covered_cells)
    {
        node_work& node = nodes[index];
        const bool cell_active =
            std::any_of(node.cells.begin(),
                        node.cells.end(),
                        [this](std::size_t cell) { return statuses[cell].state == cell_state::activated; });
        const bool stands = !cell_active && (node.role == node_role::opened ? !children_ready(index) && held(node.state)
                                                                            : held(node.state));
        if (stands)
        {
            node.drawn = true;
            cover_cells(index, covered_cells);
            return;
        }
        for (const std::size_t child : node.children)
        {
            draw_region(child, covered_cells);
        }
    }

    // Marks every cell under node @p index covered.
    void cover_cells(std::size_t index, std::vector<bool>& covered_cells) const
    {
        for (const std::size_t cell : nodes[index].cells)
        {
            covered_cells[cell] = true;
        }
    }

    // An activated cell draws itself: its HLOD goes in the update the cell came in, so the two never draw together
    // past it and nothing is left uncovered meanwhile. An HLOD read ahead for the cell stays (stream_hlods).
    void hide_covered_hlods()
    {
        for (std::size_t index = 0; index < statuses.size(); ++index)
        {
            if (statuses[index].state == cell_state::activated && statuses[index].hlod == cell_state::loaded)
            {
                unload(work[index].hlod, statuses[index].hlod);
            }
        }
    }

    void count()
    {
        stats.loaded = 0;
        stats.activated = 0;
        stats.pending = 0;
        stats.hlods = 0;
        for (grid_streaming_stats& grid : stats.grids)
        {
            grid.loaded = 0;
            grid.activated = 0;
            grid.pending = 0;
        }
        for (const cell_status& status : statuses)
        {
            grid_streaming_stats& grid = stats.grids[status.grid];
            if (instantiated(status.state))
            {
                ++stats.loaded;
                ++grid.loaded;
                if (status.state == cell_state::activated)
                {
                    ++stats.activated;
                    ++grid.activated;
                }
            }
            else if (in_flight(status.state))
            {
                ++stats.pending;
                ++grid.pending;
            }
            // An HLOD a coarser level covers is loaded but not drawn.
            if (status.hlod == cell_state::loaded)
            {
                const scene* drawn = scenes.find(work[static_cast<std::size_t>(&status - statuses.data())].hlod.scene);
                stats.hlods += drawn != nullptr && scenes.is_enabled(*drawn) ? 1U : 0U;
            }
        }
        stats.parts = 0;
        stats.parts_activated = 0;
        for (const cell_work& cell : work)
        {
            for (const part_work& part : cell.parts)
            {
                stats.parts += instantiated(part.state) ? 1U : 0U;
                stats.parts_activated += part.state == cell_state::activated ? 1U : 0U;
            }
        }
        for (grid_streaming_stats& grid : stats.grids)
        {
            grid.peak_loaded = std::max(grid.peak_loaded, grid.loaded);
            grid.peak_ms = std::max(grid.peak_ms, grid.last_ms);
        }
        stats.peak_loaded = std::max(stats.peak_loaded, stats.loaded);
        stats.hlod_nodes = static_cast<std::uint32_t>(
            std::count_if(nodes.begin(), nodes.end(), [](const node_work& node) { return node.drawn; }));
        // A coarser level's node on its way in is pending as a cell is.
        stats.pending += static_cast<std::uint32_t>(
            std::count_if(nodes.begin(), nodes.end(), [](const node_work& node) { return in_flight(node.state); }));
        stats.peak_hlods = std::max(stats.peak_hlods, stats.hlods);
    }
};

runtime::world_streamer::world_streamer(scene_manager& scenes, core::async_io& io, core::job_pool& jobs)
    : m_state{std::make_unique<state>(scenes, io, jobs)}
{
}

runtime::world_streamer::~world_streamer()
{
    // The reads are cancelled; a parse still running owns its slot and finishes into it.
    for (std::size_t index = 0; index < m_state->work.size(); ++index)
    {
        state::drop(m_state->work[index].cell, m_state->statuses[index].state);
        state::drop(m_state->work[index].hlod, m_state->statuses[index].hlod);
        for (state::part_work& part : m_state->work[index].parts)
        {
            state::drop(part.slot, part.state);
        }
    }
    for (state::node_work& node : m_state->nodes)
    {
        state::drop(node.slot, node.state);
    }
}

void runtime::world_streamer::set_asset_database(const assets::asset_database* database) noexcept
{
    m_state->database = database;
}

bool runtime::world_streamer::load_world(std::string_view reference)
{
    const std::string text{reference};
    const std::optional<std::filesystem::path> path = m_state->resolve(text);
    std::vector<std::byte> bytes;
    if (!path || !core::default_vfs().read_file(*path, bytes))
    {
        LOG_ERR("world: cannot read the world '%s'", text.c_str());
        return false;
    }
    std::string error;
    std::optional<assets::world_layout> layout =
        assets::parse_world_layout(std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()}, &error);
    if (!layout)
    {
        LOG_ERR("world: '%s' is not a world: %s", text.c_str(), error.c_str());
        return false;
    }
    state::world_request request{
        .layout = std::move(*layout), .reference = text, .source_file = state::source_file_of(*path)};
    state& self = *m_state;
    if (self.requested && !self.requested->source_file.empty() && self.requested->source_file == request.source_file)
    {
        // The same world asked for again (a level's on_start loading the world a restore asked for): what it was
        // asked with stays.
        request.persistent = std::move(self.requested->persistent);
        request.cells = std::move(self.requested->cells);
        request.persistent_active = self.requested->persistent_active;
        request.carry = self.requested->carry;
        request.layers = std::move(self.requested->layers);
        request.layers_set = std::move(self.requested->layers_set);
    }
    else if (!self.unload_requested && self.world_intact() && !self.source_file.empty() &&
             self.source_file == request.source_file)
    {
        // The loaded world loaded again, whatever else was asked for since: it starts again with what it holds.
        request.carry = true;
    }
    self.requested = std::move(request);
    self.unload_requested = false;
    return true;
}

void runtime::world_streamer::load_world(assets::world_layout layout)
{
    m_state->requested = state::world_request{.layout = std::move(layout)};
    m_state->unload_requested = false;
}

void runtime::world_streamer::unload_world()
{
    m_state->requested.reset();
    m_state->unload_requested = true;
}

bool runtime::world_streamer::has_world() const noexcept
{
    return m_state->requested.has_value() || (m_state->layout.has_value() && !m_state->unload_requested);
}

const assets::world_layout* runtime::world_streamer::layout() const noexcept
{
    return m_state->layout ? &*m_state->layout : nullptr;
}

std::span<const runtime::cell_status> runtime::world_streamer::cells() const noexcept
{
    return m_state->statuses;
}

core::string_id runtime::world_streamer::scene_name(const assets::world_cell& cell)
{
    return core::string_id{"world:" + cell.name};
}

core::string_id runtime::world_streamer::hlod_scene_name(const assets::world_cell& cell)
{
    return core::string_id{"world:hlod:" + cell.name};
}

core::string_id runtime::world_streamer::part_scene_name(const assets::world_cell& cell, std::string_view layers)
{
    std::string name = "world:" + cell.name + ":";
    name += layers;
    return core::string_id{name};
}

bool runtime::world_streamer::set_layer_state(std::string_view name, assets::data_layer_state layer_state)
{
    state& self = *m_state;
    if (self.requested)
    {
        const std::vector<assets::world_data_layer>& layers = self.requested->layout.data_layers;
        if (std::none_of(layers.begin(),
                         layers.end(),
                         [name](const assets::world_data_layer& each) { return each.name == name; }))
        {
            return false;
        }
        self.requested->layers[std::string{name}] = layer_state;
        self.requested->layers_set.emplace(name);
        return true;
    }
    if (!self.layout || self.unload_requested)
    {
        return false;
    }
    for (std::size_t layer = 0; layer < self.layout->data_layers.size(); ++layer)
    {
        if (self.layout->data_layers[layer].name == name)
        {
            if (self.layer_states[layer] != layer_state)
            {
                self.layer_states[layer] = layer_state;
                self.layer_unsettled[layer] = true;
            }
            return true;
        }
    }
    return false;
}

std::optional<assets::data_layer_state> runtime::world_streamer::layer_state(std::string_view name) const
{
    const state& self = *m_state;
    if (self.requested)
    {
        const std::vector<assets::world_data_layer>& layers = self.requested->layout.data_layers;
        const auto found = std::find_if(
            layers.begin(), layers.end(), [name](const assets::world_data_layer& each) { return each.name == name; });
        if (found == layers.end())
        {
            return std::nullopt;
        }
        const auto asked = self.requested->layers.find(found->name);
        return asked != self.requested->layers.end() ? asked->second : found->initial_state;
    }
    if (!self.layout || self.unload_requested)
    {
        return std::nullopt;
    }
    for (std::size_t layer = 0; layer < self.layout->data_layers.size(); ++layer)
    {
        if (self.layout->data_layers[layer].name == name)
        {
            return self.layer_states[layer];
        }
    }
    return std::nullopt;
}

void runtime::world_streamer::update()
{
    state& self = *m_state;
    if (self.unload_requested)
    {
        self.clear_world();
        self.unload_requested = false;
    }
    if (self.requested)
    {
        state::world_request next = std::move(*self.requested);
        self.requested.reset();
        // A world ended meanwhile (its persistent level taken by a single-mode load) starts afresh.
        if (next.carry && self.world_intact() && !next.source_file.empty() && next.source_file == self.source_file)
        {
            self.carry_differences(next);
        }
        self.start_world(std::move(next));
    }
    if (!self.layout)
    {
        return;
    }

    PROFILE_SCOPE("world_streaming");
    const clock::time_point start = clock::now();
    if (!self.notice_lost_scenes())
    {
        self.stats.last_ms = milliseconds_since(start);
        return;
    }
    self.stream();
    self.instantiate_ready();
    self.activate();
    self.stream_parts();
    self.hide_covered_hlods();
    self.resolve_hlod_levels();
    self.count();
    self.stats.last_ms = milliseconds_since(start);
    self.stats.peak_ms = std::max(self.stats.peak_ms, self.stats.last_ms);
}

bool runtime::world_streamer::owns(const scene& target) const
{
    const state& self = *m_state;
    if (!self.layout)
    {
        return false;
    }
    const core::string_id name = self.scenes.name_of(target);
    if (!self.persistent_scene.empty() && name == self.persistent_scene)
    {
        return true;
    }
    for (const state::cell_work& work : self.work)
    {
        if (name == work.cell.scene || name == work.hlod.scene)
        {
            return true;
        }
        for (const state::part_work& part : work.parts)
        {
            if (name == part.slot.scene)
            {
                return true;
            }
        }
    }
    for (const state::node_work& node : self.nodes)
    {
        if (name == node.slot.scene)
        {
            return true;
        }
    }
    return false;
}

std::optional<std::string> runtime::world_streamer::capture_state()
{
    state& self = *m_state;
    using json = nlohmann::json;
    // A world asked for and not loaded yet is saved as asked for, with the differences it was asked with; the
    // loaded world loaded again, as it is, since what it holds goes over to it.
    const state::world_request* asked = self.requested && !self.requested->carry ? &*self.requested : nullptr;
    const assets::world_layout* world = asked != nullptr ? &asked->layout : layout();
    if (world == nullptr)
    {
        return std::nullopt;
    }
    json section = json::object();
    const std::string& reference = asked != nullptr ? asked->reference : self.reference;
    if (!reference.empty())
    {
        section["reference"] = reference;
    }
    else
    {
        section["layout"] = json::parse(assets::to_json(*world));
    }
    json cells = json::object();
    const std::int64_t written = self.game_version();
    if (asked != nullptr)
    {
        if (asked->persistent_active)
        {
            section["active"] = true;
        }
        if (asked->persistent)
        {
            section["persistent"] = state::saved_entry(*asked->persistent, written);
        }
        for (const auto& [name, kept] : asked->cells)
        {
            cells[name] = state::saved_entry(kept, written);
        }
        json layers = json::object();
        for (const assets::world_data_layer& layer : asked->layout.data_layers)
        {
            const auto set = asked->layers.find(layer.name);
            layers[layer.name] = assets::to_string(set != asked->layers.end() ? set->second : layer.initial_state);
        }
        section["layers"] = std::move(layers);
    }
    else
    {
        if (scene* level = self.persistent_scene.empty() ? nullptr : self.scenes.find(self.persistent_scene))
        {
            const std::optional<std::string> persistent = capture_scene_state(*level);
            if (!persistent)
            {
                return std::nullopt;
            }
            section["persistent"] = json::parse(*persistent);
            if (level == &self.scenes.active_scene())
            {
                section["active"] = true;
            }
        }
        for (const auto& [name, kept] : self.cell_states)
        {
            cells[name] = state::saved_entry(kept, written);
        }
        // A loaded cell's difference is what it holds now.
        for (std::size_t index = 0; index < self.work.size(); ++index)
        {
            scene* loaded = state::instantiated(self.statuses[index].state)
                                ? self.scenes.find(self.work[index].cell.scene)
                                : nullptr;
            if (loaded == nullptr)
            {
                continue;
            }
            const std::optional<std::string> held = capture_scene_state(*loaded);
            if (!held)
            {
                return std::nullopt;
            }
            const std::string& name = self.layout->cells[index].name;
            if (scene_state_empty(*held))
            {
                cells.erase(name);
            }
            else
            {
                cells[name] = json::parse(*held);
            }
            for (const state::part_work& part : self.work[index].parts)
            {
                scene* part_scene = state::instantiated(part.state) ? self.scenes.find(part.slot.scene) : nullptr;
                if (part_scene == nullptr)
                {
                    continue;
                }
                const std::optional<std::string> part_held = capture_scene_state(*part_scene);
                if (!part_held)
                {
                    return std::nullopt;
                }
                if (scene_state_empty(*part_held))
                {
                    cells.erase(part.key);
                }
                else
                {
                    cells[part.key] = json::parse(*part_held);
                }
            }
        }
        json layers = json::object();
        for (std::size_t layer = 0; layer < self.layer_states.size(); ++layer)
        {
            layers[self.layout->data_layers[layer].name] = assets::to_string(self.layer_states[layer]);
        }
        section["layers"] = std::move(layers);
    }
    section["cells"] = std::move(cells);
    return section.dump();
}

std::optional<runtime::saved_world> runtime::world_streamer::prepare_restore(std::string_view saved,
                                                                             std::int64_t game_version) const
{
    using json = nlohmann::json;
    const json section = json::parse(saved, nullptr, false);
    if (!section.is_object())
    {
        LOG_ERR("world: the saved world is not a JSON object");
        return std::nullopt;
    }
    auto held = std::make_unique<saved_world::request>();
    state::world_request& request = *held;
    if (const auto reference = section.find("reference"); reference != section.end() && reference->is_string())
    {
        request.reference = reference->get<std::string>();
        const std::optional<std::filesystem::path> path = m_state->resolve(request.reference);
        std::vector<std::byte> bytes;
        if (!path || !core::default_vfs().read_file(*path, bytes))
        {
            LOG_ERR("world: cannot read the saved world '%s'", request.reference.c_str());
            return std::nullopt;
        }
        request.source_file = state::source_file_of(*path);
        std::string error;
        std::optional<assets::world_layout> layout = assets::parse_world_layout(
            std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()}, &error);
        if (!layout)
        {
            LOG_ERR("world: the saved world '%s' is not a world: %s", request.reference.c_str(), error.c_str());
            return std::nullopt;
        }
        request.layout = std::move(*layout);
    }
    else if (const auto inline_layout = section.find("layout"); inline_layout != section.end())
    {
        std::string error;
        std::optional<assets::world_layout> layout = assets::parse_world_layout(inline_layout->dump(), &error);
        if (!layout)
        {
            LOG_ERR("world: the saved world's layout is not a world: %s", error.c_str());
            return std::nullopt;
        }
        request.layout = std::move(*layout);
    }
    else
    {
        LOG_ERR("world: the saved world names no world file and holds no layout");
        return std::nullopt;
    }
    if (const auto persistent = section.find("persistent"); persistent != section.end())
    {
        request.persistent = state::kept_entry(*persistent, game_version);
    }
    if (const auto cells = section.find("cells"); cells != section.end() && cells->is_object())
    {
        for (auto it = cells->begin(); it != cells->end(); ++it)
        {
            request.cells[it.key()] = state::kept_entry(it.value(), game_version);
        }
    }
    request.persistent_active = section.value("active", false);
    if (const auto layers = section.find("layers"); layers != section.end() && layers->is_object())
    {
        for (auto it = layers->begin(); it != layers->end(); ++it)
        {
            const std::optional<assets::data_layer_state> layer_state =
                it.value().is_string() ? assets::parse_data_layer_state(it.value().get<std::string>()) : std::nullopt;
            if (!layer_state)
            {
                LOG_WRN("world: the saved world's data layer '%s' has no state it knows; it keeps its own",
                        it.key().c_str());
                continue;
            }
            request.layers[it.key()] = *layer_state;
        }
    }
    return saved_world{std::move(held)};
}

void runtime::world_streamer::restore(saved_world world)
{
    if (!world.m_request)
    {
        return;
    }
    m_state->requested = std::move(*world.m_request);
    m_state->unload_requested = false;
}

runtime::streaming_source_id runtime::world_streamer::add_source(const core::math::dvec3& position,
                                                                 const streaming_source_settings& settings)
{
    state& self = *m_state;
    const streaming_source_id id = self.next_source_id++;
    self.free_sources.push_back({.id = id, .position = position, .settings = settings});
    return id;
}

bool runtime::world_streamer::move_source(streaming_source_id id, const core::math::dvec3& position)
{
    for (state::free_source& free : m_state->free_sources)
    {
        if (free.id == id)
        {
            free.position = position;
            return true;
        }
    }
    return false;
}

bool runtime::world_streamer::set_source_settings(streaming_source_id id, const streaming_source_settings& settings)
{
    for (state::free_source& free : m_state->free_sources)
    {
        if (free.id == id)
        {
            free.settings = settings;
            return true;
        }
    }
    return false;
}

bool runtime::world_streamer::remove_source(streaming_source_id id)
{
    std::vector<state::free_source>& sources = m_state->free_sources;
    const auto found =
        std::find_if(sources.begin(), sources.end(), [id](const state::free_source& free) { return free.id == id; });
    if (found == sources.end())
    {
        return false;
    }
    sources.erase(found);
    return true;
}

const runtime::world_streaming_stats& runtime::world_streamer::stats() const noexcept
{
    return m_state->stats;
}
