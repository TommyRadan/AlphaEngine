// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/cook.hpp>
#include <assets/string_table.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    std::span<const std::byte> as_bytes(std::string_view text)
    {
        return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
    }

    constexpr std::string_view german = R"({
        "format": "alphaengine.strings",
        "version": 1,
        "locale": "de_DE",
        "strings": {
            "menu": { "start": "Spiel starten", "quit": "Beenden" },
            "greeting": "Gr\u00fc\u00df Gott"
        }
    })";
} // namespace

TEST_CASE("string table: a locale is normalised, and one that is no language tag is refused")
{
    CHECK(assets::normalize_locale("en") == "en");
    CHECK(assets::normalize_locale("pt_BR") == "pt-br");
    CHECK(assets::normalize_locale("zh-Hant-TW") == "zh-hant-tw");
    CHECK(assets::normalize_locale("es-419") == "es-419");
    CHECK(assets::normalize_locale("").empty());
    CHECK(assets::normalize_locale("e").empty());
    CHECK(assets::normalize_locale("en-").empty());
    CHECK(assets::normalize_locale("1en").empty());
    CHECK(assets::normalize_locale("en us").empty());
    CHECK(assets::parent_locale("pt-br") == "pt");
    CHECK(assets::parent_locale("zh-hant-tw") == "zh-hant");
    CHECK(assets::parent_locale("en").empty());
}

TEST_CASE("string table: a source table flattens its nested keys under its normalised locale")
{
    std::string error;
    const std::optional<assets::string_table> table = assets::parse_string_table(german, error);
    REQUIRE_MESSAGE(table.has_value(), error);
    CHECK(table->locale == "de-de");
    CHECK(table->strings.size() == 3);
    CHECK(table->strings.at("menu.start") == "Spiel starten");
    CHECK(table->strings.at("menu.quit") == "Beenden");
    CHECK(table->strings.at("greeting") == "Gr\xC3\xBC\xC3\x9F Gott");
}

TEST_CASE("string table: a source that is not a valid table is refused with the reason")
{
    const auto refused = [](std::string_view text)
    {
        std::string error;
        const bool parsed = assets::parse_string_table(text, error).has_value();
        CHECK_FALSE(error.empty());
        return !parsed;
    };
    CHECK(refused("not json"));
    CHECK(refused(R"({"format": "alphaengine.scene", "version": 1, "locale": "en", "strings": {}})"));
    CHECK(refused(R"({"format": "alphaengine.strings", "version": 2, "locale": "en", "strings": {}})"));
    CHECK(refused(R"({"format": "alphaengine.strings", "version": 1, "locale": "?", "strings": {}})"));
    CHECK(refused(R"({"format": "alphaengine.strings", "version": 1, "locale": "en", "strings": []})"));
    CHECK(refused(R"({"format": "alphaengine.strings", "version": 1, "locale": "en", "strings": {"a": 1}})"));
    CHECK(refused(R"({"format": "alphaengine.strings", "version": 1, "locale": "en", "strings": {"": "x"}})"));
    CHECK(refused(R"({"format": "alphaengine.strings", "version": 1, "locale": "en",
                      "strings": {"a": {"b": "x"}, "a.b": "y"}})"));
}

TEST_CASE("string table: the cooked form reads back as the table, and a cut one is refused")
{
    std::string error;
    const std::optional<assets::string_table> source = assets::parse_string_table(german, error);
    REQUIRE(source.has_value());
    const std::vector<std::byte> cooked = assets::write_cooked_string_table(*source);

    const std::optional<assets::string_table> read = assets::read_string_table(cooked, error);
    REQUIRE_MESSAGE(read.has_value(), error);
    CHECK(read->locale == source->locale);
    CHECK(read->strings == source->strings);

    // The source form reads through the same function.
    CHECK(assets::read_string_table(as_bytes(german), error).has_value());

    for (std::size_t length = 4; length < cooked.size(); ++length)
    {
        CAPTURE(length);
        error.clear();
        CHECK_FALSE(assets::read_string_table(std::span{cooked}.first(length), error).has_value());
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("cook: a string table cooks to its cooked form, which the asset manifest names")
{
    tests::temporary_directory source;
    source.write_file("content/localization/de.strings.json", std::string{german});

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        report = assets::cook_content(source.path() / "content", output.path());
    }
    CHECK(report.ok());
    CHECK(report.string_tables == 1);
    CHECK(report.copied == 0);

    assets::asset_database cooked{output.path(), false};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        cooked.scan();
    }
    const assets::asset_record* record = cooked.find("localization/de.strings.json");
    REQUIRE(record != nullptr);
    CHECK(record->importer == "strings");
    CHECK(record->cooked == "cooked/" + record->guid.to_string() + ".astr");
    CHECK_FALSE(std::filesystem::exists(output.path() / "localization/de.strings.json"));

    std::vector<std::byte> bytes;
    REQUIRE(core::os::read_file(output.path() / core::os::utf8_path(record->cooked), bytes));
    std::string error;
    const std::optional<assets::string_table> table = assets::read_string_table(bytes, error);
    REQUIRE_MESSAGE(table.has_value(), error);
    CHECK(table->locale == "de-de");
    CHECK(table->strings.at("greeting") == "Gr\xC3\xBC\xC3\x9F Gott");
}

TEST_CASE("cook: a string table that does not read is reported, and the rest still cook")
{
    tests::temporary_directory source;
    source.write_file("content/localization/broken.strings.json", R"({"format": "alphaengine.strings"})");
    source.write_file("content/localization/de.strings.json", std::string{german});

    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        report = assets::cook_content(source.path() / "content", output.path());
    }
    CHECK_FALSE(report.ok());
    CHECK(report.failed == std::vector<std::string>{"localization/broken.strings.json"});
    CHECK(report.string_tables == 1);
}
