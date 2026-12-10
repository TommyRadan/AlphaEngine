// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <app/project.hpp>
#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // Reads the project at @p path, failing the test with the reason when it cannot.
    app::project read_valid(const std::filesystem::path& path)
    {
        std::string error;
        std::optional<app::project> result = app::read_project(path, error);
        INFO(error);
        REQUIRE(result.has_value());
        CHECK(error.empty());
        return *result;
    }

    // The reason read_project gives for the project file holding @p text; empty when it reads.
    std::string rejection(const tests::temporary_directory& directory, const char* text)
    {
        const std::filesystem::path file = directory.write_file("project.json", text);
        std::string error;
        const std::optional<app::project> result = app::read_project(file, error);
        if (result.has_value())
        {
            return {};
        }
        CHECK_FALSE(error.empty());
        return error;
    }

    // Runs split_project_option over @p arguments, which become argv in order.
    app::project_command_line split(std::vector<std::string>& arguments)
    {
        std::vector<char*> argv;
        argv.reserve(arguments.size() + 1);
        for (std::string& argument : arguments)
        {
            argv.push_back(argument.data());
        }
        argv.push_back(nullptr);
        return app::split_project_option(static_cast<int>(arguments.size()), argv.data());
    }

    std::vector<std::string> texts(const app::project_command_line& line)
    {
        std::vector<std::string> result;
        result.reserve(line.arguments.size());
        for (const char* argument : line.arguments)
        {
            result.emplace_back(argument);
        }
        return result;
    }
} // namespace

TEST_CASE("project: a full project file reads every field, with paths resolved against the file's directory")
{
    tests::temporary_directory directory;
    std::filesystem::create_directories(directory.path() / "game" / "assets");
    const std::filesystem::path file = directory.write_file("game/project.json", R"({
        "format": "alphaengine.project",
        "version": 1,
        "name": "Fog",
        "content_root": "assets",
        "startup_scene": "scenes/start.scene.json",
        "modules": ["camera", "exit", "fog_demo"],
        "module_libraries": ["Gameplay", "plugins/Extra.so"],
        "settings": {"window": {"title": "Fog"}}
    })");

    const app::project project = read_valid(file);
    CHECK(project.name == "Fog");
    CHECK(project.file == file.lexically_normal());
    CHECK(project.content_root == (directory.path() / "game" / "assets").lexically_normal());
    CHECK(project.startup_scene == "scenes/start.scene.json");
    CHECK(project.modules == std::vector<std::string>{"camera", "exit", "fog_demo"});
    CHECK(project.module_libraries == std::vector<std::string>{"Gameplay", "plugins/Extra.so"});
    REQUIRE_FALSE(project.settings.empty());
    CHECK(nlohmann::json::parse(project.settings) == nlohmann::json::parse(R"({"window": {"title": "Fog"}})"));
}

TEST_CASE("project: a directory reads the project.json inside it")
{
    tests::temporary_directory directory;
    const std::filesystem::path file =
        directory.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Dir"})");
    const app::project project = read_valid(directory.path());
    CHECK(project.name == "Dir");
    CHECK(project.file == file.lexically_normal());
}

TEST_CASE("project: the optional fields default to content beside the file, no scene, no modules and no settings")
{
    tests::temporary_directory directory;
    std::filesystem::create_directories(directory.path() / "content");
    directory.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Bare"})");

    const app::project project = read_valid(directory.path());
    CHECK(project.content_root == (directory.path() / "content").lexically_normal());
    CHECK(project.startup_scene.empty());
    CHECK(project.modules.empty());
    CHECK(project.module_libraries.empty());
    CHECK(project.plugin_content.empty());
    CHECK(project.settings.empty());
}

TEST_CASE("project: an absolute content root is kept as it is")
{
    tests::temporary_directory directory;
    const std::filesystem::path root = directory.path() / "elsewhere";
    std::filesystem::create_directories(root);
    nlohmann::json document = {{"format", "alphaengine.project"}, {"version", 1}, {"name", "Absolute"}};
    document["content_root"] = core::os::path_to_utf8(root);
    directory.write_file("project.json", document.dump());

    CHECK(read_valid(directory.path()).content_root == root.lexically_normal());
}

TEST_CASE("project: plugin_content names each plugin's content directory, relative to the project file")
{
    tests::temporary_directory directory;
    const std::filesystem::path elsewhere = directory.path() / "elsewhere";
    nlohmann::json document = {{"format", "alphaengine.project"}, {"version", 1}, {"name", "Plugged"}};
    document["plugin_content"] = {{"greeter", "plugins/greeter/content"}, {"fmod", core::os::path_to_utf8(elsewhere)}};
    directory.write_file("project.json", document.dump());

    const app::project project = read_valid(directory.path());
    REQUIRE(project.plugin_content.size() == 2);
    CHECK(project.plugin_content[0].name == "fmod");
    CHECK(project.plugin_content[0].root == elsewhere.lexically_normal());
    CHECK(project.plugin_content[1].name == "greeter");
    CHECK(project.plugin_content[1].root == (directory.path() / "plugins/greeter/content").lexically_normal());
}

TEST_CASE("project: plugin_content that is not an object, or names a plugin the engine's prefixes keep, is refused")
{
    tests::temporary_directory directory;
    const std::string head = R"({"format": "alphaengine.project", "version": 1, "name": "Bad", "plugin_content": )";
    CHECK(rejection(directory, (head + R"(["greeter"]})").c_str()).find("not an object") != std::string::npos);
    CHECK(rejection(directory, (head + R"({"engine": "x"}})").c_str()).find("engine, cooked") != std::string::npos);
    CHECK(rejection(directory, (head + R"({"cooked": "x"}})").c_str()).find("engine, cooked") != std::string::npos);
    CHECK(rejection(directory, (head + R"({"Greeter": "x"}})").c_str()).find("not a plugin name") != std::string::npos);
    CHECK(rejection(directory, (head + R"({"greeter": 3}})").c_str()).find("no directory") != std::string::npos);
}

TEST_CASE("project: a module listed twice is installed once, in the place of its first mention")
{
    tests::temporary_directory directory;
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    directory.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Twice",
        "modules": ["exit", "camera", "exit"]})");
    CHECK(read_valid(directory.path()).modules == std::vector<std::string>{"exit", "camera"});
}

TEST_CASE("project: a module library listed twice is loaded once, in the place of its first mention")
{
    tests::temporary_directory directory;
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    directory.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Twice",
        "module_libraries": ["Gameplay", "Tools", "Gameplay"]})");
    CHECK(read_valid(directory.path()).module_libraries == std::vector<std::string>{"Gameplay", "Tools"});
}

TEST_CASE("project: unknown keys and a missing content root are warned about, not refused")
{
    tests::temporary_directory directory;
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    directory.write_file("project.json", R"({"format": "alphaengine.project", "version": 1, "name": "Lenient",
        "content_root": "does-not-exist", "author": "someone"})");
    const app::project project = read_valid(directory.path());
    CHECK(project.content_root == (directory.path() / "does-not-exist").lexically_normal());
}

TEST_CASE("project: a file that is not a version 1 project is refused with the reason")
{
    tests::temporary_directory directory;

    CHECK(rejection(directory, "{ not json").find("not valid JSON") != std::string::npos);
    CHECK(rejection(directory, "[1, 2]").find("not a JSON object") != std::string::npos);
    CHECK(rejection(directory, R"({"version": 1, "name": "x"})").find("\"format\"") != std::string::npos);
    CHECK(rejection(directory, R"({"format": "something.else", "version": 1, "name": "x"})").find("\"format\"") !=
          std::string::npos);
    CHECK(rejection(directory, R"({"format": "alphaengine.project", "name": "x"})").find("\"version\"") !=
          std::string::npos);
    CHECK(
        rejection(directory, R"({"format": "alphaengine.project", "version": "1", "name": "x"})").find("\"version\"") !=
        std::string::npos);
    CHECK(rejection(directory, R"({"format": "alphaengine.project", "version": 2, "name": "x"})").find("version 2") !=
          std::string::npos);
    CHECK(rejection(directory, R"({"format": "alphaengine.project", "version": 0, "name": "x"})").find("version 0") !=
          std::string::npos);
    CHECK(rejection(directory, R"({"format": "alphaengine.project", "version": 1})").find("\"name\"") !=
          std::string::npos);
    CHECK(rejection(directory, R"({"format": "alphaengine.project", "version": 1, "name": ""})").find("\"name\"") !=
          std::string::npos);
    CHECK(rejection(directory, R"({"format": "alphaengine.project", "version": 1, "name": 3})").find("\"name\"") !=
          std::string::npos);
    CHECK(rejection(directory, R"({"format": "alphaengine.project", "version": 1, "name": "x", "content_root": 1})")
              .find("\"content_root\"") != std::string::npos);
    CHECK(rejection(directory, R"({"format": "alphaengine.project", "version": 1, "name": "x", "startup_scene": []})")
              .find("\"startup_scene\"") != std::string::npos);
    CHECK(rejection(directory, R"({"format": "alphaengine.project", "version": 1, "name": "x", "modules": "camera"})")
              .find("\"modules\"") != std::string::npos);
    CHECK(rejection(directory, R"({"format": "alphaengine.project", "version": 1, "name": "x", "modules": [""]})")
              .find("\"modules\"") != std::string::npos);
    CHECK(rejection(directory, R"({"format": "alphaengine.project", "version": 1, "name": "x", "modules": [1]})")
              .find("\"modules\"") != std::string::npos);
    CHECK(rejection(directory,
                    R"({"format": "alphaengine.project", "version": 1, "name": "x", "module_libraries": "Gameplay"})")
              .find("\"module_libraries\"") != std::string::npos);
    CHECK(rejection(directory,
                    R"({"format": "alphaengine.project", "version": 1, "name": "x", "module_libraries": [""]})")
              .find("\"module_libraries\"") != std::string::npos);
    CHECK(rejection(directory, R"({"format": "alphaengine.project", "version": 1, "name": "x", "settings": []})")
              .find("\"settings\"") != std::string::npos);
}

TEST_CASE("project: a missing file is refused, naming the file")
{
    tests::temporary_directory directory;
    std::string error;
    CHECK_FALSE(app::read_project(directory.path() / "missing.json", error).has_value());
    CHECK(error.find("missing.json") != std::string::npos);

    // A directory with no project.json in it names the project.json it looked for.
    error.clear();
    CHECK_FALSE(app::read_project(directory.path(), error).has_value());
    CHECK(error.find(app::k_project_file_name) != std::string::npos);
}

TEST_CASE("project: every project of the tree reads, and runs modules or a startup scene that reads")
{
    // ALPHAENGINE_SOURCE_DIR is the repository root, which the test target defines. The engine's own projects are the
    // smoke-run fixtures and the consumer games; the sample games are in the AlphaSamples repository.
    const std::filesystem::path root{ALPHAENGINE_SOURCE_DIR};
    std::vector<std::filesystem::path> projects;
    for (const std::filesystem::path& directory : {root / "tests" / "fixtures", root / "tests" / "consumer"})
    {
        REQUIRE(std::filesystem::is_directory(directory));
        for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator{directory})
        {
            if (entry.is_directory() && std::filesystem::is_regular_file(entry.path() / app::k_project_file_name))
            {
                projects.push_back(entry.path());
            }
        }
    }
    int count = 0;
    for (const std::filesystem::path& path : projects)
    {
        INFO(core::os::path_to_utf8(path));
        const app::project project = read_valid(path);
        CHECK_FALSE(project.name.empty());
        // A project with nothing to install is its startup scene and the scripts that scene runs.
        CHECK((!project.modules.empty() || !project.startup_scene.empty()));
        CHECK(std::filesystem::is_directory(project.content_root));
        if (!project.startup_scene.empty())
        {
            // A startup scene named by GUID is looked up the way the engine does, in the content root's asset
            // database; read-only, so the check writes no meta file into the source tree.
            std::filesystem::path scene = core::os::utf8_path(project.startup_scene);
            if (const std::optional<core::guid> id = core::guid::parse(project.startup_scene))
            {
                assets::asset_database database{project.content_root, false};
                {
                    const tests::scoped_log_level quiet{core::logging::verbosity::error};
                    database.scan();
                }
                const std::optional<std::string> path = database.path_of(*id);
                REQUIRE_MESSAGE(path.has_value(), "no asset in the content root has the startup scene's GUID");
                scene = core::os::utf8_path(*path);
            }
            std::string error;
            CHECK_MESSAGE(runtime::scene_document::read(project.content_root / scene, &error).has_value(), error);
        }
        ++count;
    }
    CHECK(count > 0);
}

TEST_CASE("project: --project is taken out of the command line, in both spellings, the last one winning")
{
    std::vector<std::string> arguments = {
        "AlphaEngine", "--width", "640", "--project", "projects/fog", "--frames", "3", "--project=projects/line"};
    const app::project_command_line line = split(arguments);
    REQUIRE(line.project.has_value());
    CHECK(*line.project == "projects/line");
    CHECK(texts(line) == std::vector<std::string>{"AlphaEngine", "--width", "640", "--frames", "3"});
}

TEST_CASE("project: a command line without --project is kept whole")
{
    std::vector<std::string> arguments = {"AlphaEngine", "--projection", "ortho", "--project-root=x", "--help"};
    const app::project_command_line line = split(arguments);
    CHECK_FALSE(line.project.has_value());
    CHECK(texts(line) == arguments);

    // argv[0] is the program, whatever it reads.
    std::vector<std::string> program_only = {"--project"};
    const app::project_command_line program = split(program_only);
    CHECK_FALSE(program.project.has_value());
    CHECK(texts(program) == program_only);
}

TEST_CASE("project: --project with no value is dropped")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    std::vector<std::string> trailing = {"AlphaEngine", "--frames", "3", "--project"};
    const app::project_command_line line = split(trailing);
    CHECK_FALSE(line.project.has_value());
    CHECK(texts(line) == std::vector<std::string>{"AlphaEngine", "--frames", "3"});

    std::vector<std::string> empty = {"AlphaEngine", "--project="};
    const app::project_command_line empty_line = split(empty);
    CHECK_FALSE(empty_line.project.has_value());
    CHECK(texts(empty_line) == std::vector<std::string>{"AlphaEngine"});
}

TEST_CASE("project: the settings layers are the content root, then the project's own settings")
{
    app::project project;
    project.name = "Layers";
    CHECK(app::project_settings_layers(project).empty());

    tests::temporary_directory directory;
    project.content_root = directory.path() / "content";
    project.settings = R"({"window":{"title":"Layers"}})";
    const std::vector<std::string> layers = app::project_settings_layers(project);
    REQUIRE(layers.size() == 2);
    const nlohmann::json content = nlohmann::json::parse(layers[0]);
    CHECK(content["content"]["root"] == core::os::path_to_utf8(project.content_root));
    CHECK(layers[1] == project.settings);

    project.content_root.clear();
    CHECK(app::project_settings_layers(project) == std::vector<std::string>{project.settings});
}

TEST_CASE("project: chunks name the content's parts, and a chunk list that is not one refuses the project")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.write_file("project.json", R"({
        "format": "alphaengine.project", "version": 1, "name": "Chunks",
        "chunks": [{"name": "bonus", "ships": false, "directories": ["bonus/"]}]})");
    const app::project project = read_valid(file);
    const nlohmann::json chunks = nlohmann::json::parse(project.chunks);
    REQUIRE(chunks.size() == 1);
    CHECK(chunks[0]["name"] == "bonus");
    CHECK(read_valid(directory.write_file("plain.project.json",
                                          R"({"format": "alphaengine.project", "version": 1, "name": "Plain"})"))
              .chunks.empty());
    CHECK(rejection(directory,
                    R"({"format": "alphaengine.project", "version": 1, "name": "Bad",
                        "chunks": [{"name": "base"}]})")
              .find("name") != std::string::npos);
}

TEST_CASE("project: content_version names the content's version, and one that cannot stand in a file name refuses it")
{
    tests::temporary_directory directory;
    CHECK(read_valid(directory.write_file("project.json", R"({
        "format": "alphaengine.project", "version": 1, "name": "Versioned", "content_version": "1.2.0-rc_1"})"))
              .content_version == "1.2.0-rc_1");
    CHECK(read_valid(directory.write_file("plain.project.json",
                                          R"({"format": "alphaengine.project", "version": 1, "name": "Plain"})"))
              .content_version.empty());
    for (const char* bad : {R"("1/2")", R"("")", R"(3)", R"("a b")"})
    {
        CAPTURE(bad);
        const std::string text =
            std::string{R"({"format": "alphaengine.project", "version": 1, "name": "Bad", "content_version": )"} + bad +
            "}";
        CHECK(rejection(directory, text.c_str()).find("content_version") != std::string::npos);
    }
}
