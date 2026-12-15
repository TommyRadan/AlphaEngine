// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <core/os/os.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_instance.hpp>
#include <runtime/ui_reload.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace ui = rendering_engine::ui;

    // A menu whose "go" button the document's rules style, at the opacity and border width given.
    std::string menu_text(const std::filesystem::path& theme,
                          const char* opacity,
                          const char* go_classes,
                          const char* extra_widget = "")
    {
        return std::string{R"({"format": "alphaengine.ui", "version": 2, "stylesheets": [")"} +
               core::os::generic_path_to_utf8(theme) + R"("],
            "rules": ".button { opacity: )" +
               opacity + R"( } .big { border-width: 3px }",
            "widgets": [ { "name": "frame", "type": "group", "children": [
                { "name": "go", "type": "panel", "classes": )" +
               go_classes + R"( } ] })" + extra_widget + R"( ] })";
    }

    // Instantiates @p path's document under a node of @p scene, as a game reads it, so its source is the path.
    runtime::ui_instance instantiate(runtime::scene& scene, const std::filesystem::path& path)
    {
        std::string error;
        const std::optional<ui::document> doc = runtime::load_ui_document(core::os::path_to_utf8(path), error);
        REQUIRE_MESSAGE(doc.has_value(), error);
        runtime::node& holder = scene.create_node(core::string_id{"holder"});
        runtime::ui_instantiate_options options;
        options.source = core::os::path_to_utf8(path);
        return runtime::instantiate_ui(scene, &holder, *doc, options);
    }

    void restyle(runtime::scene& scene)
    {
        scene.each<runtime::ui_document_component>([](runtime::node& owner, runtime::ui_document_component& component)
                                                   { component.restyle(owner); });
    }
} // namespace

TEST_CASE("ui reload: reloading a changed document restyles a live instance without rebuilding its nodes")
{
    const tests::temporary_directory directory;
    const std::filesystem::path theme = directory.write_file("theme.uistyle", "panel { border-radius: 4px }");
    const std::filesystem::path path = directory.write_file("menu.ui.json", menu_text(theme, "1", R"(["button"])"));

    runtime::scene scene;
    scene.init();
    const runtime::ui_instance instance = instantiate(scene, path);
    runtime::node* go = instance.find("go");
    REQUIRE(go != nullptr);
    const runtime::node_handle handle = go->handle();
    // What the game set on the widget: a state and a class of its own.
    REQUIRE(instance.set_state("go", ui::widget_state::hover, true));
    REQUIRE(instance.add_class("go", "chosen"));
    restyle(scene);
    CHECK(instance.style("go")->opacity == doctest::Approx(1.0f));
    CHECK(instance.style("go")->border_radius == doctest::Approx(4.0f));

    // The document changes its rule and the button's classes, keeping its widgets.
    directory.write_file("menu.ui.json", menu_text(theme, "0.25", R"(["button", "big"])"));
    const runtime::ui_reload_report report = runtime::reload_ui_file(scene, core::os::path_to_utf8(path));
    CHECK(report.documents == 1);
    CHECK(report.refused == 0);
    restyle(scene);

    // Restyled in place: the same node, its state and the game's class kept, the new rule and class applied.
    CHECK(instance.find("go") == go);
    CHECK(handle.get() == go);
    CHECK(instance.style("go")->opacity == doctest::Approx(0.25f));
    CHECK(instance.style("go")->border_width == doctest::Approx(3.0f));
    CHECK(instance.style("go")->border_radius == doctest::Approx(4.0f));
    CHECK(instance.states("go") == ui::widget_state::hover);
    CHECK(instance.has_class("go", "chosen"));
    CHECK(instance.has_class("go", "big"));
    scene.quit();
}

TEST_CASE("ui reload: a document of widgets with parts reloads in place, the player's value kept")
{
    const tests::temporary_directory directory;
    const auto text = [](const char* opacity)
    {
        return std::string{R"({"format": "alphaengine.ui", "version": 2, "rules": "slider { opacity: )"} + opacity +
               R"( }", "widgets": [ { "name": "volume", "type": "slider", "size": [200, 20], "value": 0.25 } ] })";
    };
    const std::filesystem::path path = directory.write_file("volume.ui.json", text("1"));

    runtime::scene scene;
    scene.init();
    const runtime::ui_instance instance = instantiate(scene, path);
    runtime::node* volume = instance.find("volume");
    REQUIRE(volume != nullptr);
    runtime::ui_document_state& state = *instance.document;
    runtime::ui_document_state::widget_entry* entry = state.find("volume");
    REQUIRE(entry != nullptr);
    // The player moved it.
    REQUIRE(state.set_value(*entry, 0.75f));
    restyle(scene);

    directory.write_file("volume.ui.json", text("0.5"));
    const runtime::ui_reload_report report = runtime::reload_ui_file(scene, core::os::path_to_utf8(path));
    CHECK(report.documents == 1);
    CHECK(report.refused == 0);
    restyle(scene);
    CHECK(instance.find("volume") == volume);
    CHECK(instance.style("volume")->opacity == doctest::Approx(0.5f));
    CHECK(state.value(*state.find("volume")) == doctest::Approx(0.75f));
    scene.quit();
}

TEST_CASE(
    "ui reload: a list keeps its items and its rows in view, an open dropdown its options, a typed field its text")
{
    const tests::temporary_directory directory;
    const auto text = [](const char* opacity)
    {
        return std::string{R"({"format": "alphaengine.ui", "version": 2, "rules": "panel { opacity: )"} + opacity +
               R"( }", "widgets": [
            { "name": "list", "type": "list_view", "size": [200, 100],
              "children": [ { "name": "slot", "type": "panel", "size": [200, 20] } ] },
            { "name": "difficulty", "type": "dropdown", "position": [0, 120], "size": [160, 32], "value": 0,
              "children": [ { "name": "easy", "type": "label" }, { "name": "hard", "type": "label" } ] },
            { "name": "player", "type": "text_field", "position": [0, 160], "size": [200, 30] },
            { "name": "box", "type": "panel", "position": [0, 200], "size": [20, 20] } ] })";
    };
    const std::filesystem::path path = directory.write_file("menu.ui.json", text("1"));

    runtime::scene scene;
    scene.init();
    const runtime::ui_instance instance = instantiate(scene, path);
    runtime::ui_document_state& state = *instance.document;
    restyle(scene);
    // What the game and the player did: thirty items, scrolled down, the dropdown opened and a name typed.
    runtime::ui_document_state::widget_entry* list = state.find("list");
    REQUIRE(list != nullptr);
    state.set_items(*list, 30);
    state.scroll_to(*list, 75.0f);
    state.set_open(*state.find("difficulty"), true);
    REQUIRE(state.set_text(*state.find("player"), "Ada"));
    CHECK_FALSE(instance.has_class("player", "empty"));
    restyle(scene);
    const std::vector<int> rows = state.find("list")->rows;
    REQUIRE_FALSE(rows.empty());
    // A list places its rows through each row part's inline style (its top and whether it shows), which the file
    // does not hold.
    std::vector<std::vector<ui::declaration>> placed;
    for (std::size_t slot = 0; slot < rows.size(); ++slot)
    {
        const ui::widget* row = ui::find_widget(state.doc, ui::part_name("list", "row_" + std::to_string(slot)));
        REQUIRE(row != nullptr);
        REQUIRE_FALSE(row->inline_style.empty());
        placed.push_back(row->inline_style);
    }
    const std::vector<ui::declaration> options =
        ui::find_widget(state.doc, ui::part_name("difficulty", "options"))->inline_style;

    directory.write_file("menu.ui.json", text("0.5"));
    const runtime::ui_reload_report report = runtime::reload_ui_file(scene, core::os::path_to_utf8(path));
    CHECK(report.documents == 1);
    restyle(scene);
    CHECK(instance.style("box")->opacity == doctest::Approx(0.5f));

    CHECK(ui::find_widget(state.doc, "list")->items == std::optional<int>{30});
    CHECK(state.find("list")->scroll.offset == doctest::Approx(75.0f));
    CHECK(state.find("list")->rows == rows);
    for (std::size_t slot = 0; slot < rows.size(); ++slot)
    {
        CHECK(ui::find_widget(state.doc, ui::part_name("list", "row_" + std::to_string(slot)))->inline_style ==
              placed[slot]);
    }
    CHECK(state.find("difficulty")->open);
    CHECK(ui::find_widget(state.doc, ui::part_name("difficulty", "options"))->inline_style == options);
    CHECK(state.text(*state.find("player")) == "Ada");
    CHECK_FALSE(instance.has_class("player", "empty"));
    scene.quit();
}

TEST_CASE("ui reload: a changed stylesheet restyles the documents that cascade it")
{
    const tests::temporary_directory directory;
    const std::filesystem::path theme = directory.write_file("theme.uistyle", "panel { border-radius: 4px }");
    const std::filesystem::path path = directory.write_file("menu.ui.json", menu_text(theme, "1", R"(["button"])"));

    runtime::scene scene;
    scene.init();
    const runtime::ui_instance instance = instantiate(scene, path);
    restyle(scene);
    CHECK(instance.style("go")->border_radius == doctest::Approx(4.0f));

    directory.write_file("theme.uistyle", "panel { border-radius: 9px }");
    const std::string stylesheet = core::os::generic_path_to_utf8(theme);
    const runtime::ui_reload_report report = runtime::reload_ui_file(scene, stylesheet);
    CHECK(report.stylesheets == 1);
    restyle(scene);
    CHECK(instance.style("go")->border_radius == doctest::Approx(9.0f));

    // A stylesheet that does not read reloads nothing.
    directory.write_file("theme.uistyle", "panel { border-radius: }");
    CHECK(runtime::reload_ui_file(scene, stylesheet).applied() == 0);
    restyle(scene);
    CHECK(instance.style("go")->border_radius == doctest::Approx(9.0f));
    scene.quit();
}

TEST_CASE("ui reload: a document whose widgets changed is left as it is, to be instantiated again")
{
    const tests::temporary_directory directory;
    const std::filesystem::path theme = directory.write_file("theme.uistyle", "panel { border-radius: 4px }");
    const std::filesystem::path path = directory.write_file("menu.ui.json", menu_text(theme, "1", R"(["button"])"));

    runtime::scene scene;
    scene.init();
    const runtime::ui_instance instance = instantiate(scene, path);
    restyle(scene);
    runtime::node* go = instance.find("go");

    directory.write_file("menu.ui.json",
                         menu_text(theme, "0.25", R"(["button"])", R"(, { "name": "quit", "type": "panel" })"));
    const runtime::ui_reload_report report = runtime::reload_ui_file(scene, core::os::path_to_utf8(path));
    CHECK(report.documents == 0);
    CHECK(report.refused == 1);
    restyle(scene);
    CHECK(instance.find("go") == go);
    CHECK(instance.style("go")->opacity == doctest::Approx(1.0f));
    CHECK(instance.find("quit") == nullptr);

    // Another path reloads nothing of it.
    CHECK(runtime::reload_ui_file(scene, core::os::path_to_utf8(directory.path() / "other.ui.json")).applied() == 0);
    scene.quit();
}

TEST_CASE("ui reload: the watcher reloads a live document's file once it changes on disk")
{
    const tests::temporary_directory directory;
    const std::filesystem::path theme = directory.write_file("theme.uistyle", "panel { border-radius: 4px }");
    const std::filesystem::path path = directory.write_file("menu.ui.json", menu_text(theme, "1", R"(["button"])"));

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& level = scenes.load("level", runtime::load_mode::single);
    const runtime::ui_instance instance = instantiate(level, path);
    restyle(level);

    // The first poll notes the files; an unchanged file reloads nothing.
    runtime::ui_file_watcher watcher{directory.path()};
    CHECK(watcher.poll(scenes).applied() == 0);
    CHECK(watcher.poll(scenes).applied() == 0);

    directory.write_file("menu.ui.json", menu_text(theme, "0.5", R"(["button"])"));
    std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) + std::chrono::seconds{5});
    const runtime::ui_reload_report report = watcher.poll(scenes);
    CHECK(report.documents == 1);
    restyle(level);
    CHECK(instance.style("go")->opacity == doctest::Approx(0.5f));
    CHECK(watcher.poll(scenes).applied() == 0);
    scenes.quit();
}

TEST_CASE("ui reload: the watcher leaves a document instantiated since its last poll as code made it")
{
    const tests::temporary_directory directory;
    const std::filesystem::path theme = directory.write_file("theme.uistyle", "panel { border-radius: 4px }");
    const std::filesystem::path path = directory.write_file("menu.ui.json", menu_text(theme, "1", R"(["button"])"));

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& level = scenes.load("level", runtime::load_mode::single);
    runtime::ui_file_watcher watcher{directory.path()};
    {
        const runtime::ui_instance first = instantiate(level, path);
        CHECK(watcher.poll(scenes).applied() == 0);
        // The instance goes; the file is forgotten once no live document reads it.
        runtime::node* holder = level.find(core::string_id{"holder"});
        REQUIRE(holder != nullptr);
        level.destroy_node(*holder);
        level.apply_deferred();
    }
    CHECK(watcher.poll(scenes).applied() == 0);

    // The file changes while no instance reads it, then the game instantiates it again and sets a class of its own.
    directory.write_file("menu.ui.json", menu_text(theme, "0.5", R"(["button"])"));
    std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) + std::chrono::seconds{5});
    const runtime::ui_instance second = instantiate(level, path);
    REQUIRE(second.add_class("go", "chosen"));
    CHECK(watcher.poll(scenes).applied() == 0);
    CHECK(second.has_class("go", "chosen"));

    // A change after the watcher has seen it reloads it, the game's class kept.
    directory.write_file("menu.ui.json", menu_text(theme, "0.25", R"(["button"])"));
    std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) + std::chrono::seconds{10});
    CHECK(watcher.poll(scenes).documents == 1);
    CHECK(second.has_class("go", "chosen"));
    scenes.quit();
}
