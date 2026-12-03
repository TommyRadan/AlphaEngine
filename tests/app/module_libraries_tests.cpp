// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <string>
#include <typeindex>
#include <typeinfo>
#include <vector>

#include <alpha/version.hpp>
#include <app/module_libraries.hpp>
#include <app/project.hpp>
#include <core/string_id.hpp>
#include <runtime/component.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/game_module.hpp>
#include <runtime/game_module_library.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    void register_nothing(runtime::game_module_registry& registry)
    {
        (void)registry;
    }

    // A descriptor as a library built against this engine returns it.
    alpha_game_module_library matching_descriptor()
    {
        return alpha_game_module_library{runtime::game_module_library_layout,
                                         ALPHA_VERSION_MAJOR,
                                         ALPHA_VERSION_MINOR,
                                         ALPHA_VERSION_PATCH,
                                         ALPHA_GAME_MODULE_BUILD_ID,
                                         "matching",
                                         &register_nothing};
    }

    bool contains(const std::string& text, const std::string& part)
    {
        return text.find(part) != std::string::npos;
    }

#if defined(_WIN32)
    constexpr const char* k_suffix = ".dll";
#elif defined(__APPLE__)
    constexpr const char* k_suffix = ".dylib";
#else
    constexpr const char* k_suffix = ".so";
#endif
} // namespace

TEST_CASE("module libraries: a bare name is the platform's library file, beside the executable, then the project")
{
    app::project value;
    value.file = std::filesystem::path{"games"} / "demo" / "project.json";
    const std::filesystem::path executable{"bin"};

    const std::vector<std::filesystem::path> bare = app::module_library_candidates(value, "Gameplay", executable);
    REQUIRE(bare.size() == 2);
    CHECK(bare[0] == executable / (std::string{"Gameplay"} + k_suffix));
    CHECK(bare[1] == value.file.parent_path() / (std::string{"Gameplay"} + k_suffix));

    // A name with a directory or an extension is a path from the project.
    const std::vector<std::filesystem::path> path =
        app::module_library_candidates(value, "plugins/Extra.so", executable);
    REQUIRE(path.size() == 1);
    CHECK(path[0] == (value.file.parent_path() / "plugins" / "Extra.so").lexically_normal());

    // A project built in code has no directory to look in.
    const app::project in_code;
    CHECK(app::module_library_candidates(in_code, "Gameplay", executable).size() == 1);
}

TEST_CASE("module libraries: a descriptor is taken only with this engine's layout, version and build ID")
{
    CHECK(app::check_module_library(matching_descriptor()).empty());

    alpha_game_module_library other_version = matching_descriptor();
    other_version.engine_version_major += 1;
    const std::string version_reason = app::check_module_library(other_version);
    CHECK(contains(version_reason, "built against AlphaEngine " + std::to_string(ALPHA_VERSION_MAJOR + 1)));
    CHECK(contains(version_reason, std::string{"this is AlphaEngine "} + ALPHA_VERSION_STRING));

    alpha_game_module_library other_build = matching_descriptor();
    other_build.build_id = "another-compiler;another-stdlib";
    const std::string build_reason = app::check_module_library(other_build);
    CHECK(contains(build_reason, "another-compiler;another-stdlib"));
    CHECK(contains(build_reason, ALPHA_GAME_MODULE_BUILD_ID));

    alpha_game_module_library other_layout = matching_descriptor();
    other_layout.layout = runtime::game_module_library_layout + 1;
    CHECK(contains(app::check_module_library(other_layout), "layout"));

    alpha_game_module_library no_function = matching_descriptor();
    no_function.register_modules = nullptr;
    CHECK(contains(app::check_module_library(no_function), "registration function"));
}

TEST_CASE("module libraries: a library that cannot be found or opened is reported, naming what was tried")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    tests::temporary_directory directory;
    runtime::game_module_registry registry;
    app::module_libraries libraries{registry};

    std::string error;
    CHECK_FALSE(libraries.load(directory.path() / "missing.so", error));
    CHECK(contains(error, "cannot be loaded"));

    app::project value;
    value.file = directory.path() / "project.json";
    value.module_libraries = {"Missing"};
    error.clear();
    CHECK_FALSE(libraries.load_project(value, directory.path() / "bin", error));
    CHECK(contains(error, "'Missing' not found"));
    CHECK(contains(error, std::string{"Missing"} + k_suffix));
    CHECK(libraries.size() == 0);
}

#if defined(ALPHA_TEST_MODULE_LIBRARY_PATH)

TEST_CASE("module libraries: a library offers its modules and types, and takes them back as it unloads")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    runtime::game_module_registry registry;
    app::module_libraries libraries{registry};

    std::string error;
    REQUIRE_MESSAGE(libraries.load(ALPHA_TEST_MODULE_LIBRARY_PATH, error), error);
    CHECK(libraries.size() == 1);
    CHECK(registry.has("test_library"));
    const runtime::type_info* behavior = runtime::default_type_registry().find("test_library_behavior");
    REQUIRE(behavior != nullptr);
    CHECK(behavior->category == runtime::type_category::behavior);

    // The module installs as an executable's own does; what it makes is
    // gone with the scene before the library unloads.
    {
        runtime::scene scene;
        const runtime::engine_services services;
        CHECK(registry.install("test_library", scene, services));
        CHECK(scene.find(core::string_id{"test_library_node"}) != nullptr);
    }

    libraries.unload_all();
    CHECK(libraries.size() == 0);
    CHECK_FALSE(registry.has("test_library"));
    CHECK(runtime::default_type_registry().find("test_library_behavior") == nullptr);

    // The engine's component types the library used are still named by the
    // engine's own type information, which outlives the library.
    CHECK(runtime::component_type_info(runtime::component_type_id<runtime::behavior_component>()) ==
          std::type_index{typeid(runtime::behavior_component)});
    CHECK(std::string{runtime::component_type_info(runtime::component_type_id<runtime::behavior_component>()).name()} ==
          typeid(runtime::behavior_component).name());
}

TEST_CASE("module libraries: a library built against another engine version is refused, and leaves nothing behind")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    runtime::game_module_registry registry;
    app::module_libraries libraries{registry};

    std::string error;
    CHECK_FALSE(libraries.load(ALPHA_TEST_MODULE_MISMATCHED_PATH, error));
    CHECK(contains(error, "is refused"));
    CHECK(contains(error, "built against AlphaEngine " + std::to_string(ALPHA_VERSION_MAJOR + 1)));
    CHECK(libraries.size() == 0);
    CHECK(registry.names().empty());
    // Its static initialiser registered a type as it loaded; that is gone too.
    CHECK(runtime::default_type_registry().find("test_mismatched_behavior") == nullptr);
}

TEST_CASE("module libraries: a shared library without the entry point is not a module library")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    runtime::game_module_registry registry;
    app::module_libraries libraries{registry};

    std::string error;
    CHECK_FALSE(libraries.load(ALPHA_TEST_MODULE_NO_ENTRY_PATH, error));
    CHECK(contains(error, "is not a game module library"));
    CHECK(contains(error, runtime::game_module_library_entry_name));
    CHECK(libraries.size() == 0);
}

#endif
