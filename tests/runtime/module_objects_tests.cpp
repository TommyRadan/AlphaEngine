// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <string>
#include <typeinfo>

#include <core/log.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/module_objects.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // The types "the library" defines: a registered component and
    // behaviour, and a component with no registered name.
    struct reload_counter
    {
        int count{0};
    };

    struct reload_unnamed
    {
        int value{0};
    };

    int g_spin_starts = 0;
    int g_spin_enables = 0;

    struct reload_spin final : runtime::behavior
    {
        float angle{0.0f};

        void on_enable() override
        {
            ++g_spin_enables;
        }

        void on_start() override
        {
            ++g_spin_starts;
        }
    };

    // A behaviour of "the engine's", which stays where it is.
    struct reload_keeper final : runtime::behavior
    {
    };

    bool in_library(const void* address)
    {
        return address == &typeid(reload_counter) || address == &typeid(reload_unnamed) ||
               address == &typeid(reload_spin);
    }

    struct reload_fixture
    {
        reload_fixture()
        {
            scenes.init();
        }

        ~reload_fixture()
        {
            scenes.quit();
        }

        reload_fixture(const reload_fixture&) = delete;
        reload_fixture& operator=(const reload_fixture&) = delete;

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
    };
} // namespace

REFLECT_TYPES()
{
    registry.register_component<reload_counter>("test_reload_counter").field("count", &reload_counter::count);
    registry.register_behavior<reload_spin>("test_reload_spin").field("angle", &reload_spin::angle);
}

TEST_CASE("module objects: a library's components and behaviours leave the scenes with their fields and come back")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    reload_fixture fixture;
    runtime::scene& scene = fixture.scenes.persistent_scene();
    runtime::node& owner = scene.create_node(core::string_id{"owner"});
    owner.add_component(reload_counter{7});
    owner.add_component(reload_unnamed{3});
    runtime::add_behavior<reload_keeper>(owner);
    runtime::add_behavior<reload_spin>(owner)->angle = 1.5f;
    runtime::add_behavior<reload_keeper>(owner);
    fixture.scenes.update();
    const int starts = g_spin_starts;
    const int enables = g_spin_enables;

    const runtime::held_module_objects held = runtime::take_module_objects(fixture.scenes, &in_library);
    CHECK(held.objects.size() == 2);
    CHECK(held.dropped == 1);
    CHECK_FALSE(owner.has_component<reload_counter>());
    CHECK_FALSE(owner.has_component<reload_unnamed>());
    const runtime::behavior_component* holder = owner.get_component<runtime::behavior_component>();
    REQUIRE(holder != nullptr);
    CHECK(holder->size() == 2);

    CHECK(runtime::restore_module_objects(held) == 2);
    REQUIRE(owner.get_component<reload_counter>() != nullptr);
    CHECK(owner.get_component<reload_counter>()->count == 7);
    // The unnamed type has nothing to come back from.
    CHECK_FALSE(owner.has_component<reload_unnamed>());

    // The behaviour takes its old place, with its field, enabled again but
    // not started again.
    REQUIRE(holder->size() == 3);
    const auto* spin = dynamic_cast<const reload_spin*>(holder->at(1));
    REQUIRE(spin != nullptr);
    CHECK(spin->angle == doctest::Approx(1.5f));
    CHECK(spin->is_started());
    CHECK(g_spin_enables == enables + 1);
    fixture.scenes.update();
    CHECK(g_spin_starts == starts);
}

TEST_CASE("module objects: a type whose fields changed comes back with its defaults")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    reload_fixture fixture;
    runtime::node& owner = fixture.scenes.persistent_scene().create_node(core::string_id{"owner"});
    owner.add_component(reload_counter{9});

    runtime::held_module_objects held = runtime::take_module_objects(fixture.scenes, &in_library);
    REQUIRE(held.objects.size() == 1);
    held.objects[0].layout = "count:9;";
    CHECK(runtime::restore_module_objects(held) == 1);
    REQUIRE(owner.get_component<reload_counter>() != nullptr);
    CHECK(owner.get_component<reload_counter>()->count == 0);
}

TEST_CASE("module objects: an object whose node or type is gone does not come back")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    reload_fixture fixture;
    runtime::scene& scene = fixture.scenes.persistent_scene();
    runtime::node& kept = scene.create_node(core::string_id{"kept"});
    runtime::node& gone = scene.create_node(core::string_id{"gone"});
    kept.add_component(reload_counter{1});
    gone.add_component(reload_counter{2});

    runtime::held_module_objects held = runtime::take_module_objects(fixture.scenes, &in_library);
    REQUIRE(held.objects.size() == 2);
    scene.destroy_node(gone);
    scene.apply_deferred();
    // The reloaded build registers no type of the first one's name.
    held.objects[0].type = "test_reload_missing";
    CHECK(runtime::restore_module_objects(held) == 0);
    CHECK_FALSE(kept.has_component<reload_counter>());
}
