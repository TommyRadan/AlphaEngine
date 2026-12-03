// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "test_module"

#include <cstdint>
#include <optional>
#include <vector>

#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/subscription.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scheduler.hpp>

#include "test_module.hpp"

#if defined(_WIN32)
#define ALPHA_TEST_MODULE_EXPORT extern "C" __declspec(dllexport)
#else
#define ALPHA_TEST_MODULE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

using tests::module::module_component;

namespace
{
    // What the module holds between its calls: the engine's handles it was
    // given back, and what it has seen.
    struct module_state
    {
        std::vector<runtime::system_registration> systems;
        std::vector<core::subscription> listeners;
        tests::module::module_report report;
    };

    module_state& state()
    {
        static module_state instance;
        return instance;
    }

    void bootstrap(runtime::scene& target, std::int32_t value)
    {
        module_state& held = state();
        runtime::node& node = target.create_node(core::string_id{"test_module_node"});
        node.add_component(module_component{value});

        if (const runtime::engine_services* services = target.services(); services != nullptr)
        {
            if (services->settings != nullptr)
            {
                held.report.settings = services->settings;
                held.report.time_scale = services->settings->time.scale;
            }
            if (services->systems != nullptr)
            {
                held.systems.push_back(services->systems->add(runtime::stage::update,
                                                              "test_module_system",
                                                              [](const runtime::frame_time&)
                                                              { ++state().report.system_runs; }));
            }
            if (services->events != nullptr)
            {
                held.listeners.push_back(services->events->subscribe<tests::module::module_ping>(
                    [](const tests::module::module_ping& ping) { state().report.pings += ping.amount; }));
            }
        }
        LOG_WRN("bootstrapped with value %d", static_cast<int>(value));
    }

    tests::module::module_report report()
    {
        tests::module::module_report seen = state().report;
        seen.own_component_id = runtime::component_type_id<module_component>();
        seen.engine_component_id = runtime::component_type_id<runtime::behavior_component>();
        seen.ping_event_index = core::detail::event_type_index<tests::module::module_ping>();
        seen.engine_event_index = core::detail::event_type_index<core::quit_requested>();
        seen.log_level = core::logging::level();
        seen.registry = &runtime::default_type_registry();
        return seen;
    }

    void shutdown()
    {
        module_state& held = state();
        held.systems.clear();
        held.listeners.clear();
        held.report = {};
    }

    const tests::module::module_api k_api{&bootstrap, &report, &shutdown};
} // namespace

// Registers the module's component type in the engine's registry as the
// library loads, as a game module's REFLECT_TYPES block does.
REFLECT_TYPES()
{
    registry.register_component<module_component>(tests::module::k_component_name)
        .field("value", &module_component::value);
}

ALPHA_TEST_MODULE_EXPORT const tests::module::module_api* alpha_test_module_entry()
{
    return &k_api;
}
