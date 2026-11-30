// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include <alpha/alpha.hpp>
#include <tests/support/test_support.hpp>

// A game module written against the public API alone, as a game writes one.
namespace
{
    // The node the bootstrap below spawned, by name, when it ran.
    std::string& spawned()
    {
        static std::string name;
        return name;
    }
} // namespace

GAME_MODULE(tests_public_api)
{
    runtime::node& prop = scene.create_node(core::string_id{"public_api_prop"});
    spawned() = prop.name().c_str();
}

TEST_CASE("public api: a GAME_MODULE registers under its name and installs into the scene it is given")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    runtime::game_module_registry modules;
    register_tests_public_api_module(modules);
    CHECK(modules.names() == std::vector<std::string>{"tests_public_api"});

    runtime::scene scene;
    scene.init();
    const runtime::engine_services services;
    spawned().clear();
    CHECK(modules.install("tests_public_api", scene, services));
    CHECK(spawned() == "public_api_prop");
    CHECK(scene.find(core::string_id{"public_api_prop"}) != nullptr);
    scene.quit();
}
