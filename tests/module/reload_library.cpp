// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// A game module library built seven times, as a game's module rebuilt
// between runs of a reload (tests/app/module_libraries_tests.cpp):
// RELOAD_BUILD 1 and 2 differ in what the behaviour's update does, and 3
// in the kind of its field. Its module spawns a node with the behaviour and
// a component, both registered by name; build 4 also gives a node a mesh
// source of its own type in an engine component, which nothing takes out,
// so a reload of it is refused, build 5 subscribes a listener of its own
// straight on the engine's event bus, which refuses a reload too, and
// build 6 hands an engine component a shared material whose
// std::shared_ptr its own code made, which does as well, and build 7
// lights a node with a light made through the engine's factory, which a
// reload leaves where it is.

#include <memory>

#include <alpha/components.hpp>
#include <alpha/input.hpp>
#include <alpha/module.hpp>
#include <alpha/rendering.hpp>
#include <runtime/reflection.hpp>

#ifndef RELOAD_BUILD
#error "RELOAD_BUILD names the build: 1 to 7"
#endif

// What the counter adds per update: builds 4 to 7 count as build 1 does.
#if RELOAD_BUILD >= 4
#define RELOAD_STEP 1
#else
#define RELOAD_STEP RELOAD_BUILD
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
            turns += static_cast<decltype(turns)>(RELOAD_STEP);
        }
    };

#if RELOAD_BUILD == 4
    // A mesh source of the library's own type: its code, held by an engine
    // component.
    struct reloadable_source final : alpha::mesh_source
    {
        reloadable_source() noexcept : alpha::mesh_source{nullptr, "test_reloadable_source"} {}
    };
#endif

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
#if RELOAD_BUILD == 5
    // Subscribed for the rest of the run: nothing of the module's holds it.
    if (services.events != nullptr)
    {
        services.events->subscribe<alpha::key_down>([](const alpha::key_down& event) { (void)event; }).release();
    }
#endif
#if RELOAD_BUILD == 4
    alpha::node& leftover = scene.create_node(alpha::string_id{"test_reload_leftover"});
    leftover.add_component(alpha::renderable_component{std::make_unique<reloadable_source>()});
#endif
#if RELOAD_BUILD == 7
    alpha::node& lit = scene.create_node(alpha::string_id{"test_reload_lit"});
    lit.add_component(alpha::light_component{alpha::ambient_light::create()});
#endif
#if RELOAD_BUILD == 6
    // No material behind it, but a control block of this library's code,
    // which the engine component releases.
    alpha::node& shared = scene.create_node(alpha::string_id{"test_reload_shared"});
    shared.add_component(
        alpha::renderable_component{std::unique_ptr<alpha::mesh_source>{},
                                    std::shared_ptr<alpha::material>{static_cast<alpha::material*>(nullptr),
                                                                     [](alpha::material* held) { (void)held; }}});
#endif
}

ALPHA_GAME_MODULE_LIBRARY(test_reload)
{
    register_test_reload_module(registry);
}
