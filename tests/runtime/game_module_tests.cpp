// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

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

    void first_bootstrap(runtime::scene&)
    {
        installed().emplace_back("first");
    }

    void second_bootstrap(runtime::scene&)
    {
        installed().emplace_back("second");
    }

    void impostor_bootstrap(runtime::scene&)
    {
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
    // The bootstraps here never touch the scene, so it needs no init.
    runtime::scene scene;
    installed().clear();

    CHECK(runtime::install_game_module("tests_second", scene));
    CHECK(runtime::install_game_module("tests_first", scene));
    CHECK_FALSE(runtime::install_game_module("tests_missing", scene));
    CHECK(installed() == std::vector<std::string>{"second", "first"});
}
