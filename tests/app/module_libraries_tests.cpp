// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <typeindex>
#include <typeinfo>
#include <variant>
#include <vector>

#include <alpha/version.hpp>
#include <app/linked_module_libraries.hpp>
#include <app/module_libraries.hpp>
#include <app/project.hpp>
#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/lighting/light.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/component.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/game_module.hpp>
#include <runtime/game_module_library.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <tests/support/test_support.hpp>

// Defined by tests/module/linked_module_library.cpp's ALPHA_GAME_MODULE_LIBRARY(test_linked).
extern "C" const alpha_game_module_library* alpha_module_entry_test_linked();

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

    // An executable that allows missing modules skips it.
    error.clear();
    CHECK(libraries.load_project(value, directory.path() / "bin", error, true));
    CHECK(error.empty());
    CHECK(libraries.size() == 0);
}

namespace
{
    // An entry point of a library linked in that was built against another engine version.
    const alpha_game_module_library* mismatched_linked_entry()
    {
        static const alpha_game_module_library descriptor{runtime::game_module_library_layout,
                                                          ALPHA_VERSION_MAJOR + 1,
                                                          ALPHA_VERSION_MINOR,
                                                          ALPHA_VERSION_PATCH,
                                                          ALPHA_GAME_MODULE_BUILD_ID,
                                                          "mismatched_linked",
                                                          &register_nothing};
        return &descriptor;
    }
} // namespace

TEST_CASE("module libraries: a library linked into the executable is found by its name, not loaded")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    tests::temporary_directory directory;
    runtime::game_module_registry registry;
    app::module_libraries libraries{registry};

    // Nothing is linked as TestLinked yet: the project's entry is a file,
    // and there is none.
    app::project value;
    value.file = directory.path() / "project.json";
    value.module_libraries = {"TestLinked"};
    std::string error;
    CHECK(app::linked_module_library("TestLinked") == nullptr);
    CHECK_FALSE(libraries.load_project(value, directory.path(), error));
    CHECK(contains(error, "'TestLinked' not found"));

    // Linked, as the code alpha_add_game() writes links it, the same
    // project finds it with no file beside it, and its modules install as
    // a loaded library's do.
    app::link_module_library("TestLinked", &alpha_module_entry_test_linked);
    CHECK(app::linked_module_library("TestLinked") == &alpha_module_entry_test_linked);
    error.clear();
    REQUIRE_MESSAGE(libraries.load_project(value, directory.path(), error), error);
    CHECK(libraries.size() == 1);
    CHECK(registry.has("test_linked"));
    {
        runtime::scene scene;
        const runtime::engine_services services;
        CHECK(registry.install("test_linked", scene, services));
        CHECK(scene.find(core::string_id{"test_linked_node"}) != nullptr);
    }

    // It has no file to load again: a reload of it is refused, and with
    // hot reload a reload of every library passes it by.
    error.clear();
    CHECK_FALSE(libraries.reload(0, nullptr, error));
    CHECK(contains(error, "linked into the executable"));
    libraries.enable_hot_reload(directory.path() / "copies");
    libraries.request_reload();
    CHECK(libraries.update(nullptr) == 0);
    CHECK(libraries.size() == 1);
    CHECK(registry.has("test_linked"));

    // Unloading withdraws its modules; the code stays linked, so another
    // application finds it again.
    libraries.unload_all();
    CHECK(libraries.size() == 0);
    CHECK_FALSE(registry.has("test_linked"));
    CHECK(app::linked_module_library("TestLinked") != nullptr);

    // A name with a directory or an extension names a file, never a
    // library linked in.
    value.module_libraries = {std::string{"TestLinked"} + k_suffix};
    error.clear();
    CHECK_FALSE(libraries.load_project(value, directory.path(), error));
    CHECK(contains(error, "not found"));

    app::unlink_module_library("TestLinked");
    CHECK(app::linked_module_library("TestLinked") == nullptr);
}

TEST_CASE("module libraries: a library linked into the executable is checked as a loaded one is")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    runtime::game_module_registry registry;
    app::module_libraries libraries{registry};

    app::link_module_library("TestLinkedMismatched", &mismatched_linked_entry);
    app::project value;
    value.module_libraries = {"TestLinkedMismatched"};
    std::string error;
    CHECK_FALSE(libraries.load_project(value, {}, error));
    CHECK(contains(error, "'TestLinkedMismatched' (linked into the executable) is refused"));
    CHECK(contains(error, "built against AlphaEngine " + std::to_string(ALPHA_VERSION_MAJOR + 1)));
    CHECK(libraries.size() == 0);
    CHECK(registry.names().empty());
    app::unlink_module_library("TestLinkedMismatched");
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

#if defined(ALPHA_TEST_MODULE_RELOAD_1_PATH)

namespace
{
    // A game's module library, in a directory of its own, as a rebuild
    // writes it: test_reload, built RELOAD_BUILD 1, 2 or 3.
    struct reload_fixture
    {
        reload_fixture()
        {
            scenes.init();
            services.scenes = &scenes;
            library_file = directory.path() / (std::string{"Reloadable"} + k_suffix);
            build(ALPHA_TEST_MODULE_RELOAD_1_PATH);
            libraries.enable_hot_reload(directory.path() / "copies");
        }

        ~reload_fixture()
        {
            scenes.quit();
        }

        reload_fixture(const reload_fixture&) = delete;
        reload_fixture& operator=(const reload_fixture&) = delete;

        // Writes @p built over the library's file, as a link does.
        void build(const char* built) const
        {
            std::filesystem::copy_file(built, library_file, std::filesystem::copy_options::overwrite_existing);
        }

        // The counter behaviour on the module's node.
        const runtime::behavior* counter()
        {
            runtime::node* node = scenes.persistent_scene().find(core::string_id{"test_reload_node"});
            const runtime::behavior_component* holder =
                node != nullptr ? node->get_component<runtime::behavior_component>() : nullptr;
            return holder != nullptr ? holder->get() : nullptr;
        }

        // The counter's turns, read through its registered field.
        double turns()
        {
            const runtime::behavior* logic = counter();
            const runtime::type_info* type = runtime::default_type_registry().find("test_reloadable_counter");
            if (logic == nullptr || type == nullptr || type->find_field("turns") == nullptr)
            {
                return -1.0;
            }
            const runtime::field_value value = type->find_field("turns")->get(dynamic_cast<const void*>(logic));
            if (const auto* integer = std::get_if<int64_t>(&value))
            {
                return static_cast<double>(*integer);
            }
            if (const auto* number = std::get_if<float>(&value))
            {
                return static_cast<double>(*number);
            }
            return -1.0;
        }

        // The scenes go before the libraries, as the engine goes before
        // the application's libraries.
        tests::temporary_directory directory;
        std::filesystem::path library_file;
        runtime::game_module_registry registry;
        app::module_libraries libraries{registry};
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        // What the reload works through: the scenes, and no renderer.
        runtime::engine_services services;
    };
} // namespace

TEST_CASE("module libraries: a reload runs the new build's code on the objects the old one made, with their state")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    reload_fixture fixture;
    std::string error;
    REQUIRE_MESSAGE(fixture.libraries.load(fixture.library_file, error), error);
    const std::filesystem::path first_copy = fixture.libraries.loaded_file(0);
    CHECK(first_copy != fixture.library_file);
    const runtime::engine_services services;
    REQUIRE(fixture.registry.install("test_reload", fixture.scenes.persistent_scene(), services));
    fixture.scenes.update();
    fixture.scenes.update();
    CHECK(fixture.turns() == doctest::Approx(2.0));

    // The file is rebuilt while the library runs from its copy.
    fixture.build(ALPHA_TEST_MODULE_RELOAD_2_PATH);
    REQUIRE_MESSAGE(fixture.libraries.reload(0, &fixture.services, error), error);
    CHECK(fixture.registry.has("test_reload"));
    CHECK_FALSE(std::filesystem::exists(first_copy));
    CHECK(fixture.turns() == doctest::Approx(2.0));
    fixture.scenes.update();
    CHECK(fixture.turns() == doctest::Approx(4.0));

    // The library's component came back with its value, and its type
    // information is the new build's.
    runtime::node* node = fixture.scenes.persistent_scene().find(core::string_id{"test_reload_node"});
    REQUIRE(node != nullptr);
    const runtime::type_info* marker = runtime::default_type_registry().find("test_reloadable_marker");
    REQUIRE(marker != nullptr);
    const void* restored = marker->find(*node);
    REQUIRE(restored != nullptr);
    CHECK(std::get<int64_t>(marker->find_field("value")->get(restored)) == 5);
    CHECK(fixture.libraries.size() == 1);
}

TEST_CASE("module libraries: a reload a tool asks for happens at the next update")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    reload_fixture fixture;
    std::string error;
    REQUIRE_MESSAGE(fixture.libraries.load(fixture.library_file, error), error);
    const runtime::engine_services services;
    REQUIRE(fixture.registry.install("test_reload", fixture.scenes.persistent_scene(), services));
    fixture.scenes.update();

    CHECK(fixture.libraries.update(&fixture.services) == 0);
    fixture.build(ALPHA_TEST_MODULE_RELOAD_2_PATH);
    fixture.libraries.request_reload();
    CHECK(fixture.libraries.update(&fixture.services) == 1);
    fixture.scenes.update();
    CHECK(fixture.turns() == doctest::Approx(3.0));
}

TEST_CASE("module libraries: a reload request loads a library the project names that was missing at start")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    reload_fixture fixture;
    // The project's library is not built yet: start-up skips it.
    std::filesystem::remove(fixture.library_file);
    app::project value;
    value.file = fixture.directory.path() / "project.json";
    value.module_libraries = {"Reloadable"};
    std::string error;
    REQUIRE_MESSAGE(fixture.libraries.load_project(value, fixture.directory.path() / "bin", error, true), error);
    CHECK(fixture.libraries.size() == 0);
    CHECK(fixture.libraries.skipped() == std::vector<std::string>{"Reloadable"});
    CHECK_FALSE(fixture.registry.has("test_reload"));

    // A request while it is still missing leaves it skipped.
    fixture.libraries.request_reload();
    CHECK(fixture.libraries.update(&fixture.services) == 0);
    CHECK(fixture.libraries.skipped() == std::vector<std::string>{"Reloadable"});
    CHECK(fixture.libraries.take_loaded_late().empty());

    // Built, it is not loaded until a request asks.
    fixture.build(ALPHA_TEST_MODULE_RELOAD_1_PATH);
    CHECK(fixture.libraries.update(&fixture.services) == 0);
    CHECK(fixture.libraries.size() == 0);

    // The request loads it, from a copy, and its modules are offered.
    fixture.libraries.request_reload();
    CHECK(fixture.libraries.update(&fixture.services) == 0);
    CHECK(fixture.libraries.size() == 1);
    CHECK(fixture.libraries.skipped().empty());
    CHECK(fixture.libraries.take_loaded_late() == std::vector<std::string>{"Reloadable"});
    CHECK(fixture.libraries.take_loaded_late().empty());
    CHECK(fixture.libraries.loaded_file(0) != fixture.library_file);
    REQUIRE(fixture.registry.has("test_reload"));
    REQUIRE(fixture.registry.install("test_reload", fixture.scenes.persistent_scene(), fixture.services));
    fixture.scenes.update();
    CHECK(fixture.turns() == doctest::Approx(1.0));

    // From then on it reloads as a library loaded at start does.
    fixture.build(ALPHA_TEST_MODULE_RELOAD_2_PATH);
    fixture.libraries.request_reload();
    CHECK(fixture.libraries.update(&fixture.services) == 1);
    CHECK(fixture.libraries.take_loaded_late().empty());
}

TEST_CASE("module libraries: with the files not watched, a reload request still reloads")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    reload_fixture fixture;
    fixture.libraries.enable_hot_reload(fixture.directory.path() / "copies", false);
    std::string error;
    REQUIRE_MESSAGE(fixture.libraries.load(fixture.library_file, error), error);
    const runtime::engine_services services;
    REQUIRE(fixture.registry.install("test_reload", fixture.scenes.persistent_scene(), services));
    fixture.scenes.update();

    fixture.build(ALPHA_TEST_MODULE_RELOAD_2_PATH);
    CHECK(fixture.libraries.update(&fixture.services) == 0);
    fixture.libraries.request_reload();
    CHECK(fixture.libraries.update(&fixture.services) == 1);
    fixture.scenes.update();
    CHECK(fixture.turns() == doctest::Approx(3.0));
}

TEST_CASE("module libraries: a build that fails to load leaves the old one running, with its objects")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    reload_fixture fixture;
    std::string error;
    REQUIRE_MESSAGE(fixture.libraries.load(fixture.library_file, error), error);
    const runtime::engine_services services;
    REQUIRE(fixture.registry.install("test_reload", fixture.scenes.persistent_scene(), services));
    fixture.scenes.update();

    // A build of another engine version is refused.
    std::filesystem::copy_file(
        ALPHA_TEST_MODULE_MISMATCHED_PATH, fixture.library_file, std::filesystem::copy_options::overwrite_existing);
    CHECK_FALSE(fixture.libraries.reload(0, &fixture.services, error));
    CHECK(contains(error, "is refused"));
    CHECK(fixture.libraries.size() == 1);
    CHECK(fixture.registry.has("test_reload"));
    fixture.scenes.update();
    CHECK(fixture.turns() == doctest::Approx(2.0));
}

TEST_CASE("module libraries: a build whose code something still holds is not unloaded, and keeps running")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    reload_fixture fixture;
    fixture.build(ALPHA_TEST_MODULE_RELOAD_4_PATH);
    std::string error;
    REQUIRE_MESSAGE(fixture.libraries.load(fixture.library_file, error), error);
    const std::filesystem::path loaded = fixture.libraries.loaded_file(0);
    const runtime::engine_services services;
    REQUIRE(fixture.registry.install("test_reload", fixture.scenes.persistent_scene(), services));
    fixture.scenes.update();

    // The engine component holding the library's mesh source is no object
    // of the library's to take out, so the old build must stay.
    fixture.build(ALPHA_TEST_MODULE_RELOAD_2_PATH);
    CHECK_FALSE(fixture.libraries.reload(0, &fixture.services, error));
    CHECK(contains(error, "the mesh source of node 'test_reload_leftover'"));
    CHECK(fixture.libraries.loaded_file(0) == loaded);
    CHECK(std::filesystem::exists(loaded));
    CHECK(fixture.registry.has("test_reload"));
    // Its objects came back, on the build it had.
    CHECK(fixture.turns() == doctest::Approx(1.0));
    fixture.scenes.update();
    CHECK(fixture.turns() == doctest::Approx(2.0));
    // The same build is not tried again until the file changes.
    CHECK(fixture.libraries.update(&fixture.services) == 0);
}

TEST_CASE("module libraries: a build that subscribed straight on the event bus is not unloaded, and keeps running")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    reload_fixture fixture;
    core::event_bus events;
    fixture.services.events = &events;
    fixture.build(ALPHA_TEST_MODULE_RELOAD_5_PATH);
    std::string error;
    REQUIRE_MESSAGE(fixture.libraries.load(fixture.library_file, error), error);
    const std::filesystem::path loaded = fixture.libraries.loaded_file(0);
    REQUIRE(fixture.registry.install("test_reload", fixture.scenes.persistent_scene(), fixture.services));
    fixture.scenes.update();

    fixture.build(ALPHA_TEST_MODULE_RELOAD_2_PATH);
    CHECK_FALSE(fixture.libraries.reload(0, &fixture.services, error));
    CHECK(contains(error, "a listener of event"));
    CHECK(fixture.libraries.loaded_file(0) == loaded);
    CHECK(fixture.turns() == doctest::Approx(1.0));
    fixture.scenes.update();
    CHECK(fixture.turns() == doctest::Approx(2.0));
    // The listener still runs the build it had.
    events.emit<core::key_down>();
}

TEST_CASE("module libraries: a build that made a shared material the scene keeps is not unloaded, and keeps running")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    reload_fixture fixture;
    fixture.build(ALPHA_TEST_MODULE_RELOAD_6_PATH);
    std::string error;
    REQUIRE_MESSAGE(fixture.libraries.load(fixture.library_file, error), error);
    const std::filesystem::path loaded = fixture.libraries.loaded_file(0);
    const runtime::engine_services services;
    REQUIRE(fixture.registry.install("test_reload", fixture.scenes.persistent_scene(), services));
    fixture.scenes.update();

    // The material's type is no concern of the library's, but the control
    // block that releases it is the library's code.
    fixture.build(ALPHA_TEST_MODULE_RELOAD_2_PATH);
    CHECK_FALSE(fixture.libraries.reload(0, &fixture.services, error));
    CHECK(contains(error, "the material of node 'test_reload_shared' (a shared pointer its code made)"));
    CHECK(fixture.libraries.loaded_file(0) == loaded);
    CHECK(fixture.turns() == doctest::Approx(1.0));
    fixture.scenes.update();
    CHECK(fixture.turns() == doctest::Approx(2.0));
}

TEST_CASE("module libraries: a light a build made through the engine's factory stays across its reload")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    reload_fixture fixture;
    fixture.build(ALPHA_TEST_MODULE_RELOAD_7_PATH);
    std::string error;
    REQUIRE_MESSAGE(fixture.libraries.load(fixture.library_file, error), error);
    const runtime::engine_services services;
    REQUIRE(fixture.registry.install("test_reload", fixture.scenes.persistent_scene(), services));
    fixture.scenes.update();
    runtime::node* lit = fixture.scenes.persistent_scene().find(core::string_id{"test_reload_lit"});
    REQUIRE(lit != nullptr);
    const rendering_engine::light* light = lit->get_component<runtime::light_component>()->get();
    REQUIRE(light != nullptr);

    // The engine made the light, so nothing of it is the library's: the
    // reload goes through, and the light outlives the build that asked for
    // it, to be destroyed with the scene once the library is gone.
    fixture.build(ALPHA_TEST_MODULE_RELOAD_2_PATH);
    REQUIRE_MESSAGE(fixture.libraries.reload(0, &fixture.services, error), error);
    CHECK(lit->get_component<runtime::light_component>()->get() == light);
    CHECK(light->type() == rendering_engine::light_type::ambient);
    fixture.scenes.update();
    CHECK(fixture.turns() == doctest::Approx(3.0));
}

TEST_CASE("module libraries: a reloaded type whose fields changed starts from its defaults")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    reload_fixture fixture;
    std::string error;
    REQUIRE_MESSAGE(fixture.libraries.load(fixture.library_file, error), error);
    const runtime::engine_services services;
    REQUIRE(fixture.registry.install("test_reload", fixture.scenes.persistent_scene(), services));
    fixture.scenes.update();
    fixture.scenes.update();

    fixture.build(ALPHA_TEST_MODULE_RELOAD_3_PATH);
    REQUIRE_MESSAGE(fixture.libraries.reload(0, &fixture.services, error), error);
    CHECK(fixture.turns() == doctest::Approx(0.0));
    fixture.scenes.update();
    CHECK(fixture.turns() == doctest::Approx(3.0));
}

#endif
