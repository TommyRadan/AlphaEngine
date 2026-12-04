// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// A game module library built three times, as a game's module rebuilt
// between runs of a reload (tests/app/module_libraries_tests.cpp):
// RELOAD_BUILD 1 and 2 differ in what the behaviour's update does, and 3
// in the kind of its field. Its module spawns a node with the behaviour and
// a component, both registered by name.

#include <alpha/module.hpp>
#include <runtime/reflection.hpp>

#ifndef RELOAD_BUILD
#error "RELOAD_BUILD names the build: 1, 2 or 3"
#endif

namespace
{
    // Counts its updates, by the build's step.
    struct reloadable_counter final : alpha::behavior
    {
#if RELOAD_BUILD == 3
        float turns{0.0f};
#else
        int turns{0};
#endif

        void on_update(double delta_time) override
        {
            (void)delta_time;
            turns += static_cast<decltype(turns)>(RELOAD_BUILD);
        }
    };

    // A component of the library's own type, with a value to keep.
    struct reloadable_marker
    {
        int value{0};
    };
} // namespace

REFLECT_TYPES()
{
    registry.register_behavior<reloadable_counter>("test_reloadable_counter")
        .field("turns", &reloadable_counter::turns);
    registry.register_component<reloadable_marker>("test_reloadable_marker").field("value", &reloadable_marker::value);
}

GAME_MODULE(test_reload)
{
    alpha::node& node = scene.create_node(alpha::string_id{"test_reload_node"});
    alpha::add_behavior<reloadable_counter>(node);
    node.add_component(reloadable_marker{5});
}

ALPHA_GAME_MODULE_LIBRARY(test_reload)
{
    register_test_reload_module(registry);
}
