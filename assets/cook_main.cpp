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
 *            <project.json or its directory> <output directory>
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
 *
 * A tool of its own rather than a mode of the engine: it needs the CPU
 * importers and nothing else, so it starts no window, GPU device, audio
 * device or scripting, links none of them, and runs on a build machine
 * with no display or Vulkan driver. Exits 0 when every asset cooked, 1
 * when one failed and 2 on bad arguments.
 */

#define LOG_CATEGORY "cook"

#include <cstdio>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <vector>

#include <assets/cook.hpp>
#include <assets/engine_content.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>

namespace
{
    constexpr const char* k_usage =
        "usage: alpha_cook [--archive] [--frozen] [--engine-content <dir>] [--engine-asset engine:/<path>]...\n"
        "                  <project.json or its directory> <output directory>\n"
        "Cooks the project's content, with the engine assets it uses, into <output directory>/content\n"
        "and writes <output directory>/project.json, which a game's executable runs with\n"
        "`--project <output directory>`. --archive packs the content into\n"
        "<output directory>/content.apak instead.\n"
        "--engine-content names the engine's content directory (by default the engine_content\n"
        "directory beside alpha_cook, else the engine's source tree's); --engine-asset keeps an\n"
        "engine asset the project's content does not name. --frozen writes no meta file: a source\n"
        "without one, or a meta that would be rewritten, fails the cook and is named.\n";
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
    if (positional.size() != 2)
    {
        std::fputs(k_usage, stderr);
        return 2;
    }
    core::logging::init(argc, argv);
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
    return cooked ? 0 : 1;
}
