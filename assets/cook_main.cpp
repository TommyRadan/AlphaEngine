// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file cook_main.cpp
 * @brief @c alpha_cook, the cook step's command line: cooks a project's
 *        source content into a directory a shipped build runs from (see
 *        assets/cook.hpp).
 *
 * @code
 * alpha_cook [--archive] [--frozen] [--engine-content <dir>] [--engine-asset engine:/<path>]...
 *            [--ddc <dir>] [--ddc-shared <dir or http://host:port>] [--ddc-token <token>]
 *            [--ddc-limit <MiB>] [--no-ddc] [--patch-against <release_manifest.json>] [--jobs <n>]
 *            <project.json or its directory> <output directory>
 * alpha_cook --ddc-trim [--ddc <dir>] [--ddc-limit <MiB>]
 * alpha_cook --worker <url> --ddc-shared <dir or http://host:port> [--token <token>] [--ddc-token <token>]
 * <game> --project <output directory>
 * @endcode
 *
 * The engine's content (assets/engine_content.hpp) is @c --engine-content,
 * else the @c engine_content directory beside @c alpha_cook, else the
 * source tree's the tool was built from; the cook keeps the engine assets
 * the project uses, and each @c --engine-asset besides (what a native game
 * module loads). @c --frozen cooks from the meta files as they are and
 * fails, naming each file, where a source has no meta or a meta would be
 * rewritten (@c cook_options::frozen), as a build machine cooks.
 * @c --patch-against cooks a content patch besides: an archive per chunk
 * holding what changed since the release whose manifest it names
 * (assets/release_manifest.hpp, @c cook_options::patch_against).
 * @c --jobs cooks that many assets at once (@c cook_options::jobs: the
 * hardware's threads by default), the output the same whatever the number.
 *
 * The processors' output goes through the derived data cache
 * (assets/derived_data_cache.hpp): its local store is @c --ddc, else
 * @c ALPHAENGINE_DDC, else the user's cache directory; its shared store
 * @c --ddc-shared, else @c ALPHAENGINE_DDC_SHARED, else none — a folder,
 * or an @c alpha_ddc_server's @c http:// URL, sent @c --ddc-token (else
 * @c ALPHAENGINE_DDC_TOKEN) — the local
 * store is trimmed to @c --ddc-limit MiB (10 GiB by default) after the
 * cook. @c --no-ddc cooks everything with no cache, and @c --ddc-trim
 * trims the local store and cooks nothing.
 *
 * The first form takes @c --coordinator @c <url> (and @c --token, else
 * @c ALPHAENGINE_BUILD_COORDINATOR_TOKEN) with a shared store, to hand the
 * assets another machine can cook (@c assets::remote_cook_unit) to the
 * workers of a build coordinator (assets/build_coordinator.hpp,
 * @c alpha_build_coordinator) before it cooks: each unit's files go into
 * the shared store, a worker of the same engine version, operating system
 * and features (@c alpha_cook @c --worker) cooks it into the shared store
 * under the key the cook takes it by, and this run cooks the units no
 * worker took; then it cooks as it would without one, taking from the
 * cache what the workers made, so the output is the same bytes whatever
 * they did. A worker cooks one unit at a time until it is stopped;
 * @c --exit-after @c <n> makes it exit on leasing its @c n th unit without
 * completing it, as a worker that dies does.
 *
 * A tool of its own rather than a mode of the engine: it needs the CPU
 * importers and nothing else, so it starts no window, GPU device, audio
 * device or scripting, links none of them, and runs on a build machine
 * with no display or Vulkan driver. Exits 0 when every asset cooked, 1
 * when one failed and 2 on bad arguments.
 */

#define LOG_CATEGORY "cook"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/build_coordinator.hpp>
#include <assets/cook.hpp>
#include <assets/ddc_http.hpp>
#include <assets/derived_data_cache.hpp>
#include <assets/engine_content.hpp>
#include <assets/release_manifest.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>

namespace
{
    constexpr const char* k_usage =
        "usage: alpha_cook [--archive] [--frozen] [--engine-content <dir>] [--engine-asset engine:/<path>]...\n"
        "                  [--ddc <dir>] [--ddc-shared <dir or http://host:port>] [--ddc-token <token>]\n"
        "                  [--ddc-limit <MiB>] [--no-ddc] [--patch-against <release_manifest.json>] [--jobs <n>]\n"
        "                  [--coordinator <url> [--token <token>]] <project.json or its directory> <output directory>\n"
        "Cooks the project's content, with the engine assets it uses, into <output directory>/content\n"
        "and writes <output directory>/project.json, which a game's executable runs with\n"
        "`--project <output directory>`. --archive packs the content into\n"
        "<output directory>/content.apak instead.\n"
        "--engine-content names the engine's content directory (by default the engine_content\n"
        "directory beside alpha_cook, else the engine's source tree's); --engine-asset keeps an\n"
        "engine asset the project's content does not name. --frozen writes no meta file: a source\n"
        "without one, or a meta that would be rewritten, fails the cook and is named. --jobs cooks <n>\n"
        "assets at once (by default the hardware's threads); the output is the same whatever <n>.\n"
        "The derived data cache keeps what the processors made by their inputs: --ddc <dir> is its\n"
        "local store (else ALPHAENGINE_DDC, else the user's cache directory), --ddc-shared <dir> a\n"
        "store shared with other machines (else ALPHAENGINE_DDC_SHARED), trimmed to --ddc-limit MiB\n"
        "(10 GiB) after the cook; --no-ddc cooks without it. `alpha_cook --ddc-trim` only trims.\n"
        "--ddc-shared may name an alpha_ddc_server instead, http://<host>:<port>, sent --ddc-token\n"
        "(else ALPHAENGINE_DDC_TOKEN).\n"
        "Every cook writes <output directory>/release_manifest.json, what it released. --patch-against\n"
        "<release_manifest.json> also writes, for each chunk, a patch of what changed since that release\n"
        "beside the content, content[.<chunk>].patch.<content_version>.apak, which the engine mounts\n"
        "above the release.\n"
        "--coordinator <url> (--token, else ALPHAENGINE_BUILD_COORDINATOR_TOKEN) hands the assets another\n"
        "machine can cook to the workers of alpha_build_coordinator at <url> through the --ddc-shared store;\n"
        "the cook is the same bytes as without one. `alpha_cook --worker <url> --ddc-shared <store>` runs as\n"
        "such a worker until stopped.\n";

    /** @brief The tool a worker registers as and a job names (assets/build_coordinator.hpp). */
    constexpr std::string_view k_tool = "alpha_cook";

    // The key a unit's input file is held under in the derived data cache, by its bytes.
    std::string input_key(const std::filesystem::path& file)
    {
        assets::derived_data_key key{"cook_input", 1};
        key.add_file("file", file);
        return key.finish();
    }

    /**
     * @brief Hands the cook's remote units to the workers of a build coordinator: each unit's files go into the
     *        derived data cache, whose shared store the workers read them from and write the units' output to.
     */
    class coordinator_distributor final : public assets::cook_distributor
    {
    public:
        coordinator_distributor(assets::build_coordinator_client& client,
                                assets::derived_data_cache& cache,
                                unsigned int jobs)
            : m_client{client}, m_cache{cache}, m_jobs{jobs}
        {
        }

        void distribute(const std::vector<assets::remote_cook_unit>& units,
                        const std::function<void(std::size_t)>& cook_here) override
        {
            std::vector<std::string> payloads;
            payloads.reserve(units.size());
            for (const assets::remote_cook_unit& unit : units)
            {
                nlohmann::json files = nlohmann::json::array();
                for (const auto& [path, file] : unit.files)
                {
                    std::vector<std::byte> bytes;
                    std::string key = input_key(file);
                    if (!core::os::read_file(file, bytes) || !m_cache.put(key, bytes))
                    {
                        key.clear();
                    }
                    files.push_back(nlohmann::json::array({path, key}));
                }
                payloads.push_back(nlohmann::json{
                    {"path", unit.record.path},
                    {"importer", unit.record.importer},
                    {"guid", unit.record.guid.to_string()},
                    {"settings", unit.record.settings},
                    {"files",
                     std::move(files)}}.dump());
            }
            assets::run_distributed_job(m_client, k_tool, assets::cook_identity(), payloads, m_jobs, cook_here);
        }

    private:
        assets::build_coordinator_client& m_client;
        assets::derived_data_cache& m_cache;
        unsigned int m_jobs;
    };

    // Whether @p file is a relative path that stays below the directory it is joined to.
    bool stays_below(const std::filesystem::path& file)
    {
        if (file.empty() || file.is_absolute() || file.has_root_name())
        {
            return false;
        }
        for (const std::filesystem::path& part : file)
        {
            if (part == "..")
            {
                return false;
            }
        }
        return true;
    }

    // A worker's unit: its files read from @p cache and laid out under @p scratch at their paths, then cooked into
    // @p cache, then removed. False, with @p error set, when it does not cook.
    bool cook_remote_unit(const std::string& payload,
                          const std::filesystem::path& scratch,
                          assets::derived_data_cache& cache,
                          std::string& error)
    {
        std::vector<std::filesystem::path> laid_out;
        const auto clean = [&]
        {
            std::error_code ignored;
            for (const std::filesystem::path& file : laid_out)
            {
                std::filesystem::remove(file, ignored);
            }
        };
        try
        {
            const nlohmann::json unit = nlohmann::json::parse(payload);
            assets::asset_record record;
            record.path = unit.at("path").get<std::string>();
            record.importer = unit.at("importer").get<std::string>();
            record.guid = core::guid::parse(unit.at("guid").get<std::string>()).value_or(core::guid{});
            record.settings = unit.at("settings");
            for (const nlohmann::json& entry : unit.at("files"))
            {
                const std::string path = entry.at(0).get<std::string>();
                const std::string key = entry.at(1).get<std::string>();
                if (!stays_below(core::os::utf8_path(path)))
                {
                    error = "the unit names a file outside its content root: " + path;
                    clean();
                    return false;
                }
                const std::optional<std::vector<std::byte>> bytes = key.empty() ? std::nullopt : cache.get(key);
                if (!bytes.has_value())
                {
                    error = "the shared cache holds no " + path;
                    clean();
                    return false;
                }
                const std::filesystem::path file = scratch / core::os::utf8_path(path);
                std::error_code ignored;
                std::filesystem::create_directories(file.parent_path(), ignored);
                std::string write_error;
                if (!core::os::write_file(file, bytes->data(), bytes->size(), &write_error))
                {
                    error = "cannot lay out ";
                    error += path;
                    error += ": ";
                    error += write_error;
                    clean();
                    return false;
                }
                laid_out.push_back(file);
            }
            const bool cooked = assets::cook_into_cache(scratch, record, cache, &error);
            clean();
            return cooked;
        }
        catch (const std::exception& e)
        {
            error = e.what();
            clean();
            return false;
        }
    }
} // namespace

int main(int argc, char** argv)
{
    if (argc == 2 && (std::string_view{argv[1]} == "--help" || std::string_view{argv[1]} == "-h"))
    {
        std::fputs(k_usage, stdout);
        return 0;
    }
    assets::cook_options options;
    std::vector<std::string_view> positional;
    bool engine_root_given = false;
    bool use_cache = true;
    bool trim_only = false;
    std::filesystem::path cache_local;
    // As given: a folder, or a server's http:// URL, which a path would not keep whole.
    std::string shared_text;
    std::optional<std::string> cache_token;
    std::uint64_t cache_limit = assets::derived_data_cache::default_limit;
    std::optional<std::string> worker_url;
    std::optional<std::string> coordinator_url;
    std::optional<std::string> coordinator_token;
    std::size_t exit_after = 0;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view argument{argv[i]};
        if (argument == "--archive")
        {
            options.archive = true;
        }
        else if (argument == "--frozen")
        {
            options.frozen = true;
        }
        else if (argument == "--no-ddc")
        {
            use_cache = false;
        }
        else if (argument == "--ddc-trim")
        {
            trim_only = true;
        }
        else if (argument == "--patch-against" && i + 1 < argc)
        {
            const std::filesystem::path manifest = core::os::utf8_path(argv[++i]);
            std::string text;
            std::string error;
            std::optional<assets::release_manifest> release;
            if (core::os::read_text_file(manifest, text, &error))
            {
                release = assets::parse_release_manifest(text, error);
            }
            if (!release.has_value())
            {
                std::fprintf(stderr,
                             "alpha_cook: --patch-against %s: %s\n",
                             core::os::path_to_utf8(manifest).c_str(),
                             error.c_str());
                return 2;
            }
            options.patch_against = std::move(release);
        }
        else if (argument == "--ddc-token" && i + 1 < argc)
        {
            cache_token = std::string{argv[++i]};
        }
        else if ((argument == "--ddc" || argument == "--ddc-shared") && i + 1 < argc)
        {
            if (argument == "--ddc")
            {
                cache_local = core::os::utf8_path(argv[++i]);
            }
            else
            {
                shared_text = argv[++i];
            }
        }
        else if (argument == "--jobs" && i + 1 < argc)
        {
            const std::string_view value{argv[++i]};
            if (std::from_chars(value.data(), value.data() + value.size(), options.jobs).ec != std::errc{})
            {
                std::fputs(k_usage, stderr);
                return 2;
            }
        }
        else if (argument == "--ddc-limit" && i + 1 < argc)
        {
            const std::string_view value{argv[++i]};
            std::uint64_t mebibytes = 0;
            if (std::from_chars(value.data(), value.data() + value.size(), mebibytes).ec != std::errc{})
            {
                std::fputs(k_usage, stderr);
                return 2;
            }
            cache_limit = mebibytes << 20;
        }
        else if ((argument == "--engine-content" || argument == "--engine-asset") && i + 1 < argc)
        {
            const std::string_view value{argv[++i]};
            if (argument == "--engine-content")
            {
                options.engine_root = core::os::utf8_path(value);
                engine_root_given = true;
            }
            else
            {
                options.engine_assets.emplace_back(value);
            }
        }
        else if ((argument == "--worker" || argument == "--coordinator" || argument == "--token") && i + 1 < argc)
        {
            (argument == "--worker"        ? worker_url
             : argument == "--coordinator" ? coordinator_url
                                           : coordinator_token) = std::string{argv[++i]};
        }
        else if (argument == "--exit-after" && i + 1 < argc)
        {
            const std::string_view value{argv[++i]};
            if (std::from_chars(value.data(), value.data() + value.size(), exit_after).ec != std::errc{})
            {
                std::fputs(k_usage, stderr);
                return 2;
            }
        }
        else if (argument.starts_with("--"))
        {
            std::fputs(k_usage, stderr);
            return 2;
        }
        else
        {
            positional.push_back(argument);
        }
    }
    if (positional.size() != (trim_only || worker_url.has_value() ? 0u : 2u) ||
        (worker_url.has_value() && (coordinator_url.has_value() || trim_only)))
    {
        std::fputs(k_usage, stderr);
        return 2;
    }
    core::logging::init(argc, argv);
    if (!coordinator_token.has_value())
    {
        coordinator_token =
            core::os::environment_variable("ALPHAENGINE_BUILD_COORDINATOR_TOKEN").value_or(std::string{});
    }
    // A worker's local store is its own, so a hit there is one it also put into the shared store, which the
    // senders read.
    std::filesystem::path worker_scratch;
    if (worker_url.has_value())
    {
        worker_scratch =
            std::filesystem::temp_directory_path() / ("alpha_cook_worker_" + core::guid::generate().to_string());
        cache_local = worker_scratch / "ddc";
    }
    if (cache_local.empty())
    {
        cache_local = assets::derived_data_cache::default_local_directory();
    }
    if (shared_text.empty())
    {
        if (const std::optional<std::string> shared = core::os::environment_variable("ALPHAENGINE_DDC_SHARED"))
        {
            shared_text = *shared;
        }
    }
    // A shared store named by an http:// URL is a server (assets/ddc_http.hpp), not a folder.
    std::optional<assets::http_ddc_remote> remote;
    std::filesystem::path cache_shared;
    if (shared_text.starts_with("http://"))
    {
        const std::optional<assets::http_url> url = assets::parse_http_url(shared_text);
        if (!url.has_value())
        {
            LOG_ERR("cook: '%s' is not an http:// URL of a derived data cache server", shared_text.c_str());
            return 2;
        }
        remote.emplace(*url,
                       cache_token.value_or(core::os::environment_variable("ALPHAENGINE_DDC_TOKEN").value_or("")));
    }
    else if (!shared_text.empty())
    {
        cache_shared = core::os::utf8_path(shared_text);
    }
    std::optional<assets::derived_data_cache> cache;
    if (use_cache && (!cache_local.empty() || !cache_shared.empty() || remote.has_value()))
    {
        cache.emplace(cache_local, cache_shared, cache_limit);
        if (remote.has_value())
        {
            cache->set_remote(&*remote);
        }
        options.cache = &*cache;
        LOG_INF("cook: derived data cache in %s%s%s",
                core::os::path_to_utf8(cache_local).c_str(),
                shared_text.empty() ? "" : ", shared ",
                shared_text.c_str());
    }
    const auto trim = [&]
    {
        if (cache.has_value())
        {
            const assets::derived_data_trim trimmed = cache->trim();
            LOG_INF("cook: derived data cache trimmed: %zu entries removed, %llu MiB kept",
                    trimmed.removed,
                    static_cast<unsigned long long>(trimmed.kept_bytes >> 20));
        }
    };
    // A worker and a sender reach the shared store the units' inputs and output travel through.
    std::optional<assets::build_coordinator_client> coordinator;
    std::optional<coordinator_distributor> distributor;
    for (const std::optional<std::string>* url : {&worker_url, &coordinator_url})
    {
        if (!url->has_value())
        {
            continue;
        }
        const std::optional<assets::http_url> parsed = assets::parse_http_url(**url);
        if (!parsed.has_value() || !cache.has_value() || (cache_shared.empty() && !remote.has_value()))
        {
            LOG_ERR("cook: %s needs a coordinator's http://<host>:<port> URL and a shared store (--ddc-shared)",
                    url == &worker_url ? "--worker" : "--coordinator");
            return 2;
        }
        coordinator.emplace(*parsed, *coordinator_token);
        if (url == &worker_url)
        {
            const std::filesystem::path content = worker_scratch / "content";
            assets::run_build_worker(*coordinator,
                                     k_tool,
                                     assets::cook_identity(),
                                     exit_after,
                                     [&](const std::string& payload, std::string& error)
                                     { return cook_remote_unit(payload, content, *cache, error); });
        }
        distributor.emplace(*coordinator, *cache, options.jobs);
        options.distributor = &*distributor;
    }
    if (trim_only)
    {
        if (!cache.has_value())
        {
            LOG_ERR("cook: no derived data cache to trim (no local store)");
            return 1;
        }
        trim();
        return 0;
    }
    if (!engine_root_given)
    {
        std::error_code ec;
        const std::filesystem::path tool = std::filesystem::absolute(core::os::utf8_path(argv[0]), ec);
        options.engine_root = assets::find_engine_content(tool.parent_path());
    }
    if (options.engine_root.empty())
    {
        LOG_WRN("cook: no engine content directory found; the cooked build carries none of the engine's assets");
    }
    assets::cook_report report;
    const bool cooked =
        assets::cook_project(core::os::utf8_path(positional[0]), core::os::utf8_path(positional[1]), &report, options);
    trim();
    return cooked ? 0 : 1;
}
