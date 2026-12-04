// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/cook.hpp>
#include <assets/string_table.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/subscription.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/label.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/localization.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    assets::string_table table(std::string locale, std::map<std::string, std::string> strings)
    {
        return assets::string_table{std::move(locale), std::move(strings)};
    }

    // English, German and Brazilian Portuguese, the last holding only what differs from Portuguese.
    runtime::localization sample()
    {
        runtime::localization strings;
        strings.add_table(table("en", {{"menu.start", "Start"}, {"menu.quit", "Quit"}, {"credits", "Credits"}}));
        strings.add_table(table("de", {{"menu.start", "Spiel starten"}, {"menu.quit", "Beenden"}}));
        strings.add_table(table("pt",
                                {{"menu.start",
                                  "Come\xC3\xA7"
                                  "ar"},
                                 {"menu.quit", "Sair"}}));
        strings.add_table(table("pt-br", {{"menu.quit", "Sair do jogo"}}));
        return strings;
    }

    // A label with no font: it draws nothing, but holds the text it is given.
    runtime::ui_element_component* add_label(runtime::scene& scene, const char* name, const std::string& key)
    {
        runtime::node& owner = scene.create_node(core::string_id{name});
        auto* component = owner.add_component(runtime::ui_element_component{
            std::make_unique<rendering_engine::ui::label>(nullptr, nullptr, 16.0f, "designer text")});
        REQUIRE(component != nullptr);
        component->set_text_key(key);
        return component;
    }

    std::string text_of(const runtime::ui_element_component& ui)
    {
        return ui.get_as<rendering_engine::ui::label>()->get_text();
    }
} // namespace

TEST_CASE("localization: a key's text is the current locale's")
{
    runtime::localization strings = sample();
    CHECK(strings.locale() == "en");
    CHECK(strings.text("menu.start") == "Start");
    REQUIRE(strings.set_locale("de"));
    CHECK(strings.locale() == "de");
    CHECK(strings.text("menu.start") == "Spiel starten");
    CHECK(strings.text("menu.quit") == "Beenden");
    CHECK(strings.locales() == std::vector<std::string>{"de", "en", "pt", "pt-br"});
    CHECK(strings.has("menu.start", "DE"));
    CHECK_FALSE(strings.has("credits", "de"));
}

TEST_CASE("localization: a key the locale lacks falls back to its parent locale, then to the default locale")
{
    runtime::localization strings = sample();
    REQUIRE(strings.set_locale("pt_BR"));
    CHECK(strings.locale() == "pt-br");
    CHECK(strings.text("menu.quit") == "Sair do jogo");
    CHECK(strings.text("menu.start") == "Come\xC3\xA7"
                                        "ar");
    CHECK(strings.text("credits") == "Credits");

    REQUIRE(strings.set_default_locale("de"));
    CHECK(strings.find("credits") == std::nullopt);
}

TEST_CASE("localization: a key no locale holds is answered with the key itself")
{
    runtime::localization strings = sample();
    REQUIRE(strings.set_locale("de"));
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    CHECK_FALSE(strings.find("menu.options").has_value());
    CHECK(strings.text("menu.options") == "menu.options");
    // Asked again, it is the same answer (and is not logged again).
    CHECK(strings.text("menu.options") == "menu.options");
}

TEST_CASE("localization: a locale with no table shows the default locale's text, and one that is no tag is refused")
{
    runtime::localization strings = sample();
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        CHECK(strings.set_locale("fr"));
        CHECK(strings.text("menu.start") == "Start");
        CHECK_FALSE(strings.set_locale("not a locale"));
        CHECK_FALSE(strings.set_default_locale(""));
    }
    CHECK(strings.locale() == "fr");
    CHECK(strings.default_locale() == "en");
    // An empty locale is the default one.
    CHECK(strings.set_locale(""));
    CHECK(strings.locale() == "en");
}

TEST_CASE("localization: a second table of a locale adds its keys and keeps the first one's text for a duplicate")
{
    runtime::localization strings = sample();
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    strings.add_table(table("en", {{"menu.start", "Begin"}, {"menu.options", "Options"}}));
    CHECK(strings.text("menu.start") == "Start");
    CHECK(strings.text("menu.options") == "Options");
}

TEST_CASE("localization: a change of locale is emitted on the event bus, once per change")
{
    core::event_bus events;
    runtime::localization strings = sample();
    strings.set_event_bus(&events);
    std::vector<runtime::locale_changed> seen;
    const core::subscription subscription = events.subscribe<runtime::locale_changed>(
        [&seen](const runtime::locale_changed& event) { seen.push_back(event); });

    const std::uint64_t revision = strings.revision();
    REQUIRE(strings.set_locale("de"));
    REQUIRE(strings.set_locale("de"));
    REQUIRE(strings.set_locale("en"));
    REQUIRE(seen.size() == 2);
    CHECK(seen[0].locale == "de");
    CHECK(seen[0].previous == "en");
    CHECK(seen[1].locale == "en");
    CHECK(seen[1].previous == "de");
    CHECK(strings.revision() != revision);
}

TEST_CASE("localization: the tables an asset database lists are read in their source and their cooked form")
{
    tests::temporary_directory source;
    source.write_file("content/localization/en.strings.json",
                      R"({"format": "alphaengine.strings", "version": 1, "locale": "en",
                          "strings": {"greeting": "Hello"}})");
    source.write_file("content/localization/de.strings.json",
                      R"({"format": "alphaengine.strings", "version": 1, "locale": "de",
                          "strings": {"greeting": "Hallo"}})");
    tests::temporary_directory output;
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    REQUIRE(assets::cook_content(source.path() / "content", output.path()).ok());

    // Each root is mounted as the VFS's content root while it is read, as the engine mounts its own.
    const auto read_from = [](const std::filesystem::path& root, bool writable)
    {
        REQUIRE(core::default_vfs().mount_count() == 0);
        core::default_vfs().mount_directory(root);
        assets::asset_database database{root, writable};
        database.scan();
        runtime::localization strings;
        const std::size_t added = strings.load(database);
        core::default_vfs().unmount_all();
        CHECK(added == 2);
        return strings;
    };

    runtime::localization loose = read_from(source.path() / "content", true);
    CHECK(loose.locales() == std::vector<std::string>{"de", "en"});
    REQUIRE(loose.set_locale("de"));
    CHECK(loose.text("greeting") == "Hallo");

    runtime::localization cooked = read_from(output.path(), false);
    CHECK(cooked.locales() == std::vector<std::string>{"de", "en"});
    CHECK(cooked.text("greeting") == "Hello");
    REQUIRE(cooked.set_locale("de"));
    CHECK(cooked.text("greeting") == "Hallo");
}

TEST_CASE("localization: a change of locale gives every keyed label of every scene its text, and leaves the rest")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& level = scenes.load(core::string_id{"level"}, runtime::load_mode::additive);

    runtime::localization strings = sample();
    strings.set_scenes(&scenes);
    runtime::ui_element_component* start = add_label(scenes.persistent_scene(), "start", "menu.start");
    runtime::ui_element_component* quit = add_label(level, "quit", "menu.quit");
    runtime::ui_element_component* fixed = add_label(level, "fixed", "");

    runtime::apply_text_key(*start, strings);
    CHECK(text_of(*start) == "Start");
    CHECK(text_of(*quit) == "designer text");

    runtime::apply_text_keys(scenes, strings);
    CHECK(text_of(*quit) == "Quit");
    CHECK(text_of(*fixed) == "designer text");

    REQUIRE(strings.set_locale("de"));
    CHECK(text_of(*start) == "Spiel starten");
    CHECK(text_of(*quit) == "Beenden");
    CHECK(text_of(*fixed) == "designer text");

    // A new default locale, or a new table, reaches the keyed labels too.
    REQUIRE(strings.set_locale("fr"));
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        REQUIRE(strings.set_default_locale("de"));
    }
    CHECK(text_of(*start) == "Spiel starten");
    strings.add_table(table("fr", {{"menu.start", "Commencer"}}));
    CHECK(text_of(*start) == "Commencer");
    CHECK(text_of(*quit) == "Beenden");

    // A label that stops following its key keeps the text it shows.
    quit->set_text_key({});
    REQUIRE(strings.set_locale("en"));
    CHECK(text_of(*quit) == "Beenden");
    CHECK(text_of(*start) == "Start");
    scenes.quit();
}

TEST_CASE("localization: a locale is held when a table holds it or any locale it falls back to")
{
    runtime::localization strings;
    strings.add_table(table("zh", {{"greeting", "Ni hao"}}));
    CHECK(strings.holds_locale("zh-Hant-TW"));
    CHECK(strings.holds_locale("ZH"));
    CHECK_FALSE(strings.holds_locale("ja"));
    CHECK_FALSE(strings.holds_locale("not a locale"));
    REQUIRE(strings.set_locale("zh-Hant-TW"));
    CHECK(strings.text("greeting") == "Ni hao");
}
