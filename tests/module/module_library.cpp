// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// A game module library as a game would write one: a module, a behaviour
// it registers by name, and the library's entry point. The loader tests
// (tests/app/module_libraries_tests.cpp) load it, install its module and
// unload it again.

#include <memory>

#include <alpha/module.hpp>
#include <runtime/reflection.hpp>

namespace
{
    // What the module's bootstrap attaches; registered by name below.
    struct library_behavior final : alpha::behavior
    {
    };
} // namespace

REFLECT_TYPES()
{
    registry.register_behavior<library_behavior>("test_library_behavior");
}

GAME_MODULE(test_library)
{
    alpha::node& node = scene.create_node(alpha::string_id{"test_library_node"});
    alpha::add_behavior<library_behavior>(node);
}

ALPHA_GAME_MODULE_LIBRARY(test_library)
{
    register_test_library_module(registry);
}
