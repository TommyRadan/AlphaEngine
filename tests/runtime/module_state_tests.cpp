// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The engine's state seen from a module library: the test module
// (tests/module/) is loaded through platform::dynamic_library and binds
// to the engine in this executable, and what it registers, logs and reads
// must be the engine's one registry, log and settings. Built where an
// executable lends its symbols to a library it loads (not Windows); see
// tests/CMakeLists.txt.

#include <doctest/doctest.h>

#if defined(ALPHA_TEST_MODULE_PATH)

#include <algorithm>
#include <string>
#include <vector>

#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/time.hpp>
#include <platform/dynamic_library.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scheduler.hpp>

#include "../module/test_module.hpp"
#include "../support/test_support.hpp"

namespace
{
    // The module's functions. The library stays loaded until the process
    // ends: the engine's type registry keeps what the module registered
    // (its field accessors are the module's code) for as long as it lives,
    // and unregistering a module's types before it unloads is the module
    // loader's work, not this test's.
    const tests::module::module_api& module()
    {
        // Never destroyed, so never unloaded; held here so it stays reachable.
        static platform::dynamic_library* const library = new platform::dynamic_library{ALPHA_TEST_MODULE_PATH};
        REQUIRE_MESSAGE(library->is_open(), library->last_error());
        auto entry = reinterpret_cast<tests::module::module_entry>(library->symbol(tests::module::k_entry_name));
        REQUIRE_MESSAGE(entry != nullptr, library->last_error());
        return *entry();
    }
} // namespace

TEST_CASE("module state: a module library registers its component type in the engine's one registry")
{
    const tests::module::module_api& api = module();
    const tests::module::module_report seen = api.report();

    // One registry: the module registered into the one this executable reads.
    CHECK(seen.registry == &runtime::default_type_registry());
    const runtime::type_info* registered = runtime::default_type_registry().find(tests::module::k_component_name);
    REQUIRE(registered != nullptr);
    CHECK(registered->category == runtime::type_category::component);
    CHECK(registered->find_field("value") != nullptr);
    CHECK(runtime::default_type_registry().find(std::type_index{typeid(tests::module::module_component)}) ==
          registered);

    // One type identity: either binary's id of a type is the same id.
    CHECK(seen.own_component_id == runtime::component_type_id<tests::module::module_component>());
    CHECK(seen.engine_component_id == runtime::component_type_id<runtime::behavior_component>());
    CHECK(seen.ping_event_index == core::detail::event_type_index<tests::module::module_ping>());
    CHECK(seen.engine_event_index == core::detail::event_type_index<core::quit_requested>());
}

TEST_CASE("module state: a module's component, system, listener, log and settings land in the engine's")
{
    const tests::module::module_api& api = module();

    core::time clock{0.25, 8};
    runtime::scheduler systems{clock};
    core::event_bus events;
    runtime::engine_settings settings;
    settings.time.scale = 0.5f;
    runtime::engine_services services;
    services.settings = &settings;
    services.time = &clock;
    services.systems = &systems;
    services.events = &events;

    runtime::scene scene;
    scene.set_services(&services);

    const tests::scoped_log_level level{core::logging::verbosity::warn};
    core::logging::clear_recent_messages();
    api.bootstrap(scene, 42);

    // The component the module added is found by this executable's type id.
    std::vector<int> values;
    for (auto [node, component] : scene.view<tests::module::module_component>())
    {
        values.push_back(component.value);
    }
    CHECK(values == std::vector<int>{42});

    // The module's system runs in this executable's scheduler, and its
    // listener hears an event this executable emits.
    systems.run_frame();
    events.emit<tests::module::module_ping>(3);
    events.emit<tests::module::module_ping>(4);

    const tests::module::module_report seen = api.report();
    CHECK(seen.system_runs == 1);
    CHECK(seen.pings == 7);

    // One log: the level set here is the one the module reads, and its
    // message reaches this executable's log.
    CHECK(seen.log_level == core::logging::verbosity::warn);
    const std::vector<core::logging::record> messages = core::logging::recent_messages();
    CHECK(std::any_of(messages.begin(),
                      messages.end(),
                      [](const core::logging::record& message)
                      {
                          return message.category == tests::module::k_log_category &&
                                 message.text.find("bootstrapped with value 42") != std::string::npos;
                      }));

    // One settings set: the module read the engine's, through the scene.
    CHECK(seen.settings == &settings);
    CHECK(seen.time_scale == doctest::Approx(0.5f));

    api.shutdown();
    events.emit<tests::module::module_ping>(5);
    CHECK(api.report().pings == 0);
}

#endif
