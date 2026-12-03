// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file editor_main.cpp
 * @brief The entry point of the standalone editor (@c alpha_editor_runner), which a game's executable gets from
 *        @c alpha_add_game(... EDITOR) (cmake/AlphaEngineGame.cmake): opens the project named on the command line, in
 *        the environment or beside the executable, with the game modules the game registers
 *        (@c app::register_modules), under the editor in edit mode, a tool it registers with the application
 *        (@c editor::add_editor; outside a tools build the application then refuses to start).
 */

#include <alpha/application.hpp>
#include <editor/editor.hpp>

int main(int argc, char* argv[])
{
    app::application application{argc, argv};
    editor::add_editor(application);
    app::register_modules(application);
    return application.run();
}
