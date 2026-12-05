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
    // What the main thread keeps of one cell besides its status.
    struct cell_work
    {
        core::io_ticket ticket;
        std::shared_ptr<parse_slot> parse;
        core::string_id scene;
        std::filesystem::path path;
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

    void drop(std::size_t index)
    {
        cell_work& cell = work[index];
        if (cell.ticket.valid())
        {
            cell.ticket.cancel();
        }
        cell.ticket = {};
        cell.parse.reset();
        statuses[index].state = cell_state::unloaded;
    }

    void clear_world()
    {
        if (!layout)
        {
            return;
        }
        for (std::size_t index = 0; index < work.size(); ++index)
        {
            if (statuses[index].state == cell_state::loaded && scenes.find(work[index].scene) != nullptr)
            {
                scenes.unload(work[index].scene);
            }
            drop(index);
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
            work[index].scene = world_streamer::scene_name(next.cells[index]);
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

    // Starts reading cell @p index's scene file.
    void start_read(std::size_t index)
    {
        const assets::world_cell& cell = layout->cells[index];
        const std::optional<std::filesystem::path> path = resolve(cell.scene);
        if (!path)
        {
            LOG_ERR("world: cell '%s' names the scene '%s', which the asset database does not know",
                    cell.name.c_str(),
                    cell.scene.c_str());
            statuses[index].state = cell_state::failed;
            return;
        }
        work[index].path = *path;
        work[index].ticket = io.read({.path = *path});
        statuses[index].state = cell_state::reading;
    }

    // Hands a read cell's bytes to the job pool to parse.
    void start_parse(std::size_t index)
    {
        cell_work& cell = work[index];
        if (cell.ticket.status() != core::io_status::done)
        {
            LOG_ERR("world: cell '%s' could not be read: %s",
                    layout->cells[index].name.c_str(),
                    cell.ticket.error().c_str());
            cell.ticket = {};
            statuses[index].state = cell_state::failed;
            return;
        }
        auto slot = std::make_shared<parse_slot>();
        cell.parse = slot;
        jobs.dispatch(
            [slot, bytes = std::make_shared<std::vector<std::byte>>(cell.ticket.take_bytes())]
            {
                const std::string_view text{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
                slot->document = scene_document::parse(text, &slot->error);
                slot->done.store(true, std::memory_order_release);
            });
        cell.ticket = {};
        statuses[index].state = cell_state::parsing;
    }

    void instantiate_cell(std::size_t index)
    {
        cell_work& cell = work[index];
        scene& target = scenes.load(cell.scene, load_mode::additive);
        target.set_source_path(cell.path);
        instantiate(*cell.parse->document, target.root);
        // What the cell gave the nodes marked for save games, as a level loaded from its file records.
        mark_save_baseline(target);
        cell.parse.reset();
        statuses[index].state = cell_state::loaded;
        ++stats.cells_loaded;
    }

    // A cell on its way in: its read or parse under way, or parsed and waiting.
    static bool in_flight(cell_state state) noexcept
    {
        return state == cell_state::reading || state == cell_state::parsing || state == cell_state::ready;
    }

    // Whether the scenes the world loaded are still there. A single-mode
    // load elsewhere (a script's, a save game's) unloads every scene but
    // the persistent one: a cell it took is unloaded again, to stream back
    // in while it is in range; without its persistent level, the world has
    // ended. Returns false when it has.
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
            if (statuses[index].state == cell_state::loaded && scenes.find(work[index].scene) == nullptr)
            {
                statuses[index].state = cell_state::unloaded;
                ++stats.cells_unloaded;
            }
        }
        return true;
    }

    // Unloads loaded cell @p index.
    void unload_cell(std::size_t index)
    {
        if (scenes.find(work[index].scene) != nullptr)
        {
            scenes.unload(work[index].scene);
        }
        statuses[index].state = cell_state::unloaded;
        ++stats.cells_unloaded;
    }

    // Moves the reads and parses under way along.
    void advance_in_flight()
    {
        for (std::size_t index = 0; index < work.size(); ++index)
        {
            cell_work& cell = work[index];
            if (statuses[index].state == cell_state::reading && cell.ticket.ready())
            {
                start_parse(index);
            }
            else if (statuses[index].state == cell_state::parsing && cell.parse->done.load(std::memory_order_acquire))
            {
                if (cell.parse->document)
                {
                    statuses[index].state = cell_state::ready;
                }
                else
                {
                    LOG_ERR("world: cell '%s' could not be parsed: %s",
                            layout->cells[index].name.c_str(),
                            cell.parse->error.c_str());
                    cell.parse.reset();
                    statuses[index].state = cell_state::failed;
                }
            }
        }
    }

    // Decides what loads and unloads this update and does it: drops what
    // is on its way in past the margin, unloads what is loaded past it
    // (the farthest first, the first always and more while the update is
    // within the budget), makes room at the cell limit for a cell within a
    // source's radius by evicting the cell kept farthest outside one, and
    // starts the reads of the cells within reach, nearest first.
    void stream(clock::time_point start)
    {
        const std::vector<source> sources = gather_sources();
        const assets::world_streaming_settings& settings = layout->streaming;
        const std::size_t count = layout->cells.size();

        advance_in_flight();

        // With no source anywhere (one destroyed and respawned, or disabled
        // for a frame), the cells stay as they are rather than all unload.
        if (sources.empty())
        {
            for (cell_status& status : statuses)
            {
                status.gap = std::numeric_limits<float>::infinity();
            }
            return;
        }

        // How far each cell lies outside the nearest source's reach.
        for (std::size_t index = 0; index < count; ++index)
        {
            float gap = std::numeric_limits<float>::infinity();
            for (const source& from : sources)
            {
                gap = std::min(gap,
                               distance_to_box(from.position, layout->cells[index].min, layout->cells[index].max) -
                                   from.radius);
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
                drop(index);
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
                    drop(index);
                    --active;
                }
                else
                {
                    unloads.push_back(index);
                }
            }
        }

        // The unloads, within the budget after the first.
        for (std::size_t position = 0; position < unloads.size(); ++position)
        {
            if (position > 0 && milliseconds_since(start) >= static_cast<double>(settings.budget_ms))
            {
                break;
            }
            unload_cell(unloads[position]);
            --active;
        }

        for (const std::size_t index : wanted)
        {
            if (active >= settings.max_loaded_cells)
            {
                break;
            }
            start_read(index);
            if (statuses[index].state == cell_state::reading)
            {
                ++active;
            }
        }
    }

    // The budgeted part: instantiating the parsed cells, nearest first, the first always.
    void instantiate_ready(clock::time_point start)
    {
        std::vector<std::size_t> ready;
        for (std::size_t index = 0; index < statuses.size(); ++index)
        {
            if (statuses[index].state == cell_state::ready)
            {
                ready.push_back(index);
            }
        }
        std::stable_sort(ready.begin(),
                         ready.end(),
                         [this](std::size_t a, std::size_t b) { return statuses[a].gap < statuses[b].gap; });
        bool first = true;
        for (const std::size_t index : ready)
        {
            if (!first && milliseconds_since(start) >= static_cast<double>(layout->streaming.budget_ms))
            {
                break;
            }
            instantiate_cell(index);
            first = false;
        }
    }

    void count()
    {
        stats.loaded = 0;
        stats.pending = 0;
        for (const cell_status& status : statuses)
        {
            if (status.state == cell_state::loaded)
            {
                ++stats.loaded;
            }
            else if (status.state == cell_state::reading || status.state == cell_state::parsing ||
                     status.state == cell_state::ready)
            {
                ++stats.pending;
            }
        }
        stats.peak_loaded = std::max(stats.peak_loaded, stats.loaded);
    }
};

runtime::world_streamer::world_streamer(scene_manager& scenes, core::async_io& io, core::job_pool& jobs)
    : m_state{std::make_unique<state>(scenes, io, jobs)}
{
}

runtime::world_streamer::~world_streamer()
{
    // The cells' reads are cancelled; a parse still running owns its slot and finishes into it.
    for (std::size_t index = 0; index < m_state->work.size(); ++index)
    {
        m_state->drop(index);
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
    self.count();
    self.stats.last_ms = milliseconds_since(start);
    self.stats.peak_ms = std::max(self.stats.peak_ms, self.stats.last_ms);
}

const runtime::world_streaming_stats& runtime::world_streamer::stats() const noexcept
{
    return m_state->stats;
}
