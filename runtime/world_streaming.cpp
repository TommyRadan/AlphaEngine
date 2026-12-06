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
#include <memory>
#include <optional>
#include <vector>

#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/components/streaming_source_component.hpp>
#include <runtime/node.hpp>
#include <runtime/save_game.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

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

    // One source: where it is and how far around it cells load.
    struct source
    {
        math::vec3 position{};
        float radius{0.0f};
    };

    // How far @p point lies from the box [@p min, @p max]; 0 inside it.
    float distance_to_box(const math::vec3& point, const math::vec3& min, const math::vec3& max) noexcept
    {
        const math::vec3 nearest{
            std::clamp(point.x, min.x, max.x), std::clamp(point.y, min.y, max.y), std::clamp(point.z, min.z, max.z)};
        return math::length(point - nearest);
    }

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
    case cell_state::failed:
        return "failed";
    }
    return {};
}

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

    // What the main thread keeps of one cell besides its status.
    struct cell_work
    {
        load_slot cell;
        load_slot hlod;
    };

    state(scene_manager& scene_set, core::async_io& reader, core::job_pool& workers)
        : scenes{scene_set}, io{reader}, jobs{workers}
    {
    }

    scene_manager& scenes;
    core::async_io& io;
    core::job_pool& jobs;
    const assets::asset_database* database{nullptr};

    // The world asked for, applied at the next update, and whether an unload was asked for.
    std::optional<assets::world_layout> requested;
    bool unload_requested{false};

    std::optional<assets::world_layout> layout;
    core::string_id persistent_scene;
    std::vector<cell_status> statuses;
    std::vector<cell_work> work;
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

    // How the log names cell @p index's scene file, or its HLOD's; built only for a line it logs.
    std::string label(std::size_t index, bool hlod) const
    {
        return (hlod ? "the HLOD of cell '" : "cell '") + layout->cells[index].name + "'";
    }

    // Starts reading the scene file @p reference names into @p slot, cell @p index's or (@p hlod) its HLOD's.
    void start_read(load_slot& slot, cell_state& state, const std::string& reference, std::size_t index, bool hlod)
    {
        const std::optional<std::filesystem::path> path = resolve(reference);
        if (!path)
        {
            LOG_ERR("world: %s names the scene '%s', which the asset database does not know",
                    label(index, hlod).c_str(),
                    reference.c_str());
            state = cell_state::failed;
            return;
        }
        slot.path = *path;
        slot.ticket = io.read({.path = *path});
        state = cell_state::reading;
    }

    // Moves @p slot's read or parse along: a read file goes to the job pool to parse, a parsed one is ready.
    void advance(load_slot& slot, cell_state& state, std::size_t index, bool hlod)
    {
        if (state == cell_state::reading && slot.ticket.ready())
        {
            if (slot.ticket.status() != core::io_status::done)
            {
                LOG_ERR("world: %s could not be read: %s", label(index, hlod).c_str(), slot.ticket.error().c_str());
                slot.ticket = {};
                state = cell_state::failed;
                return;
            }
            auto parsed = std::make_shared<parse_slot>();
            slot.parse = parsed;
            jobs.dispatch(
                [parsed, bytes = std::make_shared<std::vector<std::byte>>(slot.ticket.take_bytes())]
                {
                    const std::string_view text{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
                    parsed->document = scene_document::parse(text, &parsed->error);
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
            LOG_ERR("world: %s could not be parsed: %s", label(index, hlod).c_str(), slot.parse->error.c_str());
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
        if (from_file)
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
                if (*state == cell_state::loaded)
                {
                    unload(*slot, *state);
                }
                drop(*slot, *state);
            }
        }
        if (!persistent_scene.empty() && scenes.find(persistent_scene) != nullptr)
        {
            scenes.unload(persistent_scene);
        }
        persistent_scene = {};
        layout.reset();
        statuses.clear();
        work.clear();
        stats = {};
    }

    void start_world(assets::world_layout next)
    {
        clear_world();
        if (!next.persistent_level.empty())
        {
            if (scene* level = load_scene_reference(scenes, next.persistent_level, true))
            {
                persistent_scene = scenes.name_of(*level);
            }
        }
        statuses.assign(next.cells.size(), cell_status{});
        work.assign(next.cells.size(), cell_work{});
        for (std::size_t index = 0; index < next.cells.size(); ++index)
        {
            work[index].cell.scene = world_streamer::scene_name(next.cells[index]);
            work[index].hlod.scene = world_streamer::hlod_scene_name(next.cells[index]);
        }
        LOG_INF("world: streaming %zu cells", next.cells.size());
        layout = std::move(next);
    }

    std::vector<source> gather_sources()
    {
        std::vector<source> sources;
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scenes.scene_at(index).each_visited<streaming_source_component>(
                [&sources](node& owner, streaming_source_component& component)
                { sources.push_back({owner.world_position(), std::max(component.radius, 0.0f)}); });
        }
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
            if (statuses[index].state == cell_state::loaded && scenes.find(work[index].cell.scene) == nullptr)
            {
                statuses[index].state = cell_state::unloaded;
                ++stats.cells_unloaded;
            }
            if (statuses[index].hlod == cell_state::loaded && scenes.find(work[index].hlod.scene) == nullptr)
            {
                statuses[index].hlod = cell_state::unloaded;
            }
        }
        return true;
    }

    // Unloads loaded cell @p index.
    void unload_cell(std::size_t index)
    {
        unload(work[index].cell, statuses[index].state);
        ++stats.cells_unloaded;
    }

    // Moves the reads and parses under way along.
    void advance_in_flight()
    {
        for (std::size_t index = 0; index < work.size(); ++index)
        {
            advance(work[index].cell, statuses[index].state, index, false);
            advance(work[index].hlod, statuses[index].hlod, index, true);
        }
    }

    // Decides what loads and unloads this update and does it: drops what
    // is on its way in past the margin, unloads what is loaded past it
    // (the farthest first, the first always and more while the update is
    // within the budget), makes room at the cell limit for a cell within a
    // source's radius by evicting the cell kept farthest outside one,
    // starts the reads of the cells within reach, nearest first, and
    // does the same for the HLODs by the HLOD distance.
    void stream(clock::time_point start)
    {
        const std::vector<source> sources = gather_sources();
        const assets::world_streaming_settings& settings = layout->streaming;
        const std::size_t count = layout->cells.size();

        advance_in_flight();

        // With no source anywhere (one destroyed and respawned, or disabled
        // for a frame), the cells and their HLODs stay as they are rather
        // than all unload.
        if (sources.empty())
        {
            for (cell_status& status : statuses)
            {
                status.gap = std::numeric_limits<float>::infinity();
            }
            return;
        }

        // How far each cell lies outside the nearest source's reach, and from the nearest source at all.
        std::vector<float> nearest(count, std::numeric_limits<float>::infinity());
        for (std::size_t index = 0; index < count; ++index)
        {
            float gap = std::numeric_limits<float>::infinity();
            for (const source& from : sources)
            {
                const float distance =
                    distance_to_box(from.position, layout->cells[index].min, layout->cells[index].max);
                gap = std::min(gap, distance - from.radius);
                nearest[index] = std::min(nearest[index], distance);
            }
            statuses[index].gap = gap;
        }
        const auto farthest_first = [this](std::size_t a, std::size_t b) { return statuses[a].gap > statuses[b].gap; };

        // What is on its way in past the margin is dropped (cheap); what is
        // loaded past it waits its turn to unload.
        std::vector<std::size_t> unloads;
        std::uint32_t active = 0;
        for (std::size_t index = 0; index < count; ++index)
        {
            cell_status& status = statuses[index];
            const bool keep = status.gap <= settings.unload_margin;
            if (in_flight(status.state) && !keep)
            {
                drop(work[index].cell, status.state);
            }
            else if (status.state == cell_state::loaded && !keep)
            {
                unloads.push_back(index);
            }
            if (status.state != cell_state::unloaded && status.state != cell_state::failed)
            {
                ++active;
            }
        }
        std::stable_sort(unloads.begin(), unloads.end(), farthest_first);

        // The cells within a source's radius to start, nearest first.
        std::vector<std::size_t> wanted;
        for (std::size_t index = 0; index < count; ++index)
        {
            if (statuses[index].state == cell_state::unloaded && statuses[index].gap <= 0.0f)
            {
                wanted.push_back(index);
            }
        }
        std::stable_sort(wanted.begin(),
                         wanted.end(),
                         [this](std::size_t a, std::size_t b) { return statuses[a].gap < statuses[b].gap; });

        // At the limit, the slots the wanted cells need come first from the
        // unloads already due, then from the cells kept by the margin alone,
        // the farthest first: one on its way in is dropped, a loaded one
        // joins the unloads. A cell within a radius is never evicted.
        const std::size_t free_slots = active < settings.max_loaded_cells ? settings.max_loaded_cells - active : 0;
        std::size_t short_by =
            wanted.size() > free_slots + unloads.size() ? wanted.size() - free_slots - unloads.size() : 0;
        if (short_by > 0)
        {
            std::vector<std::size_t> kept;
            for (std::size_t index = 0; index < count; ++index)
            {
                const cell_status& status = statuses[index];
                if (status.gap > 0.0f && status.gap <= settings.unload_margin &&
                    (in_flight(status.state) || status.state == cell_state::loaded))
                {
                    kept.push_back(index);
                }
            }
            std::stable_sort(kept.begin(), kept.end(), farthest_first);
            for (std::size_t victim = 0; victim < kept.size() && short_by > 0; ++victim, --short_by)
            {
                const std::size_t index = kept[victim];
                if (in_flight(statuses[index].state))
                {
                    drop(work[index].cell, statuses[index].state);
                    --active;
                }
                else
                {
                    unloads.push_back(index);
                }
            }
        }

        // The unloads, within the budget after the first. A cell that will draw its HLOD swaps to it in the same
        // update: its HLOD, read and parsed while the cell was beyond its radius (stream_hlods), is instantiated as
        // the cell goes, so the distance never shows a hole; while that HLOD is still being read or parsed, the
        // cell waits to unload.
        std::size_t done = 0;
        for (const std::size_t index : unloads)
        {
            if (done > 0 && milliseconds_since(start) >= static_cast<double>(settings.budget_ms))
            {
                break;
            }
            cell_state& hlod = statuses[index].hlod;
            const bool draws_hlod =
                has_hlod(index) && nearest[index] <= settings.hlod_distance + settings.unload_margin;
            if (draws_hlod && (hlod == cell_state::reading || hlod == cell_state::parsing))
            {
                continue;
            }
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
            if (active >= settings.max_loaded_cells)
            {
                break;
            }
            start_read(work[index].cell, statuses[index].state, layout->cells[index].scene, index, false);
            if (statuses[index].state == cell_state::reading)
            {
                ++active;
            }
        }

        stream_hlods(nearest);
    }

    // The HLODs: one shows while its cell is not loaded and a source is within the HLOD distance of its box, and
    // goes past that distance and the margin, or once its cell is loaded (hide_covered_hlods). While a cell is
    // loaded but beyond every source's radius, its HLOD is read and parsed ahead, left ready for the update the
    // cell unloads in to swap it in (stream). No more than the world's max_loaded_hlods are drawn, ready or
    // loading: the nearest first, and at that limit one within the distance takes the place of the one kept
    // farthest by the margin alone, never of one within the distance. An HLOD is a node, so its unloads are not
    // budgeted.
    void stream_hlods(const std::vector<float>& nearest)
    {
        const assets::world_streaming_settings& settings = layout->streaming;
        const std::size_t count = layout->cells.size();
        std::uint32_t active = 0;
        std::vector<std::size_t> wanted;
        std::vector<std::size_t> kept;
        for (std::size_t index = 0; index < count; ++index)
        {
            if (!has_hlod(index))
            {
                continue;
            }
            cell_state& hlod = statuses[index].hlod;
            const bool cell_loaded = statuses[index].state == cell_state::loaded;
            const bool within = nearest[index] <= settings.hlod_distance;
            // A loaded cell within a source's radius stays; its HLOD is neither drawn nor read ahead.
            const bool keep = nearest[index] <= settings.hlod_distance + settings.unload_margin &&
                              (!cell_loaded || statuses[index].gap > 0.0f);
            if (hlod == cell_state::loaded && (!keep || cell_loaded))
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
                if (!within)
                {
                    kept.push_back(index);
                }
            }
            else if (hlod == cell_state::unloaded && keep && within)
            {
                wanted.push_back(index);
            }
        }
        std::stable_sort(
            wanted.begin(), wanted.end(), [&nearest](std::size_t a, std::size_t b) { return nearest[a] < nearest[b]; });
        std::stable_sort(
            kept.begin(), kept.end(), [&nearest](std::size_t a, std::size_t b) { return nearest[a] > nearest[b]; });
        std::size_t victim = 0;
        for (const std::size_t index : wanted)
        {
            if (active >= settings.max_loaded_hlods)
            {
                if (victim == kept.size())
                {
                    break;
                }
                const std::size_t evicted = kept[victim++];
                cell_state& state = statuses[evicted].hlod;
                if (state == cell_state::loaded)
                {
                    unload(work[evicted].hlod, state);
                }
                else
                {
                    drop(work[evicted].hlod, state);
                }
                --active;
            }
            start_read(work[index].hlod, statuses[index].hlod, layout->cells[index].hlod, index, true);
            if (statuses[index].hlod == cell_state::reading)
            {
                ++active;
            }
        }
    }

    // The budgeted part: instantiating what is parsed, the cells nearest first and then the HLODs nearest first,
    // the first of them always.
    void instantiate_ready(clock::time_point start)
    {
        std::vector<std::size_t> cells;
        std::vector<std::size_t> hlods;
        for (std::size_t index = 0; index < statuses.size(); ++index)
        {
            if (statuses[index].state == cell_state::ready)
            {
                cells.push_back(index);
            }
            if (statuses[index].hlod == cell_state::ready)
            {
                hlods.push_back(index);
            }
        }
        const auto nearest_first = [this](std::size_t a, std::size_t b) { return statuses[a].gap < statuses[b].gap; };
        std::stable_sort(cells.begin(), cells.end(), nearest_first);
        std::stable_sort(hlods.begin(), hlods.end(), nearest_first);
        bool first = true;
        const auto within_budget = [&]()
        { return first || milliseconds_since(start) < static_cast<double>(layout->streaming.budget_ms); };
        for (const std::size_t index : cells)
        {
            if (!within_budget())
            {
                return;
            }
            scene& target = instantiate_slot(work[index].cell, statuses[index].state, true);
            // What the cell gave the nodes marked for save games, as a level loaded from its file records.
            mark_save_baseline(target);
            ++stats.cells_loaded;
            first = false;
        }
        for (const std::size_t index : hlods)
        {
            // A cell loaded, this update or before, draws itself: its HLOD stays ready for when it unloads.
            if (statuses[index].state == cell_state::loaded)
            {
                continue;
            }
            if (!within_budget())
            {
                return;
            }
            instantiate_slot(work[index].hlod, statuses[index].hlod, false);
            first = false;
        }
    }

    // A loaded cell draws itself: its HLOD goes in the update the cell came in, so the two never draw together
    // past it and nothing is left uncovered meanwhile. An HLOD read ahead for the cell stays (stream_hlods).
    void hide_covered_hlods()
    {
        for (std::size_t index = 0; index < statuses.size(); ++index)
        {
            if (statuses[index].state == cell_state::loaded && statuses[index].hlod == cell_state::loaded)
            {
                unload(work[index].hlod, statuses[index].hlod);
            }
        }
    }

    void count()
    {
        stats.loaded = 0;
        stats.pending = 0;
        stats.hlods = 0;
        for (const cell_status& status : statuses)
        {
            if (status.state == cell_state::loaded)
            {
                ++stats.loaded;
            }
            else if (in_flight(status.state))
            {
                ++stats.pending;
            }
            if (status.hlod == cell_state::loaded)
            {
                ++stats.hlods;
            }
        }
        stats.peak_loaded = std::max(stats.peak_loaded, stats.loaded);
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
    load_world(std::move(*layout));
    return true;
}

void runtime::world_streamer::load_world(assets::world_layout layout)
{
    m_state->requested = std::move(layout);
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
        assets::world_layout next = std::move(*self.requested);
        self.requested.reset();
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
    self.stream(start);
    self.instantiate_ready(start);
    self.hide_covered_hlods();
    self.count();
    self.stats.last_ms = milliseconds_since(start);
    self.stats.peak_ms = std::max(self.stats.peak_ms, self.stats.last_ms);
}

const runtime::world_streaming_stats& runtime::world_streamer::stats() const noexcept
{
    return m_state->stats;
}
