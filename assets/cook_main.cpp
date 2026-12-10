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
 * A tool of its own rather than a mode of the engine: it needs the CPU
 * importers and nothing else, so it starts no window, GPU device, audio
 * device or scripting, links none of them, and runs on a build machine
 * with no display or Vulkan driver. Exits 0 when every asset cooked, 1
 * when one failed and 2 on bad arguments.
 */

#define LOG_CATEGORY "cook"

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <assets/cook.hpp>
#include <assets/ddc_http.hpp>
#include <assets/derived_data_cache.hpp>
#include <assets/engine_content.hpp>
#include <assets/release_manifest.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>

namespace
{
    constexpr const char* k_usage =
        "usage: alpha_cook [--archive] [--frozen] [--engine-content <dir>] [--engine-asset engine:/<path>]...\n"
        "                  [--ddc <dir>] [--ddc-shared <dir or http://host:port>] [--ddc-token <token>]\n"
        "                  [--ddc-limit <MiB>] [--no-ddc] [--patch-against <release_manifest.json>] [--jobs <n>]\n"
        "                  <project.json or its directory> <output directory>\n"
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
        "above the release.\n";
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
    if (positional.size() != (trim_only ? 0u : 2u))
    {
        std::fputs(k_usage, stderr);
        return 2;
    }
    core::logging::init(argc, argv);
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
