// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

#include <runtime/engine_services.hpp>
#include <runtime/game_module.hpp>
#include <runtime/scene.hpp>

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
        seen_services() = &services;
        installed().emplace_back("first");
    }

    void second_bootstrap(runtime::scene&, const runtime::engine_services& services)
    {
        seen_services() = &services;
        installed().emplace_back("second");
    }

    void impostor_bootstrap(runtime::scene&, const runtime::engine_services& services)
    {
        seen_services() = &services;
        installed().emplace_back("impostor");
    }

    // Registered the way GAME_MODULE() registers, from source paths that name the modules; the names are this
    // file's own, so no engine or game module clashes with them.
    const bool k_registered = runtime::register_game_module("external/tests_first_module.cpp", &first_bootstrap) &&
                              runtime::register_game_module("C:\\game\\tests_second_module.cpp", &second_bootstrap) &&
                              runtime::register_game_module("external/tests_first_module.cpp", &impostor_bootstrap) &&
                              runtime::register_game_module("external/tests_null_module.cpp", nullptr);
} // namespace

TEST_CASE("game_module: a module goes by its file name without the directory, the extension and _module")
{
    REQUIRE(k_registered);
    CHECK(runtime::has_game_module("tests_first"));
    CHECK(runtime::has_game_module("tests_second"));
    CHECK_FALSE(runtime::has_game_module("tests_first_module"));
    CHECK_FALSE(runtime::has_game_module("external/tests_first_module.cpp"));
    CHECK_FALSE(runtime::has_game_module("tests_null"));
    CHECK_FALSE(runtime::has_game_module("tests_missing"));

    const std::vector<std::string> names = runtime::game_module_names();
    CHECK(std::count(names.begin(), names.end(), "tests_first") == 1);
    const auto first = std::find(names.begin(), names.end(), "tests_first");
    const auto second = std::find(names.begin(), names.end(), "tests_second");
    REQUIRE(first != names.end());
    REQUIRE(second != names.end());
    CHECK(first < second);
}

TEST_CASE("game_module: install runs the named module's bootstrap, the first registered under the name")
{
    // The bootstraps here never touch the scene or the services, so neither needs anything behind it.
    runtime::scene scene;
    const runtime::engine_services services;
    installed().clear();

    CHECK(runtime::install_game_module("tests_second", scene, services));
    CHECK(runtime::install_game_module("tests_first", scene, services));
    CHECK_FALSE(runtime::install_game_module("tests_missing", scene, services));
    CHECK(installed() == std::vector<std::string>{"second", "first"});
}

TEST_CASE("game_module: install hands the bootstrap the services it is given")
{
    runtime::scene scene;
    const runtime::engine_services services;
    seen_services() = nullptr;

    REQUIRE(runtime::install_game_module("tests_first", scene, services));
    CHECK(seen_services() == &services);
}
