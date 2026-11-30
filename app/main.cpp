// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file main.cpp
 * @brief The entry point of the stock executable: runs the project named on
 *        the command line, in the environment or beside the executable, with
 *        the game modules the game registers (@c app::register_modules,
 *        external/modules.cpp; see app/application.hpp).
 */

#include <alpha/application.hpp>

int main(int argc, char* argv[])
{
    app::application application{argc, argv};
    app::register_modules(application);
    return application.run();
}
