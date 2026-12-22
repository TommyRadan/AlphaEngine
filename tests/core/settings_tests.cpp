// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <initializer_list>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/os/os.hpp>
#include <core/settings.hpp>
#include <core/settings_parse.hpp>
#include <core/settings_registry.hpp>
#include <core/settings_sources.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    enum class flavour
    {
        vanilla,
        chocolate,
        strawberry,
    };

    std::optional<flavour> parse_flavour(std::string_view text)
    {
        if (core::equals_ignoring_case(text, "vanilla"))
        {
            return flavour::vanilla;
        }
        if (core::equals_ignoring_case(text, "chocolate"))
        {
            return flavour::chocolate;
        }
        if (core::equals_ignoring_case(text, "strawberry"))
        {
            return flavour::strawberry;
        }
        return std::nullopt;
    }

    const char* flavour_name(flavour value)
    {
        switch (value)
        {
        case flavour::vanilla:
            return "vanilla";
        case flavour::chocolate:
            return "chocolate";
        case flavour::strawberry:
            return "strawberry";
        }
        return "?";
    }

    // A module's own settings struct, as a module would define it, with one field of every kind.
    struct sample_settings
    {
        bool enabled{false};
        unsigned int count{2};
        float scale{1.0f};
        std::string label{"default"};
        flavour taste{flavour::vanilla};
        bool strict{false};
    };

    // Registers sample_settings the way a module's register_settings does, under the section "sample".
    void register_sample(core::settings_registry& registry, sample_settings& out)
    {
        core::typed_section<sample_settings> section = core::add_typed_section(registry, "sample", out);
        section.add_flag("enabled", &sample_settings::enabled)
            .with_env("ALPHAENGINE_TEST_ENABLED")
            .with_cli("--test-enabled");
        section.add_count("count", &sample_settings::count, 1, 8)
            .with_env("ALPHAENGINE_TEST_COUNT")
            .with_cli("--test-count");
        section.add_number("scale", &sample_settings::scale, 0.25f, 4.0f)
            .with_env("ALPHAENGINE_TEST_SCALE")
            .with_cli("--test-scale");
        section.add_text("label", &sample_settings::label).with_env("ALPHAENGINE_TEST_LABEL").with_cli("--test-label");
        section
            .add_choice(
                "taste",
                [](std::string_view text) { return parse_flavour(text).has_value(); },
                [](sample_settings& s, std::string_view text) { s.taste = *parse_flavour(text); },
                [](const sample_settings& s) { return std::string{flavour_name(s.taste)}; },
                "one of vanilla|chocolate|strawberry")
            .with_env("ALPHAENGINE_TEST_TASTE")
            .with_choice_flags(
                {{"--vanilla", "vanilla"}, {"--chocolate", "chocolate"}, {"--strawberry", "strawberry"}});
        section.add_flag("strict", &sample_settings::strict)
            .with_cli("--test-strict", core::settings_cli_style::presence);
    }

    // Raises the log level to warnings for its lifetime and collects the warnings logged meanwhile, so a test
    // can check what a rejected value reported.
    struct warning_capture
    {
        warning_capture()
        {
            core::logging::clear_recent_messages();
        }

        /** @brief Whether a warning logged since construction contains every one of @p parts. */
        bool logged(std::initializer_list<std::string_view> parts) const
        {
            for (const core::logging::record& message : core::logging::recent_messages())
            {
                if (message.level != core::logging::verbosity::warn)
                {
                    continue;
                }
                bool all = true;
                for (const std::string_view part : parts)
                {
                    all = all && message.text.find(part) != std::string::npos;
                }
                if (all)
                {
                    return true;
                }
            }
            return false;
        }

    private:
        tests::scoped_log_level m_level{core::logging::verbosity::warn};
    };

    core::settings_command_line_result parse(const core::settings_registry& registry,
                                             const std::vector<const char*>& args)
    {
        return registry.parse_command_line(args);
    }

} // namespace

TEST_CASE("settings parse: booleans, unsigned integers and numbers")
{
    CHECK(core::parse_bool("true") == true);
    CHECK(core::parse_bool(" YES ") == true);
    CHECK(core::parse_bool("On") == true);
    CHECK(core::parse_bool("1") == true);
    CHECK(core::parse_bool("false") == false);
    CHECK(core::parse_bool("no") == false);
    CHECK(core::parse_bool("OFF") == false);
    CHECK(core::parse_bool("0") == false);
    CHECK_FALSE(core::parse_bool("maybe").has_value());
    CHECK_FALSE(core::parse_bool("").has_value());

    CHECK(core::parse_unsigned("5", 1, 8) == 5u);
    CHECK(core::parse_unsigned(" 8 ", 1, 8) == 8u);
    CHECK_FALSE(core::parse_unsigned("0", 1, 8).has_value());
    CHECK_FALSE(core::parse_unsigned("9", 1, 8).has_value());
    CHECK_FALSE(core::parse_unsigned("-3", 0, 8).has_value());
    CHECK_FALSE(core::parse_unsigned("+3", 0, 8).has_value());
    CHECK_FALSE(core::parse_unsigned("3x", 0, 8).has_value());
    CHECK_FALSE(core::parse_unsigned("99999999999999999999", 0, 4000000000u).has_value());

    CHECK(core::parse_float("0.5", 0.0f, 1.0f) == 0.5f);
    CHECK(core::parse_float(" 2.25\t", 0.0f, 4.0f) == 2.25f);
    CHECK(core::parse_float("-1", -2.0f, 0.0f) == -1.0f);
    CHECK(core::parse_float("1e-1", 0.0f, 1.0f) == doctest::Approx(0.1f));
    CHECK_FALSE(core::parse_float("0,5", 0.0f, 1.0f).has_value());
    CHECK_FALSE(core::parse_float("0.5f", 0.0f, 1.0f).has_value());
    CHECK_FALSE(core::parse_float("2", 0.0f, 1.0f).has_value());
    CHECK_FALSE(core::parse_float("nan", 0.0f, 1.0f).has_value());
    CHECK_FALSE(core::parse_float("inf", 0.0f, 1.0e9f).has_value());
    CHECK_FALSE(core::parse_float("", 0.0f, 1.0f).has_value());
}

TEST_CASE("settings parse: numbers read the same under a decimal-comma locale")
{
    const tests::decimal_comma_locale comma;

    // The locale really is in effect for a stream that does not pin its own.
    std::istringstream naive{"0.5"};
    double naive_value = 0.0;
    naive >> naive_value;
    REQUIRE(naive_value != 0.5);

    CHECK(core::parse_float("0.5", 0.0f, 1.0f) == 0.5f);
    CHECK(core::parse_float("1234.75", 0.0f, 2000.0f) == 1234.75f);
    CHECK_FALSE(core::parse_float("0,5", 0.0f, 1.0f).has_value());
    CHECK_FALSE(core::parse_float("1.234,75", 0.0f, 2000.0f).has_value());

    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);
    CHECK(registry.apply_json(R"({"sample": {"scale": 2.5}})"));
    CHECK(values.scale == 2.5f);

    std::map<std::string, std::string> environment{{"ALPHAENGINE_TEST_SCALE", "0.75"}};
    registry.apply_environment(
        [&](const char* name) -> const char*
        {
            const auto it = environment.find(name);
            return it != environment.end() ? it->second.c_str() : nullptr;
        });
    CHECK(values.scale == 0.75f);

    const auto options = parse(registry, {"--test-scale=1.5"});
    registry.apply_command_line(options);
    CHECK(values.scale == 1.5f);
}

TEST_CASE("settings registry: settings.json applies the keys it holds and skips what it cannot use")
{
    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);

    SUBCASE("valid values of every kind")
    {
        CHECK(registry.apply_json(R"({"sample": {"enabled": true, "count": 5, "scale": 0.5,
                                                 "label": "  spaced  ", "taste": "Chocolate"}})"));
        CHECK(values.enabled);
        CHECK(values.count == 5);
        CHECK(values.scale == 0.5f);
        CHECK(values.label == "  spaced  ");
        CHECK(values.taste == flavour::chocolate);
        // A key that is absent keeps its value.
        CHECK_FALSE(values.strict);
    }

    SUBCASE("a value outside its field's range is rejected, not clamped, and the earlier value kept")
    {
        const warning_capture warnings;
        CHECK(registry.apply_json(R"({"sample": {"count": 0, "scale": 9.0}})"));
        CHECK(values.count == 2);
        CHECK(values.scale == 1.0f);
        CHECK(warnings.logged({"sample.count=0", "outside [1, 8]", "keeping 2"}));
        CHECK(warnings.logged({"sample.scale=9", "outside [0.25, 4]", "keeping 1"}));
        CHECK(registry.apply_json(R"({"sample": {"count": 9, "scale": 0.1}})"));
        CHECK(values.count == 2);
        CHECK(values.scale == 1.0f);
        // The bounds themselves are inside the range.
        CHECK(registry.apply_json(R"({"sample": {"count": 8, "scale": 0.25}})"));
        CHECK(values.count == 8);
        CHECK(values.scale == 0.25f);
    }

    SUBCASE("values of the wrong type, unknown keys and unknown sections are skipped")
    {
        CHECK(registry.apply_json(R"({"sample": {"enabled": "yes", "count": -1, "scale": "big", "label": 3,
                                                 "taste": "mint", "unknown": 1},
                                      "other": {"count": 7},
                                      "loose": 4})"));
        CHECK_FALSE(values.enabled);
        CHECK(values.count == 2);
        CHECK(values.scale == 1.0f);
        CHECK(values.label == "default");
        CHECK(values.taste == flavour::vanilla);
    }

    SUBCASE("a document that is not a JSON object is refused as a whole")
    {
        CHECK_FALSE(registry.apply_json("{ not json"));
        CHECK_FALSE(registry.apply_json("[1, 2, 3]"));
        CHECK_FALSE(registry.apply_json(""));
        CHECK(values.count == 2);
    }
}

TEST_CASE("settings registry: the resolved document holds every field's current value and reads back the same")
{
    sample_settings values;
    values.enabled = true;
    values.count = 6;
    values.scale = 0.5f;
    values.label = "crash";
    values.taste = flavour::strawberry;
    core::settings_registry registry;
    register_sample(registry, values);

    const nlohmann::json document = registry.resolved_json();
    const nlohmann::json& sample = document.at("sample");
    CHECK(sample.at("enabled") == true);
    CHECK(sample.at("count") == 6);
    CHECK(sample.at("scale") == 0.5);
    CHECK(sample.at("label") == "crash");
    CHECK(sample.at("taste") == "strawberry");
    CHECK(sample.at("strict") == false);

    sample_settings copy;
    core::settings_registry other;
    register_sample(other, copy);
    CHECK(other.apply_json(document.dump()));
    CHECK(copy.enabled);
    CHECK(copy.count == 6);
    CHECK(copy.scale == 0.5f);
    CHECK(copy.label == "crash");
    CHECK(copy.taste == flavour::strawberry);
}

TEST_CASE("settings registry: a field is read and set by its dotted key, held to its type and range")
{
    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);

    CHECK(registry.value("sample.count") == nlohmann::json(2));
    CHECK(registry.value("sample.taste") == nlohmann::json("vanilla"));
    CHECK_FALSE(registry.value("sample.missing").has_value());
    CHECK_FALSE(registry.value("other.count").has_value());
    CHECK_FALSE(registry.value("count").has_value());

    CHECK(registry.set_value("sample.count", 5u));
    CHECK(values.count == 5);
    CHECK(registry.set_value("sample.scale", 2));
    CHECK(values.scale == 2.0f);
    CHECK(registry.set_value("sample.taste", "chocolate"));
    CHECK(values.taste == flavour::chocolate);
    CHECK(registry.value("sample.taste") == nlohmann::json("chocolate"));

    // Refused as a settings file's value is, keeping the field's value.
    {
        warning_capture warnings;
        CHECK_FALSE(registry.set_value("sample.count", 40u));
        CHECK_FALSE(registry.set_value("sample.enabled", "yes"));
        CHECK_FALSE(registry.set_value("sample.taste", "mint"));
    }
    CHECK(values.count == 5);
    CHECK_FALSE(values.enabled);
    CHECK(values.taste == flavour::chocolate);
    CHECK_FALSE(registry.set_value("sample.missing", true));
}

TEST_CASE("settings registry: environment variables are parsed, trimmed and validated")
{
    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);

    std::map<std::string, std::string> environment;
    const auto apply = [&]
    {
        registry.apply_environment(
            [&](const char* name) -> const char*
            {
                const auto it = environment.find(name);
                return it != environment.end() ? it->second.c_str() : nullptr;
            });
    };

    environment = {{"ALPHAENGINE_TEST_ENABLED", "on"},
                   {"ALPHAENGINE_TEST_COUNT", " 7 "},
                   {"ALPHAENGINE_TEST_SCALE", "3"},
                   {"ALPHAENGINE_TEST_LABEL", "  trimmed  "},
                   {"ALPHAENGINE_TEST_TASTE", "STRAWBERRY"}};
    apply();
    CHECK(values.enabled);
    CHECK(values.count == 7);
    CHECK(values.scale == 3.0f);
    CHECK(values.label == "trimmed");
    CHECK(values.taste == flavour::strawberry);

    // Out-of-range values are rejected, not clamped, and name the setting, the value and what is kept.
    {
        const warning_capture warnings;
        environment = {{"ALPHAENGINE_TEST_COUNT", "12"}, {"ALPHAENGINE_TEST_SCALE", " 0.1 "}};
        apply();
        CHECK(values.count == 7);
        CHECK(values.scale == 3.0f);
        CHECK(warnings.logged({"ALPHAENGINE_TEST_COUNT='12'", "sample.count", "outside [1, 8]", "keeping 7"}));
        CHECK(warnings.logged({"ALPHAENGINE_TEST_SCALE='0.1'", "sample.scale", "outside [0.25, 4]", "keeping 3"}));
    }

    // Unparsable, out-of-range and blank values leave every field as it was.
    environment = {{"ALPHAENGINE_TEST_ENABLED", "perhaps"},
                   {"ALPHAENGINE_TEST_COUNT", "12"},
                   {"ALPHAENGINE_TEST_SCALE", "0.1"},
                   {"ALPHAENGINE_TEST_LABEL", "   "},
                   {"ALPHAENGINE_TEST_TASTE", "mint"}};
    apply();
    CHECK(values.enabled);
    CHECK(values.count == 7);
    CHECK(values.scale == 3.0f);
    CHECK(values.label == "trimmed");
    CHECK(values.taste == flavour::strawberry);
}

TEST_CASE("settings registry: command-line parsing")
{
    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);

    SUBCASE("both value forms, choice flags and presence flags")
    {
        const auto options = parse(
            registry, {"--test-count", "4", "--test-scale=2", "--chocolate", "--test-strict", "--test-label", "x"});
        CHECK_FALSE(options.help_requested);
        registry.apply_command_line(options);
        CHECK(values.count == 4);
        CHECK(values.scale == 2.0f);
        CHECK(values.taste == flavour::chocolate);
        CHECK(values.strict);
        CHECK(values.label == "x");
    }

    SUBCASE("the last valid occurrence wins and an invalid one is skipped")
    {
        const auto options = parse(registry, {"--test-count=3", "--test-count=6", "--test-count=99", "--strawberry"});
        registry.apply_command_line(options);
        CHECK(values.count == 6);
        CHECK(values.taste == flavour::strawberry);
    }

    SUBCASE("an out-of-range value is rejected, not clamped, and the value from the earlier layers kept")
    {
        const warning_capture warnings;
        values.count = 5;
        values.scale = 2.0f;
        const auto options = parse(registry, {"--test-count", "9", "--test-scale=0.1"});
        registry.apply_command_line(options);
        CHECK(values.count == 5);
        CHECK(values.scale == 2.0f);
        CHECK(warnings.logged({"--test-count='9'", "sample.count", "outside [1, 8]", "ignoring it"}));
        CHECK(warnings.logged({"--test-scale='0.1'", "sample.scale", "outside [0.25, 4]", "ignoring it"}));
    }

    SUBCASE("unknown options, stray arguments and missing values are skipped")
    {
        const auto options =
            parse(registry, {"stray", "--unknown", "3", "--test-count", "--test-scale", "--test-strict=1", "--"});
        registry.apply_command_line(options);
        CHECK(values.count == 2);
        CHECK(values.scale == 1.0f);
        CHECK_FALSE(values.strict);
    }

    SUBCASE("parsing does not touch the settings until the result is applied")
    {
        const auto options = parse(registry, {"--test-count", "5"});
        CHECK(values.count == 2);
        registry.apply_command_line(options);
        CHECK(values.count == 5);
    }

    SUBCASE("the meta options are captured for the caller")
    {
        const auto options = parse(registry, {"--settings", "custom.json", "--log-level=warn", "-h"});
        CHECK(options.help_requested);
        REQUIRE(options.settings_path.has_value());
        CHECK(*options.settings_path == "custom.json");
        REQUIRE(options.log_level.has_value());
        CHECK(*options.log_level == "warn");
    }
}

TEST_CASE("load_settings: defaults, then settings.json, then the environment, then the command line")
{
    tests::temporary_directory directory;
    directory.write_file(
        "settings.json",
        R"({"sample": {"enabled": true, "count": 3, "scale": 2.0, "label": "file", "taste": "chocolate"}})");

    // The count comes from the file alone, the scale is overridden by the environment, and the label by the
    // environment and then by the command line. The taste and the strict flag show the command line alone.
    const tests::scoped_environment_variable scale{"ALPHAENGINE_TEST_SCALE", "3.0"};
    const tests::scoped_environment_variable label{"ALPHAENGINE_TEST_LABEL", "environment"};
    const tests::scoped_environment_variable count{"ALPHAENGINE_TEST_COUNT", std::nullopt};
    const tests::scoped_environment_variable enabled{"ALPHAENGINE_TEST_ENABLED", std::nullopt};
    const tests::scoped_environment_variable taste{"ALPHAENGINE_TEST_TASTE", std::nullopt};

    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);

    const char* argv[] = {"alpha_tests", "--test-label", "command line", "--strawberry", nullptr};
    bool asked_for_directory = false;
    const core::settings_load_result result = core::load_settings(registry,
                                                                  4,
                                                                  const_cast<char* const*>(argv),
                                                                  [&]
                                                                  {
                                                                      asked_for_directory = true;
                                                                      return directory.path();
                                                                  });

    CHECK_FALSE(result.help_requested);
    CHECK(asked_for_directory);
    CHECK(values.enabled);
    CHECK(values.count == 3);
    CHECK(values.scale == 3.0f);
    CHECK(values.label == "command line");
    CHECK(values.taste == flavour::strawberry);
    CHECK_FALSE(values.strict);
}

TEST_CASE("load_settings: the record keeps each layer's value of a field and the layer that gave the effective one")
{
    tests::temporary_directory directory;
    // The flag's value is of the wrong type, so the file gives it nothing.
    directory.write_file("settings.json", R"({"sample": {"label": "file", "enabled": "yes", "scale": 2.0}})");
    const tests::scoped_environment_variable label{"ALPHAENGINE_TEST_LABEL", "environment"};
    const tests::scoped_environment_variable taste{"ALPHAENGINE_TEST_TASTE", "chocolate"};
    const tests::scoped_environment_variable scale{"ALPHAENGINE_TEST_SCALE", std::nullopt};
    const tests::scoped_environment_variable count{"ALPHAENGINE_TEST_COUNT", std::nullopt};
    const tests::scoped_environment_variable enabled{"ALPHAENGINE_TEST_ENABLED", std::nullopt};

    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);

    // Two project documents: the later one's value is the project's.
    const std::vector<std::string> project{R"({"sample": {"label": "project", "count": 5}})",
                                           R"({"sample": {"count": 6}})"};
    const char* argv[] = {"alpha_tests", "--test-label", "command line", "--test-strict", nullptr};
    const core::settings_load_result result =
        core::load_settings(registry, 4, const_cast<char* const*>(argv), [&] { return directory.path(); }, project);
    const core::settings_sources& sources = result.sources;

    REQUIRE(sources.values().size() == 6);
    CHECK(sources.values()[0].key == "enabled");
    CHECK(sources.values()[5].key == "strict");

    const core::settings_value_source* label_source = sources.find("sample", "label");
    REQUIRE(label_source != nullptr);
    CHECK(label_source->layer == core::settings_layer::command_line);
    CHECK(label_source->value == "command line");
    REQUIRE(label_source->layers.size() == 5);
    const core::settings_layer label_order[] = {core::settings_layer::compiled_default,
                                                core::settings_layer::project,
                                                core::settings_layer::settings_file,
                                                core::settings_layer::environment,
                                                core::settings_layer::command_line};
    const char* const label_values[] = {"default", "project", "file", "environment", "command line"};
    for (std::size_t i = 0; i < label_source->layers.size(); ++i)
    {
        CHECK(label_source->layers[i].layer == label_order[i]);
        CHECK(label_source->layers[i].value == label_values[i]);
    }
    REQUIRE(label_source->value_from(core::settings_layer::settings_file) != nullptr);
    CHECK(*label_source->value_from(core::settings_layer::settings_file) == "file");

    const core::settings_value_source* count_source = sources.find("sample", "count");
    REQUIRE(count_source != nullptr);
    CHECK(count_source->layer == core::settings_layer::project);
    CHECK(count_source->value == 6);
    REQUIRE(count_source->layers.size() == 2);
    CHECK(count_source->layers[0].value == 2);
    CHECK(count_source->layers[1].value == 6);
    CHECK(count_source->value_from(core::settings_layer::environment) == nullptr);

    const core::settings_value_source* scale_source = sources.find("sample", "scale");
    REQUIRE(scale_source != nullptr);
    CHECK(scale_source->layer == core::settings_layer::settings_file);
    CHECK(scale_source->value == 2.0f);

    const core::settings_value_source* taste_source = sources.find("sample", "taste");
    REQUIRE(taste_source != nullptr);
    CHECK(taste_source->layer == core::settings_layer::environment);
    CHECK(taste_source->value == "chocolate");

    const core::settings_value_source* strict_source = sources.find("sample", "strict");
    REQUIRE(strict_source != nullptr);
    CHECK(strict_source->layer == core::settings_layer::command_line);
    CHECK(strict_source->value == true);

    // A refused value gives the field nothing: it keeps its compiled default.
    const core::settings_value_source* enabled_source = sources.find("sample", "enabled");
    REQUIRE(enabled_source != nullptr);
    CHECK(enabled_source->layer == core::settings_layer::compiled_default);
    CHECK(enabled_source->value == false);
    CHECK(enabled_source->layers.size() == 1);
}

TEST_CASE("load_settings: --help leaves the record empty")
{
    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);
    const char* argv[] = {"alpha_tests", "--help", nullptr};
    const core::settings_load_result result =
        core::load_settings(registry, 2, const_cast<char* const*>(argv), [] { return std::filesystem::path{}; });
    CHECK(result.help_requested);
    CHECK(result.sources.values().empty());
}

TEST_CASE("settings_layer_name: names each layer as load_settings applies it")
{
    CHECK(std::string_view{core::settings_layer_name(core::settings_layer::compiled_default)} == "compiled default");
    CHECK(std::string_view{core::settings_layer_name(core::settings_layer::preset)} == "preset");
    CHECK(std::string_view{core::settings_layer_name(core::settings_layer::project)} == "project");
    CHECK(std::string_view{core::settings_layer_name(core::settings_layer::settings_file)} == "settings file");
    CHECK(std::string_view{core::settings_layer_name(core::settings_layer::environment)} == "environment");
    CHECK(std::string_view{core::settings_layer_name(core::settings_layer::command_line)} == "command line");
}

TEST_CASE("load_settings: --settings names the file to read instead of the preference directory's")
{
    tests::temporary_directory directory;
    directory.write_file("settings.json", R"({"sample": {"count": 3}})");
    const std::filesystem::path other = directory.write_file("other.json", R"({"sample": {"count": 6}})");
    const tests::scoped_environment_variable count{"ALPHAENGINE_TEST_COUNT", std::nullopt};

    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);

    const std::string other_text = core::os::path_to_utf8(other);
    const char* argv[] = {"alpha_tests", "--settings", other_text.c_str(), nullptr};
    bool asked_for_directory = false;
    core::load_settings(registry,
                        3,
                        const_cast<char* const*>(argv),
                        [&]
                        {
                            asked_for_directory = true;
                            return directory.path();
                        });
    CHECK_FALSE(asked_for_directory);
    CHECK(values.count == 6);
}

TEST_CASE("load_settings: the result names the settings file the user's layer comes from, read or not")
{
    tests::temporary_directory directory;
    const tests::scoped_environment_variable count{"ALPHAENGINE_TEST_COUNT", std::nullopt};
    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);
    const char* argv[] = {"alpha_tests", nullptr};
    const core::settings_load_result result =
        core::load_settings(registry, 1, const_cast<char* const*>(argv), [&] { return directory.path(); });
    CHECK(result.settings_file == directory.path() / "settings.json");
}

TEST_CASE("write_settings_section: one section's keys are written, the rest of the file kept")
{
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.path() / "prefs" / "settings.json";

    // A first write makes the file and its directory.
    REQUIRE(core::write_settings_section(file, "audio", nlohmann::json{{"music_volume", 0.5}}));
    nlohmann::json document = nlohmann::json::parse(tests::read_file(file));
    CHECK(document["audio"]["music_volume"] == 0.5);

    // Another section and other keys of the same section stay.
    const std::string kept = R"({"window": {"width": 800}, "audio": {"ui_volume": 0.25, "music_volume": 1}})";
    REQUIRE(core::os::write_file(file, kept.data(), kept.size()));
    REQUIRE(core::write_settings_section(file, "audio", nlohmann::json{{"music_volume", 0.75}}));
    document = nlohmann::json::parse(tests::read_file(file));
    CHECK(document["window"]["width"] == 800);
    CHECK(document["audio"]["ui_volume"] == 0.25);
    CHECK(document["audio"]["music_volume"] == 0.75);

    // A file that is not a JSON object is left alone.
    const std::string broken = "[1, 2";
    REQUIRE(core::os::write_file(file, broken.data(), broken.size()));
    std::string error;
    CHECK_FALSE(core::write_settings_section(file, "audio", nlohmann::json{{"music_volume", 1.0}}, &error));
    CHECK_FALSE(error.empty());
    CHECK(tests::read_file(file) == broken);
    CHECK_FALSE(core::write_settings_section({}, "audio", nlohmann::json::object()));

    // An empty file holds nothing to lose, and is written as a missing one is.
    REQUIRE(core::os::write_file(file, "\n", 1));
    REQUIRE(core::write_settings_section(file, "audio", nlohmann::json{{"music_volume", 0.5}}));
    document = nlohmann::json::parse(tests::read_file(file));
    CHECK(document["audio"]["music_volume"] == 0.5);
}

TEST_CASE("load_settings: a missing or malformed settings file leaves the defaults")
{
    tests::temporary_directory directory;
    const tests::scoped_environment_variable count{"ALPHAENGINE_TEST_COUNT", std::nullopt};
    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);
    const char* argv[] = {"alpha_tests", nullptr};

    core::load_settings(registry, 1, const_cast<char* const*>(argv), [&] { return directory.path(); });
    CHECK(values.count == 2);

    directory.write_file("settings.json", "{ \"sample\": { \"count\": ");
    core::load_settings(registry, 1, const_cast<char* const*>(argv), [&] { return directory.path(); });
    CHECK(values.count == 2);
}

TEST_CASE("load_settings: --help stops before any layer is applied")
{
    tests::temporary_directory directory;
    directory.write_file("settings.json", R"({"sample": {"count": 3}})");
    const tests::scoped_environment_variable count{"ALPHAENGINE_TEST_COUNT", "5"};

    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);
    const char* argv[] = {"alpha_tests", "--test-count", "7", "--help", nullptr};
    const core::settings_load_result result =
        core::load_settings(registry, 4, const_cast<char* const*>(argv), [&] { return directory.path(); });
    CHECK(result.help_requested);
    CHECK(values.count == 2);
}

TEST_CASE("load_settings: base layers apply in order, above the defaults and below settings.json")
{
    tests::temporary_directory directory;
    directory.write_file("settings.json", R"({"sample": {"label": "file"}})");
    const tests::scoped_environment_variable count{"ALPHAENGINE_TEST_COUNT", std::nullopt};
    const tests::scoped_environment_variable label{"ALPHAENGINE_TEST_LABEL", std::nullopt};
    const tests::scoped_environment_variable scale{"ALPHAENGINE_TEST_SCALE", std::nullopt};

    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);

    // The count comes from the second layer, which overrides the first; the label from the settings file, which
    // overrides both layers; the scale keeps its compiled default.
    const std::vector<std::string> layers = {R"({"sample": {"count": 4, "label": "first layer"}})",
                                             R"({"sample": {"count": 5, "label": "second layer"}})"};
    const char* argv[] = {"alpha_tests", nullptr};
    core::load_settings(registry, 1, const_cast<char* const*>(argv), [&] { return directory.path(); }, layers);
    CHECK(values.count == 5);
    CHECK(values.label == "file");
    CHECK(values.scale == 1.0f);
}

TEST_CASE("load_settings: the preset lies above the compiled defaults and under every other layer")
{
    tests::temporary_directory directory;
    directory.write_file("settings.json", R"({"sample": {"scale": 2}})");
    const tests::scoped_environment_variable count{"ALPHAENGINE_TEST_COUNT", std::nullopt};
    const tests::scoped_environment_variable label{"ALPHAENGINE_TEST_LABEL", std::nullopt};
    const tests::scoped_environment_variable scale{"ALPHAENGINE_TEST_SCALE", std::nullopt};
    const tests::scoped_environment_variable enabled{"ALPHAENGINE_TEST_ENABLED", std::nullopt};
    const tests::scoped_environment_variable taste{"ALPHAENGINE_TEST_TASTE", "chocolate"};

    sample_settings values;
    core::settings_registry registry;
    register_sample(registry, values);

    // The command line picks the preset, which names every field and one the registry does not hold.
    const std::vector<std::string> project = {R"({"sample": {"count": 6}})"};
    const char* argv[] = {"alpha_tests", "--test-label", "command line", nullptr};
    const core::settings_load_result result = core::load_settings(
        registry,
        3,
        const_cast<char* const*>(argv),
        [&] { return directory.path(); },
        project,
        [&]
        {
            CHECK(values.label == "command line");
            CHECK(values.count == 6);
            return std::string{R"({"sample": {"enabled": true, "count": 3, "scale": 0.5, "label": "preset",
                                              "taste": "strawberry", "missing": 1}})"};
        });
    CHECK(values.enabled);
    CHECK(values.count == 6);
    CHECK(values.scale == 2.0f);
    CHECK(values.label == "command line");
    CHECK(values.taste == flavour::chocolate);
    CHECK_FALSE(values.strict);

    const core::settings_value_source* enabled_source = result.sources.find("sample", "enabled");
    REQUIRE(enabled_source != nullptr);
    CHECK(enabled_source->layer == core::settings_layer::preset);
    CHECK(enabled_source->value == true);

    // The record keeps the preset's value under the layer that overrides it, in the layers' order.
    const core::settings_value_source* count_source = result.sources.find("sample", "count");
    REQUIRE(count_source != nullptr);
    CHECK(count_source->layer == core::settings_layer::project);
    CHECK(count_source->value == 6);
    REQUIRE(count_source->layers.size() == 3);
    CHECK(count_source->layers[0].layer == core::settings_layer::compiled_default);
    CHECK(count_source->layers[1].layer == core::settings_layer::preset);
    CHECK(count_source->layers[1].value == 3);
    CHECK(count_source->layers[2].layer == core::settings_layer::project);

    const core::settings_value_source* strict_source = result.sources.find("sample", "strict");
    REQUIRE(strict_source != nullptr);
    CHECK(strict_source->layer == core::settings_layer::compiled_default);
}
