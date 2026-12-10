// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The scene manager's asynchronous loads (scene_manager::load_async): read on
// the I/O thread, parsed on the job pool, instantiated on the main thread.

#define LOG_CATEGORY "scene"

#include <runtime/scene_manager.hpp>

#include <algorithm>
#include <atomic>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <utility>

#include <assets/asset_database.hpp>
#include <assets/scene_objects.hpp>
#include <core/guid.hpp>
#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/scene_serializer.hpp>

namespace runtime::detail
{
    // An asset file a scene's text may name, by its path and its GUID, and the file that is read for it (the cooked
    // file that stands in for the source, in cooked content).
    struct scene_load_candidate
    {
        std::string path;
        std::string guid;
        std::string file;
    };

    // What a parse job hands back, shared with it so a load dropped meanwhile leaves it nothing to touch.
    struct scene_load_parse
    {
        std::atomic<bool> done{false};
        std::optional<scene_document> document;
        std::string error;
        // The files the scene's text names, in the order of the candidates.
        std::vector<std::string> references;
    };

    struct scene_load_state
    {
        enum class phase
        {
            reading,
            parsing,
            references,
            done,
            failed,
        };

        phase stage{phase::reading};
        std::filesystem::path path;
        core::string_id name;
        load_mode mode{load_mode::single};
        core::io_ticket ticket;
        std::shared_ptr<scene_load_parse> parse;
        std::vector<std::string> references;
        std::vector<core::io_ticket> reads;
        std::size_t files_read{0};
        std::size_t files_total{1};
        std::string error;
    };
} // namespace runtime::detail

namespace
{
    using runtime::detail::scene_load_candidate;
    using runtime::detail::scene_load_parse;
    using runtime::detail::scene_load_state;
    using phase = scene_load_state::phase;

    // What an empty handle reports.
    const std::string k_no_error;
    const std::filesystem::path k_no_path;

    // @p parts one after another.
    std::string joined(std::initializer_list<std::string_view> parts)
    {
        std::string text;
        for (const std::string_view part : parts)
        {
            text.append(part);
        }
        return text;
    }

    std::string text_of(const std::vector<std::byte>& bytes)
    {
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    void fail(scene_load_state& load, std::string error)
    {
        LOG_ERR("scene load: %s", error.c_str());
        load.error = std::move(error);
        load.stage = phase::failed;
        load.ticket = {};
        load.reads.clear();
        load.parse.reset();
    }

    // Every asset of @p database a scene may name, but the scene itself.
    std::vector<scene_load_candidate> candidates_of(const assets::asset_database* database,
                                                    const std::filesystem::path& scene)
    {
        std::vector<scene_load_candidate> candidates;
        if (database == nullptr)
        {
            return candidates;
        }
        const std::string self = core::os::generic_path_to_utf8(scene.lexically_normal());
        candidates.reserve(database->records().size());
        for (const assets::asset_record& record : database->records())
        {
            if (record.path == self)
            {
                continue;
            }
            candidates.push_back(scene_load_candidate{
                record.path, record.guid.to_string(), record.cooked.empty() ? record.path : record.cooked});
        }
        return candidates;
    }

    // Parses the scene file @p path read as @p bytes into @p parsed, and finds the files of @p candidates its text,
    // or a split scene's object files' text, names. Runs on a job, or on the main thread without a job pool.
    void parse_scene(scene_load_parse& parsed,
                     const std::filesystem::path& path,
                     const std::vector<std::byte>& bytes,
                     const std::vector<scene_load_candidate>& candidates)
    {
        std::string text = text_of(bytes);
        const bool split = assets::is_split_scene(text);
        // A split scene's object files are read here, as the document joins them.
        parsed.document = split ? runtime::scene_document::read(path, &parsed.error)
                                : runtime::scene_document::parse(text, &parsed.error);
        if (parsed.document.has_value() && split)
        {
            const std::filesystem::path objects = assets::scene_objects_directory(path);
            for (const std::string& name : core::default_vfs().list_directory(objects))
            {
                std::string object;
                if (core::default_vfs().read_text_file(objects / core::os::utf8_path(name), object))
                {
                    text += object;
                }
            }
        }
        if (parsed.document.has_value())
        {
            for (const scene_load_candidate& candidate : candidates)
            {
                if (text.find(candidate.path) != std::string::npos || text.find(candidate.guid) != std::string::npos)
                {
                    parsed.references.push_back(candidate.file);
                }
            }
            std::sort(parsed.references.begin(), parsed.references.end());
            parsed.references.erase(std::unique(parsed.references.begin(), parsed.references.end()),
                                    parsed.references.end());
        }
        parsed.done.store(true, std::memory_order_release);
    }
} // namespace

namespace runtime
{
    bool scene_load::done() const noexcept
    {
        return m_state != nullptr &&
               (m_state->stage == scene_load_state::phase::done || m_state->stage == scene_load_state::phase::failed);
    }

    bool scene_load::failed() const noexcept
    {
        return m_state != nullptr && m_state->stage == scene_load_state::phase::failed;
    }

    const std::string& scene_load::error() const noexcept
    {
        if (m_state == nullptr)
        {
            return k_no_error;
        }
        return m_state->error;
    }

    std::size_t scene_load::files_read() const noexcept
    {
        return m_state != nullptr ? m_state->files_read : 0;
    }

    std::size_t scene_load::files_total() const noexcept
    {
        return m_state != nullptr ? m_state->files_total : 0;
    }

    float scene_load::progress() const noexcept
    {
        if (m_state == nullptr)
        {
            return 0.0f;
        }
        if (m_state->stage == scene_load_state::phase::done)
        {
            return 1.0f;
        }
        return m_state->files_total == 0
                   ? 0.0f
                   : static_cast<float>(m_state->files_read) / static_cast<float>(m_state->files_total);
    }

    const std::filesystem::path& scene_load::path() const noexcept
    {
        if (m_state == nullptr)
        {
            return k_no_path;
        }
        return m_state->path;
    }

    core::string_id scene_load::scene_name() const noexcept
    {
        return m_state != nullptr ? m_state->name : core::string_id{};
    }

    scene_load scene_manager::load_async(std::string_view reference, load_mode mode)
    {
        auto load = std::make_shared<scene_load_state>();
        load->mode = mode;
        if (const std::optional<core::guid> id = core::guid::parse(reference))
        {
            const assets::asset_database* database = m_services != nullptr ? m_services->asset_database : nullptr;
            const std::optional<std::string> path = database != nullptr ? database->path_of(*id) : std::nullopt;
            if (!path.has_value())
            {
                fail(*load, joined({"the asset database knows no scene ", reference}));
                return scene_load{load};
            }
            load->path = core::os::utf8_path(*path);
        }
        else
        {
            load->path = core::os::utf8_path(std::string{reference});
        }
        load->name = scene_name_of_file(load->path);
        if (core::async_io* io = m_services != nullptr ? m_services->io : nullptr; io != nullptr)
        {
            load->ticket = io->read({.path = load->path});
        }
        m_loads.push_back(load);
        return scene_load{load};
    }

    void scene_manager::pump_loads()
    {
        if (m_updating)
        {
            LOG_ERR("scene load: the loads cannot be moved along while the scenes are updating");
            return;
        }
        core::async_io* io = m_services != nullptr ? m_services->io : nullptr;
        core::job_pool* jobs = m_services != nullptr ? m_services->jobs : nullptr;
        const assets::asset_database* database = m_services != nullptr ? m_services->asset_database : nullptr;
        // A copy: an instantiation may not reach the list, but a load asked for from a component's on_attach would.
        const std::vector<std::shared_ptr<scene_load_state>> loads = m_loads;
        for (const std::shared_ptr<scene_load_state>& handle : loads)
        {
            scene_load_state& load = *handle;
            const std::string label = core::os::path_to_utf8(load.path);
            if (load.stage == phase::reading)
            {
                std::vector<std::byte> bytes;
                if (load.ticket.valid())
                {
                    if (!load.ticket.ready())
                    {
                        continue;
                    }
                    if (load.ticket.status() != core::io_status::done)
                    {
                        fail(load, joined({"could not read ", label, ": ", load.ticket.error()}));
                        continue;
                    }
                    bytes = load.ticket.take_bytes();
                    load.ticket = {};
                }
                else if (std::string error; !core::default_vfs().read_file(load.path, bytes, &error))
                {
                    fail(load, joined({"could not read ", label, ": ", error}));
                    continue;
                }
                load.files_read = 1;
                load.parse = std::make_shared<scene_load_parse>();
                if (jobs != nullptr)
                {
                    jobs->dispatch([parsed = load.parse,
                                    path = load.path,
                                    read = std::make_shared<std::vector<std::byte>>(std::move(bytes)),
                                    candidates = std::make_shared<std::vector<scene_load_candidate>>(candidates_of(
                                        database, load.path))] { parse_scene(*parsed, path, *read, *candidates); });
                }
                else
                {
                    parse_scene(*load.parse, load.path, bytes, candidates_of(database, load.path));
                }
                load.stage = phase::parsing;
            }
            if (load.stage == phase::parsing)
            {
                if (!load.parse->done.load(std::memory_order_acquire))
                {
                    continue;
                }
                if (!load.parse->document.has_value())
                {
                    fail(load, joined({"could not parse ", label, ": ", load.parse->error}));
                    continue;
                }
                load.references = load.parse->references;
                load.files_total = 1 + load.references.size();
                for (const std::string& reference : load.references)
                {
                    load.reads.push_back(io != nullptr ? io->read({.path = core::os::utf8_path(reference)})
                                                       : core::io_ticket{});
                }
                load.stage = phase::references;
            }
            if (load.stage == phase::references)
            {
                std::size_t read = 1;
                bool waiting = false;
                for (std::size_t index = 0; index < load.reads.size() && load.stage == phase::references; ++index)
                {
                    core::io_ticket& ticket = load.reads[index];
                    if (!ticket.valid())
                    {
                        // Without an I/O thread the file is read here, on the main thread, once.
                        std::vector<std::byte> bytes;
                        std::string error;
                        if (!core::default_vfs().read_file(core::os::utf8_path(load.references[index]), bytes, &error))
                        {
                            fail(load,
                                 joined({label,
                                         " references ",
                                         load.references[index],
                                         ", which could not be read: ",
                                         error}));
                            break;
                        }
                        ++read;
                        continue;
                    }
                    if (!ticket.ready())
                    {
                        waiting = true;
                        continue;
                    }
                    if (ticket.status() != core::io_status::done)
                    {
                        fail(load,
                             label + " references " + load.references[index] +
                                 ", which could not be read: " + ticket.error());
                        break;
                    }
                    ++read;
                }
                if (load.stage != phase::references)
                {
                    continue;
                }
                load.files_read = read;
                if (waiting)
                {
                    continue;
                }
                load.reads.clear();
                if (load_scene(*this, *load.parse->document, load.path, load.mode == load_mode::additive) == nullptr)
                {
                    fail(load, joined({"could not load ", label}));
                    continue;
                }
                load.parse.reset();
                load.files_read = load.files_total;
                load.stage = phase::done;
            }
        }
        std::erase_if(m_loads,
                      [](const std::shared_ptr<scene_load_state>& load)
                      { return load->stage == phase::done || load->stage == phase::failed; });
    }
} // namespace runtime
