// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include <runtime/engine_services.hpp>
#include <runtime/game_module.hpp>
#include <runtime/scene.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // What the bootstraps below did, in the order they ran.
    std::vector<std::string>& installed()
    {
        static std::vector<std::string> log;
        return log;
    }

    // The services the last bootstrap below was handed.
    const runtime::engine_services*& seen_services()
    {
        static const runtime::engine_services* last = nullptr;
        return last;
    }

    void first_bootstrap(runtime::scene&, const runtime::engine_services& services)
    {
        installed().emplace_back("first");
        seen_services() = &services;
    }

    void second_bootstrap(runtime::scene&, const runtime::engine_services& services)
    {
        installed().emplace_back("second");
        seen_services() = &services;
    }
} // namespace

TEST_CASE("game_module: a registry offers each module under the name it was added with, in order")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    runtime::game_module_registry modules;

    CHECK(modules.add("first", &first_bootstrap));
    CHECK(modules.add("second", &second_bootstrap));
    CHECK(modules.has("first"));
    CHECK(modules.has("second"));
    CHECK_FALSE(modules.has("missing"));
    CHECK(modules.names() == std::vector<std::string>{"first", "second"});
}

TEST_CASE("game_module: a registry refuses a taken name, an empty name and a null bootstrap")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    runtime::game_module_registry modules;

    REQUIRE(modules.add("first", &first_bootstrap));
    CHECK_FALSE(modules.add("first", &second_bootstrap));
    CHECK_FALSE(modules.add("", &second_bootstrap));
    CHECK_FALSE(modules.add("null", nullptr));
    CHECK(modules.names() == std::vector<std::string>{"first"});

    // The first registration keeps the name.
    runtime::scene scene;
    const runtime::engine_services services;
    installed().clear();
    CHECK(modules.install("first", scene, services));
    CHECK(installed() == std::vector<std::string>{"first"});
}

TEST_CASE("game_module: a removed module is no longer offered, and its name is free again")
{
    runtime::game_module_registry modules;
    REQUIRE(modules.add("first", &first_bootstrap));
    REQUIRE(modules.add("second", &second_bootstrap));

    CHECK(modules.remove("first"));
    CHECK_FALSE(modules.remove("first"));
    CHECK_FALSE(modules.has("first"));
    CHECK(modules.names() == std::vector<std::string>{"second"});

    runtime::scene scene;
    const runtime::engine_services services;
    CHECK_FALSE(modules.install("first", scene, services));
    CHECK(modules.add("first", &second_bootstrap));
    CHECK(modules.names() == std::vector<std::string>{"second", "first"});
}

TEST_CASE("game_module: install runs the named module's bootstrap with the services it is given")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    runtime::game_module_registry modules;
    REQUIRE(modules.add("first", &first_bootstrap));
    REQUIRE(modules.add("second", &second_bootstrap));

    // The bootstraps here never touch the scene or the services, so neither needs anything behind it.
    runtime::scene scene;
    const runtime::engine_services services;
    installed().clear();
    seen_services() = nullptr;

    CHECK(modules.install("second", scene, services));
    CHECK(modules.install("first", scene, services));
    CHECK_FALSE(modules.install("missing", scene, services));
    CHECK(installed() == std::vector<std::string>{"second", "first"});
    CHECK(seen_services() == &services);
}

TEST_CASE("game_module: registries are independent of each other")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    runtime::game_module_registry one;
    runtime::game_module_registry other;
    REQUIRE(one.add("first", &first_bootstrap));
    CHECK_FALSE(other.has("first"));
    CHECK(other.add("first", &second_bootstrap));
}
