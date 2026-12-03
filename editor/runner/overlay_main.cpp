// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file overlay_main.cpp
 * @brief The entry point of a game with the editor's debug overlay (@c alpha_overlay_runner), which a game's
 *        executable gets from @c alpha_add_game(... OVERLAY) (cmake/AlphaEngineGame.cmake): runs the project as the
 *        game's runner does (app/runner/main.cpp), with the debug overlay drawn over it in a tools build
 *        (@c editor::add_overlay; nothing outside one).
 */

#include <alpha/application.hpp>
#include <editor/editor.hpp>

int main(int argc, char* argv[])
{
    app::application application{argc, argv};
    editor::add_overlay(application);
    app::register_modules(application);
    return application.run();
}
