// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <app/project_selection.hpp>
#include <core/os/os.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/tool.hpp>
#include <tests/support/test_support.hpp>

// app::application::run picks the project with app::select_project and hands
// app::make_project_info of it to the engine (engine::set_project) before
// engine::init, which makes the tool_context every tool's init is handed.
// run cannot reach tool::init without a window and a GPU, so these cases
// check the two halves: the pick from each of the four sources, and the
// hand-over from the engine to a tool, through a tool_context made as
// engine::init makes it, on an engine that is never brought up.

namespace
{
    // A project directory holding a project file named @p name, with its content directory.
    struct project_directory
    {
        explicit project_directory(const std::string& name)
        {
            std::filesystem::create_directory(directory.path() / "content");
            file =
                directory.write_file("project.json",
                                     R"({"format": "alphaengine.project", "version": 1, "name": ")" + name +
                                         R"(", "startup_scene": "scenes/start.scene.json", "modules": ["gameplay"]})");
        }

        tests::temporary_directory directory;
        std::filesystem::path file;
    };

    // A project built in code, as an executable sets with set_default_project.
    app::project default_project()
    {
        app::project value;
        value.name = "executable default";
        value.modules = {"built_in"};
        return value;
    }

    // Records the project its context gives at init.
    struct project_reading_tool final : runtime::tool
    {
        void init(runtime::tool_context& context) override
        {
            seen = context.project();
        }

        void shutdown() override {}

        runtime::project_info seen;
    };

    // Hands @p selected to an engine as application::run does and returns what a tool's init sees of it.
    runtime::project_info seen_by_tool(const app::selected_project& selected)
    {
        runtime::engine engine{runtime::engine_settings{}};
        engine.set_project(app::make_project_info(selected));
        runtime::tool_context context{engine};
        project_reading_tool tool;
        tool.init(context);
        tool.shutdown();
        return tool.seen;
    }

    // select_project's pick, failing the test with the reason when there is none.
    app::selected_project select(const std::optional<std::string>& option,
                                 const std::optional<app::project>& fallback,
                                 const std::filesystem::path& executable_directory)
    {
        std::string error;
        std::optional<app::selected_project> result =
            app::select_project(option, fallback, executable_directory, error);
        INFO(error);
        REQUIRE(result.has_value());
        return std::move(*result);
    }

    // Checks that a tool sees the project read from @p expected's file, named by @p source.
    void check_file_project(const app::selected_project& selected,
                            const project_directory& expected,
                            const std::string& name,
                            runtime::project_source source)
    {
        CHECK(selected.source == source);
        CHECK(selected.value.name == name);

        const runtime::project_info seen = seen_by_tool(selected);
        CHECK(seen.source == source);
        CHECK(seen.name == name);
        CHECK(std::filesystem::equivalent(seen.file, expected.file));
        CHECK(std::filesystem::equivalent(seen.root, expected.directory.path()));
        CHECK(std::filesystem::equivalent(seen.content_root, expected.directory.path() / "content"));
        CHECK(seen.startup_scene == "scenes/start.scene.json");
        REQUIRE(seen.modules.size() == 1);
        CHECK(seen.modules.front() == "gameplay");
        CHECK(seen.module_libraries.empty());
    }
} // namespace

TEST_CASE("project selection: a tool sees the project --project names, over every other source")
{
    const project_directory option{"option"};
    const project_directory variable{"variable"};
    const project_directory beside{"beside"};
    const tests::scoped_environment_variable environment{app::k_project_variable,
                                                         core::os::path_to_utf8(variable.directory.path())};

    const app::selected_project selected =
        select(core::os::path_to_utf8(option.file), default_project(), beside.directory.path());
    check_file_project(selected, option, "option", runtime::project_source::command_line);
}

TEST_CASE("project selection: a tool sees the project ALPHAENGINE_PROJECT names, over the executable's")
{
    const project_directory variable{"variable"};
    const project_directory beside{"beside"};
    const tests::scoped_environment_variable environment{app::k_project_variable,
                                                         core::os::path_to_utf8(variable.directory.path())};

    const app::selected_project selected = select(std::nullopt, default_project(), beside.directory.path());
    check_file_project(selected, variable, "variable", runtime::project_source::environment);
}

TEST_CASE("project selection: a tool sees the project beside the executable, over the executable's default")
{
    const project_directory beside{"beside"};
    const tests::scoped_environment_variable environment{app::k_project_variable, std::string{}};

    const app::selected_project selected = select(std::nullopt, default_project(), beside.directory.path());
    check_file_project(selected, beside, "beside", runtime::project_source::beside_executable);
}

TEST_CASE("project selection: the project file named after the executable comes before project.json")
{
    const project_directory beside{"shared"};
    const tests::scoped_environment_variable environment{app::k_project_variable, std::nullopt};
    beside.directory.write_file(
        "game_server.project.json",
        R"({"format": "alphaengine.project", "version": 1, "name": "server", "startup_scene": "scenes/start.scene.json"})");

    std::string error;
    const std::optional<app::selected_project> server =
        app::select_project(std::nullopt, default_project(), beside.directory.path(), error, "game_server");
    INFO(error);
    REQUIRE(server.has_value());
    CHECK(server->source == runtime::project_source::beside_executable);
    CHECK(server->value.name == "server");

    // Another executable in the same directory has no file of its own and
    // takes project.json.
    const std::optional<app::selected_project> game =
        app::select_project(std::nullopt, default_project(), beside.directory.path(), error, "game");
    REQUIRE(game.has_value());
    CHECK(game->value.name == "shared");
}

TEST_CASE("project selection: a tool sees the project the executable set when nothing else names one")
{
    const tests::temporary_directory executable_directory;
    const tests::scoped_environment_variable environment{app::k_project_variable, std::nullopt};

    const app::selected_project selected = select(std::nullopt, default_project(), executable_directory.path());
    CHECK(selected.source == runtime::project_source::executable_default);

    const runtime::project_info seen = seen_by_tool(selected);
    CHECK(seen.source == runtime::project_source::executable_default);
    CHECK(seen.name == "executable default");
    CHECK(seen.file.empty());
    CHECK(seen.root.empty());
    REQUIRE(seen.modules.size() == 1);
    CHECK(seen.modules.front() == "built_in");
}

TEST_CASE("project selection: a source that names an unreadable project stops the search")
{
    const project_directory beside{"beside"};
    const tests::temporary_directory empty;
    const tests::scoped_environment_variable environment{app::k_project_variable, std::nullopt};

    std::string error;
    CHECK_FALSE(
        app::select_project(core::os::path_to_utf8(empty.path()), default_project(), beside.directory.path(), error)
            .has_value());
    CHECK_FALSE(error.empty());
}

TEST_CASE("project selection: there is no project when no source names one")
{
    const tests::temporary_directory executable_directory;
    const tests::scoped_environment_variable environment{app::k_project_variable, std::nullopt};

    std::string error;
    CHECK_FALSE(app::select_project(std::nullopt, std::nullopt, executable_directory.path(), error).has_value());
    CHECK(error.find(app::k_project_variable) != std::string::npos);
}

TEST_CASE("project selection: an engine handed no project gives its tools none")
{
    runtime::engine engine{runtime::engine_settings{}};
    runtime::tool_context context{engine};
    CHECK(context.project().source == runtime::project_source::none);
    CHECK(context.project().name.empty());
    CHECK(std::string{runtime::project_source_name(runtime::project_source::beside_executable)} ==
          "beside the executable");
}

TEST_CASE(
    "project selection: the executable's plugin content is mounted for any project, the project's taking its place")
{
    const tests::temporary_directory directory;
    std::filesystem::create_directories(directory.path() / "greeter");
    std::filesystem::create_directories(directory.path() / "fmod");
    std::filesystem::create_directories(directory.path() / "project_fmod");
    const std::vector<app::plugin_content_root> registered{
        {"greeter", directory.path() / "greeter"},
        {"fmod", directory.path() / "fmod"},
        {"missing", directory.path() / "not_here"},
    };

    SUBCASE("a project that names none mounts every registered directory that exists")
    {
        const std::vector<app::plugin_content_root> mounted = app::plugin_content_to_mount(app::project{}, registered);
        REQUIRE(mounted.size() == 2);
        CHECK(mounted[0].name == "greeter");
        CHECK(mounted[1].name == "fmod");
    }
    SUBCASE("a project's own directory for a plugin takes the registered one's place")
    {
        app::project value;
        value.plugin_content.push_back({"fmod", directory.path() / "project_fmod"});
        const std::vector<app::plugin_content_root> mounted = app::plugin_content_to_mount(value, registered);
        REQUIRE(mounted.size() == 2);
        CHECK(mounted[0].name == "greeter");
        CHECK(mounted[1].name == "fmod");
        CHECK(mounted[1].root == directory.path() / "project_fmod");
    }
}
