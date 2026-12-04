// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// A game module library as the static engine builds one: compiled into
// alpha_tests with ALPHA_GAME_MODULE_LIBRARY_ENTRY (tests/CMakeLists.txt),
// as alpha_add_game_module() compiles it into a game's executable, so its
// block defines alpha_module_entry_test_linked in place of the exported
// alpha_module_entry. The loader tests (tests/app/module_libraries_tests.cpp)
// link it under a name and have a project find it.

#include <alpha/module.hpp>

GAME_MODULE(test_linked)
{
    scene.create_node(alpha::string_id{"test_linked_node"});
}

ALPHA_GAME_MODULE_LIBRARY(test_linked)
{
    register_test_linked_module(registry);
}
