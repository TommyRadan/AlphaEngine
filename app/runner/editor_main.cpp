// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file editor_main.cpp
 * @brief The standalone editor's entry point (@c alpha_editor_runner), which @c alpha_add_game(... EDITOR)
 *        (cmake/AlphaEngineGame.cmake) gives an executable such as @c AlphaEditor: opens the project named on
 *        the command line, in the environment or beside the executable, as the game would run it, under the
 *        editor in edit mode (@c app::launch_mode::editor; see app/application.hpp), with the game's modules
 *        (@c app::register_modules).
 */

#include <alpha/application.hpp>

int main(int argc, char* argv[])
{
    app::application application{argc, argv};
    application.set_launch_mode(app::launch_mode::editor);
    app::register_modules(application);
    return application.run();
}
