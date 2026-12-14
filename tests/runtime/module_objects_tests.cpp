// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>

#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/string_id.hpp>
#include <core/time.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/accessibility_bridge.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/module_objects.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scheduler.hpp>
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

namespace
{
    struct reload_test_event
    {
        int value{0};
    };

    void plain_listener(const reload_test_event& event)
    {
        (void)event;
    }

    bool contains_text(const std::vector<std::string>& found, const std::string& part)
    {
        for (const std::string& entry : found)
        {
            if (entry.find(part) != std::string::npos)
            {
                return true;
            }
        }
        return false;
    }
} // namespace

TEST_CASE("module objects: a listener or a system whose code is in the image is found, and nothing else")
{
    core::event_bus events;
    core::time clock;
    runtime::scheduler systems{clock};
    runtime::engine_services services;
    services.events = &events;
    services.systems = &systems;

    auto listener = [](const reload_test_event& event) { (void)event; };
    const core::subscription subscribed = events.subscribe<reload_test_event>(listener);
    auto system = [](const runtime::frame_time& time) { (void)time; };
    const runtime::system_registration added = systems.add(runtime::stage::update, "reload_test_system", system);

    // Nothing is in the image: the image can go.
    CHECK(runtime::code_left_in_image(services, [](const void*) { return false; }).empty());

    // The listener's callable is: it is reported, by its event.
    const std::type_info& listener_type = typeid(listener);
    const std::vector<std::string> listeners =
        runtime::code_left_in_image(services, [&](const void* code) { return code == &listener_type; });
    REQUIRE(listeners.size() == 1);
    CHECK(contains_text(listeners, "a listener of event"));

    // The system's callable is: it is reported, by its name.
    const std::type_info& system_type = typeid(system);
    const std::vector<std::string> found =
        runtime::code_left_in_image(services, [&](const void* code) { return code == &system_type; });
    REQUIRE(found.size() == 1);
    CHECK(contains_text(found, "system 'reload_test_system'"));
}

TEST_CASE("module objects: a screen-reader bridge whose code is in the image is found")
{
    struct image_bridge final : runtime::accessibility_bridge
    {
        void update(const runtime::accessibility_update& update) override
        {
            (void)update;
        }
        void announce(std::string_view text, runtime::accessibility_politeness politeness) override
        {
            (void)text;
            (void)politeness;
        }
    };
    runtime::accessibility_service accessibility;
    runtime::engine_services services;
    services.accessibility = &accessibility;
    auto bridge = std::make_shared<image_bridge>();
    accessibility.add_bridge(bridge);

    CHECK(runtime::code_left_in_image(services, [](const void*) { return false; }).empty());

    // Its type is the image's: it is reported, and holds the image.
    const std::type_info& bridge_type = typeid(image_bridge);
    const std::vector<std::string> found =
        runtime::code_left_in_image(services, [&](const void* code) { return code == &bridge_type; });
    REQUIRE(found.size() == 1);
    CHECK(contains_text(found, "accessibility bridge"));

    // Removed, as the component that added it does as it goes, nothing is left.
    accessibility.remove_bridge(bridge.get());
    CHECK(runtime::code_left_in_image(services, [&](const void* code) { return code == &bridge_type; }).empty());
}

TEST_CASE("module objects: a plain function listener is found by its address")
{
    core::event_bus events;
    runtime::engine_services services;
    services.events = &events;
    const core::subscription subscribed = events.subscribe<reload_test_event>(&plain_listener);

    const void* function = reinterpret_cast<const void*>(&plain_listener); // NOLINT(*-reinterpret-cast)
    const std::vector<std::string> found =
        runtime::code_left_in_image(services, [&](const void* code) { return code == function; });
    CHECK(contains_text(found, "a listener of event"));
}

TEST_CASE("module objects: a channel the image made goes once nothing listens on it")
{
    core::event_bus events;
    runtime::engine_services services;
    services.events = &events;
    {
        const core::subscription subscribed =
            events.subscribe<reload_test_event>([](const reload_test_event& event) { (void)event; });
    }
    // Everything is "in the image": the idle channel is dropped rather than
    // reported, and nothing else holds code.
    CHECK(runtime::code_left_in_image(services, [](const void*) { return true; }).empty());
    CHECK(events.drop_idle_channels([](const void*) { return true; }) == 0);

    // The next build's first subscribe makes the type a channel afresh, and
    // its events reach it, emitted and enqueued.
    int received = 0;
    const core::subscription again =
        events.subscribe<reload_test_event>([&received](const reload_test_event& event) { received += event.value; });
    events.emit<reload_test_event>(reload_test_event{2});
    events.enqueue<reload_test_event>(reload_test_event{3});
    events.flush();
    CHECK(received == 5);
}
