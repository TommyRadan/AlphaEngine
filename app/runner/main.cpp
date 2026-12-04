// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file main.cpp
 * @brief The runner's entry point (@c alpha_runner), which a game's executable gets from
 *        @c alpha_add_game() (cmake/AlphaEngineGame.cmake): runs the project named on the command line, in the
 *        environment or beside the executable, with the game modules the game registers
 *        (@c app::register_modules) and those of the plugins it names (@c app::register_plugins; see
 *        app/application.hpp).
 */

#include <alpha/application.hpp>

int main(int argc, char* argv[])
{
    app::application application{argc, argv};
    app::register_modules(application);
    app::register_plugins(application);
    return application.run();
}
