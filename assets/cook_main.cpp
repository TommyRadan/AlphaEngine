// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file cook_main.cpp
 * @brief @c alpha_cook, the cook step's command line: cooks a project's
 *        source content into a directory a shipped build runs from (see
 *        assets/cook.hpp).
 *
 * @code
 * alpha_cook [--archive] <project.json or its directory> <output directory>
 * AlphaEngine --project <output directory>
 * @endcode
 *
 * A tool of its own rather than a mode of the engine: it needs the CPU
 * importers and nothing else, so it starts no window, GPU device, audio
 * device or scripting, links none of them, and runs on a build machine
 * with no display or Vulkan driver. Exits 0 when every asset cooked, 1
 * when one failed and 2 on bad arguments.
 */

#define LOG_CATEGORY "cook"

#include <cstdio>
#include <string_view>

#include <assets/cook.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>

namespace
{
    constexpr const char* k_usage =
        "usage: alpha_cook [--archive] <project.json or its directory> <output directory>\n"
        "Cooks the project's content into <output directory>/content and writes\n"
        "<output directory>/project.json, which `AlphaEngine --project <output directory>`\n"
        "runs. --archive packs the content into <output directory>/content.apak instead.\n";
} // namespace

int main(int argc, char** argv)
{
    if (argc == 2 && (std::string_view{argv[1]} == "--help" || std::string_view{argv[1]} == "-h"))
    {
        std::fputs(k_usage, stdout);
        return 0;
    }
    assets::cook_options options;
    int first = 1;
    if (argc > 1 && std::string_view{argv[1]} == "--archive")
    {
        options.archive = true;
        first = 2;
    }
    if (argc - first != 2)
    {
        std::fputs(k_usage, stderr);
        return 2;
    }
    core::logging::init(argc, argv);
    assets::cook_report report;
    const bool cooked =
        assets::cook_project(core::os::utf8_path(argv[first]), core::os::utf8_path(argv[first + 1]), &report, options);
    return cooked ? 0 : 1;
}
