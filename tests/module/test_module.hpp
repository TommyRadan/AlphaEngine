// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file test_module.hpp
 * @brief What the unit tests and the test module library
 *        (tests/module/test_module.cpp) share: the module's types and its
 *        C entry point.
 *
 * The module is a shared library built with the unit tests and loaded by
 * them (tests/runtime/module_state_tests.cpp) through
 * platform::dynamic_library. It is compiled as game code is, against the
 * engine's headers with no engine library of its own: it links nothing of
 * the engine, and its references to the engine resolve, when it is
 * loaded, to the engine in the process (the unit-test executable, which
 * exports the engine's symbols). What it does with the engine — registers
 * a component type and a system, subscribes to an event, logs, reads the
 * settings — must then land in the one engine the tests see.
 */

#pragma once

#include <cstdint>

#include <core/log.hpp>

namespace core
{
    struct event_bus;
}

namespace runtime
{
    struct engine_services;
    struct engine_settings;
    struct scene;
    struct type_registry;
} // namespace runtime

namespace tests::module
{
    /** @brief A component type the module defines and registers by name. */
    struct module_component
    {
        int value{0};
    };

    /** @brief An event type the tests emit and the module listens to. */
    struct module_ping
    {
        std::int32_t amount{0};
    };

    /** @brief The name the module registers @ref module_component under. */
    inline constexpr const char* k_component_name = "test_module_component";

    /** @brief The log category the module logs under. */
    inline constexpr const char* k_log_category = "test_module";

    /** @brief What the module saw of the engine, as its own code computes it. */
    struct module_report
    {
        /** @brief component_type_id<module_component>(), from the module. */
        std::uint32_t own_component_id{0};
        /** @brief component_type_id of an engine component type, from the module. */
        std::uint32_t engine_component_id{0};
        /** @brief The event bus's index of @ref module_ping, from the module. */
        std::uint32_t ping_event_index{0};
        /** @brief The event bus's index of an engine event type, from the module. */
        std::uint32_t engine_event_index{0};
        /** @brief The global log level the module reads. */
        core::logging::verbosity log_level{core::logging::verbosity::info};
        /** @brief The registry the module registered its types in. */
        const runtime::type_registry* registry{nullptr};
        /** @brief The settings the module reached through the scene's services. */
        const runtime::engine_settings* settings{nullptr};
        /** @brief The time scale the module read from those settings. */
        float time_scale{0.0f};
        /** @brief The sum of the @ref module_ping amounts the module's listener received. */
        std::int32_t pings{0};
        /** @brief How often the module's system ran. */
        std::int32_t system_runs{0};
    };

    /** @brief The functions the module's entry point hands out. */
    struct module_api
    {
        /**
         * @brief Adds a node with a @ref module_component of @p value to
         *        @p target, a system to the services' scheduler, and a
         *        listener of @ref module_ping to their event bus, and logs a
         *        warning under @ref k_log_category.
         */
        void (*bootstrap)(runtime::scene& target, std::int32_t value);
        /** @brief What the module has seen. */
        module_report (*report)();
        /** @brief Drops the module's system and listener. */
        void (*shutdown)();
    };

    /** @brief The name of the module's C entry point, a @ref module_entry. */
    inline constexpr const char* k_entry_name = "alpha_test_module_entry";

    /** @brief The type of the module's C entry point. */
    using module_entry = const module_api* (*)();
} // namespace tests::module
