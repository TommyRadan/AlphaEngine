// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file main.cpp
 * @brief The consumer tool's executable (see ../CMakeLists.txt): runs the project as the engine's runner does, with
 *        the consumer tool registered, and is the game's entry point, which offers no game module: the Lua game's
 *        project it runs needs none. As an editor does, it opens a project whose game modules it lacks (the native
 *        game's, with @c --project), skipping them.
 */

#include "consumer_tool.hpp"

#include <alpha/application.hpp>

void app::register_modules(application& /*application*/) {}

int main(int argc, char* argv[])
{
    app::application application{argc, argv};
    application.allow_missing_modules();
    consumer::add_tool(application);
    app::register_modules(application);
    return application.run();
}
