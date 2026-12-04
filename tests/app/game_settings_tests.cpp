// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <app/game_settings.hpp>
#include <core/settings.hpp>
#include <core/settings_registry.hpp>
#include <runtime/engine_settings.hpp>
#include <tests/support/test_support.hpp>

// The settings sections of a game's own (app/game_settings.hpp), resolved
// as app::application::run resolves them: after the engine's sections, in
// one registry, through core::load_settings.

namespace
{
    // What a plugin's section backs.
    struct greeter_values
    {
        std::string message{"compiled"};
        unsigned int repeat{1};
        float volume{0.5f};
        bool loud{false};
    };

    // The engine's sections, registered into @p registry, and their names.
    std::vector<std::string> register_engine(core::settings_registry& registry, runtime::engine_settings& values)
    {
        runtime::register_engine_settings(registry, values);
        std::vector<std::string> names;
        for (const auto& section : registry.sections())
        {
            names.push_back(section->name);
        }
        return names;
    }

    // The greeter section of @p values, as a plugin adds it.
    void add_greeter(app::game_settings& settings, greeter_values& values)
    {
        app::settings_section& section = settings.add("greeter");
        section.add_text("message", values.message)
            .with_env("ALPHAENGINE_GREETER_MESSAGE")
            .with_cli("--greeter-message")
            .with_help("what the greeter says");
        section.add_count("repeat", values.repeat, 1, 10).with_env("ALPHAENGINE_GREETER_REPEAT");
        section.add_number("volume", values.volume, 0.0f, 1.0f);
        section.add_flag("loud", values.loud).with_cli("--greeter-loud");
    }

    // Resolves @p registry with @p project as the project's settings layer,
    // the settings file in @p directory and @p arguments on the command line.
    core::settings_load_result resolve(const core::settings_registry& registry,
                                       const tests::temporary_directory& directory,
                                       const std::string& project,
                                       std::vector<const char*> arguments)
    {
        arguments.insert(arguments.begin(), "alpha_tests");
        arguments.push_back(nullptr);
        const std::vector<std::string> layers{project};
        return core::load_settings(
            registry,
            static_cast<int>(arguments.size() - 1),
            const_cast<char* const*>(arguments.data()),
            [&directory] { return directory.path(); },
            layers);
    }
} // namespace

TEST_CASE("game settings: a game's section resolves through every layer, each overriding the one before")
{
    const tests::temporary_directory directory;
    const tests::scoped_environment_variable message_variable{"ALPHAENGINE_GREETER_MESSAGE", std::nullopt};
    const tests::scoped_environment_variable repeat_variable{"ALPHAENGINE_GREETER_REPEAT", std::nullopt};
    const std::string project = R"({"greeter": {"message": "project", "repeat": 2, "volume": 0.25}})";

    runtime::engine_settings engine_values;
    greeter_values values;
    core::settings_registry registry;
    app::game_settings settings{register_engine(registry, engine_values)};
    add_greeter(settings, values);
    settings.seal();
    REQUIRE(settings.register_with(registry));

    SUBCASE("the compiled default, with nothing set")
    {
        resolve(registry, directory, "{}", {});
        CHECK(values.message == "compiled");
        CHECK(values.repeat == 1);
        CHECK_FALSE(values.loud);
    }
    SUBCASE("the project's settings over the default")
    {
        resolve(registry, directory, project, {});
        CHECK(values.message == "project");
        CHECK(values.repeat == 2);
        CHECK(values.volume == 0.25f);
    }
    SUBCASE("settings.json over the project's settings")
    {
        directory.write_file("settings.json", R"({"greeter": {"message": "file", "repeat": 3}})");
        resolve(registry, directory, project, {});
        CHECK(values.message == "file");
        CHECK(values.repeat == 3);
        CHECK(values.volume == 0.25f);
    }
    SUBCASE("the environment over settings.json")
    {
        directory.write_file("settings.json", R"({"greeter": {"message": "file", "repeat": 3}})");
        const tests::scoped_environment_variable message{"ALPHAENGINE_GREETER_MESSAGE", "environment"};
        const tests::scoped_environment_variable repeat{"ALPHAENGINE_GREETER_REPEAT", "4"};
        resolve(registry, directory, project, {});
        CHECK(values.message == "environment");
        CHECK(values.repeat == 4);
    }
    SUBCASE("the command line over the environment")
    {
        directory.write_file("settings.json", R"({"greeter": {"message": "file"}})");
        const tests::scoped_environment_variable message{"ALPHAENGINE_GREETER_MESSAGE", "environment"};
        resolve(registry, directory, project, {"--greeter-message", "command line", "--greeter-loud"});
        CHECK(values.message == "command line");
        CHECK(values.loud);
    }
    SUBCASE("a value out of its range is skipped, keeping the layer before")
    {
        directory.write_file("settings.json", R"({"greeter": {"repeat": 11, "volume": 2.0}})");
        resolve(registry, directory, project, {});
        CHECK(values.repeat == 2);
        CHECK(values.volume == 0.25f);
    }
}

TEST_CASE("game settings: the record names the layer and the value each setting came from, engine's and game's alike")
{
    const tests::temporary_directory directory;
    const tests::scoped_environment_variable message{"ALPHAENGINE_GREETER_MESSAGE", "environment"};
    const tests::scoped_environment_variable repeat{"ALPHAENGINE_GREETER_REPEAT", std::nullopt};
    const tests::scoped_environment_variable width{"ALPHAENGINE_WIDTH", std::nullopt};
    const tests::scoped_environment_variable height{"ALPHAENGINE_HEIGHT", std::nullopt};
    directory.write_file("settings.json", R"({"greeter": {"volume": 0.75}})");

    runtime::engine_settings engine_values;
    greeter_values values;
    core::settings_registry registry;
    app::game_settings settings{register_engine(registry, engine_values)};
    add_greeter(settings, values);
    settings.seal();
    REQUIRE(settings.register_with(registry));
    const unsigned int default_height = engine_values.window.height;

    const core::settings_load_result result =
        resolve(registry, directory, R"({"greeter": {"repeat": 2}})", {"--width", "640"});
    const core::settings_sources& sources = result.sources;

    // One record per registered field, the engine's sections first.
    std::size_t field_count = 0;
    for (const auto& section : registry.sections())
    {
        field_count += section->fields.size();
    }
    CHECK(sources.values().size() == field_count);
    REQUIRE_FALSE(sources.values().empty());
    CHECK(sources.values().front().section == registry.sections().front()->name);

    const core::settings_value_source* from_project = sources.find("greeter", "repeat");
    REQUIRE(from_project != nullptr);
    CHECK(from_project->layer == core::settings_layer::project);
    CHECK(from_project->value == 2);

    const core::settings_value_source* from_file = sources.find("greeter", "volume");
    REQUIRE(from_file != nullptr);
    CHECK(from_file->layer == core::settings_layer::settings_file);
    CHECK(from_file->value == 0.75f);

    const core::settings_value_source* from_environment = sources.find("greeter", "message");
    REQUIRE(from_environment != nullptr);
    CHECK(from_environment->layer == core::settings_layer::environment);
    CHECK(from_environment->value == "environment");

    const core::settings_value_source* from_command_line = sources.find("window", "width");
    REQUIRE(from_command_line != nullptr);
    CHECK(from_command_line->layer == core::settings_layer::command_line);
    CHECK(from_command_line->value == 640);

    const core::settings_value_source* untouched = sources.find("window", "height");
    REQUIRE(untouched != nullptr);
    CHECK(untouched->layer == core::settings_layer::compiled_default);
    CHECK(untouched->value == default_height);
    REQUIRE(untouched->layers.size() == 1);
    CHECK(untouched->layers.front().layer == core::settings_layer::compiled_default);

    const core::settings_value_source* game_default = sources.find("greeter", "loud");
    REQUIRE(game_default != nullptr);
    CHECK(game_default->layer == core::settings_layer::compiled_default);
    CHECK(game_default->value == false);

    CHECK(sources.find("greeter", "missing") == nullptr);
    CHECK(sources.find("missing", "width") == nullptr);
}

TEST_CASE("game settings: a section shows its flags in --help, laid out as the engine's")
{
    greeter_values values;
    app::game_settings settings{{}};
    add_greeter(settings, values);
    const std::string help = settings.help_lines();
    // A flag too long for the description's column puts the description on the next line, as the engine's do.
    CHECK(help.find("  --greeter-message <value>\n" + std::string(27, ' ') + "what the greeter says\n") !=
          std::string::npos);
    CHECK(help.find("  --greeter-loud\n") != std::string::npos);
    CHECK(help.find("repeat") == std::string::npos);
}

TEST_CASE("game settings: a section with the name of the engine's or of one added already is refused")
{
    runtime::engine_settings engine_values;
    core::settings_registry registry;
    app::game_settings settings{register_engine(registry, engine_values)};

    bool value = false;
    settings.add("window").add_flag("borderless_twice", value);
    settings.add("greeter");
    settings.add("greeter");
    CHECK_FALSE(settings.register_with(registry));
    REQUIRE(settings.errors().size() == 2);
    CHECK(settings.errors()[0].find("the engine's section window") != std::string::npos);
    CHECK(settings.errors()[1].find("greeter is added twice") != std::string::npos);
    // The refused sections are not registered; the first greeter is.
    std::size_t windows = 0;
    std::size_t greeters = 0;
    for (const auto& section : registry.sections())
    {
        windows += section->name == "window" ? 1 : 0;
        greeters += section->name == "greeter" ? 1 : 0;
    }
    CHECK(windows == 1);
    CHECK(greeters == 1);
}

TEST_CASE("game settings: a field with an engine field's flag or environment variable is refused, naming both")
{
    runtime::engine_settings engine_values;
    core::settings_registry registry;
    app::game_settings settings{register_engine(registry, engine_values)};

    unsigned int width = 0;
    std::string text;
    app::settings_section& section = settings.add("greeter");
    section.add_count("width", width, 0, 100).with_cli("--width");
    section.add_text("bad_flag", text).with_cli("-x");
    CHECK_FALSE(settings.register_with(registry));
    REQUIRE(settings.errors().size() == 2);
    CHECK(settings.errors()[0].find("'-x'") != std::string::npos);
    CHECK(settings.errors()[1].find("greeter.width has the flag --width of window.") != std::string::npos);
    for (const auto& registered : registry.sections())
    {
        CHECK(registered->name != "greeter");
    }
}

TEST_CASE("game settings: a section added once the settings are resolved throws")
{
    app::game_settings settings{{}};
    settings.add("before");
    settings.seal();
    CHECK_THROWS_AS(settings.add("after"), std::logic_error);
}
