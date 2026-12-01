// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file main.cpp
 * @brief Entry point of the unit-test runner: sets the engine's log level, then hands the command line to
 *        doctest (`--help` lists its options, e.g. `--test-case=<filter>` or `--success`).
 */

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>

int main(int argc, char** argv)
{
    // Several tests hand the engine malformed input on purpose, which it answers with warnings; at the Debug
    // build's default level those would bury the test report. Errors still print, so an unexpected one shows up
    // next to the failure it explains, and ALPHAENGINE_LOG_LEVEL sets the level the way it does for the engine.
    core::logging::set_level(core::logging::verbosity::error);
    if (const auto spec = core::os::environment_variable("ALPHAENGINE_LOG_LEVEL"))
    {
        core::logging::configure_levels(*spec);
    }

    // The shader tests compile their sources in every configuration; the tests link no precompiled variants.
    rendering_engine::gpu::set_runtime_shader_compilation(true);

    doctest::Context context{argc, argv};
    return context.run();
}
