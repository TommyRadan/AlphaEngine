// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/label.hpp>
#include <rendering_engine/ui/stylesheet.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_accessibility.hpp>
#include <runtime/ui_instance.hpp>
#include <runtime/ui_screens.hpp>

namespace
{
    namespace ui = rendering_engine::ui;
    using runtime::accessibility_node;
    using runtime::accessibility_role;
    using runtime::accessibility_tree;

    ui::document parse(const char* text)
    {
        std::string error;
        std::optional<ui::document> doc = ui::parse_document(text, error);
        REQUIRE_MESSAGE(doc.has_value(), error);
        return std::move(*doc);
    }

    const char* const menu_document = R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "title", "type": "label", "text": "Settings", "position": [10, 10] },
        { "name": "play", "type": "button", "text": "Play", "tooltip": "Start a new game",
          "position": [10, 40], "size": [120, 40] },
        { "name": "sound", "type": "toggle", "text": "Sound", "value": 1, "position": [10, 90], "size": [150, 30] },
        { "name": "volume", "type": "slider", "min": 0, "max": 10, "step": 1, "value": 5,
          "accessible_name": "Volume", "accessible_description": "How loud the game plays",
          "tooltip": "Drag to set", "position": [10, 130], "size": [200, 20] },
        { "name": "loading", "type": "progress_bar", "value": 0.25, "accessible_name": "Loading",
          "position": [10, 160], "size": [200, 10] },
        { "name": "player", "type": "text_field", "text": "Ada", "placeholder": "Your name",
          "accessible_name": "Name", "position": [10, 180], "size": [200, 30] },
        { "name": "secret", "type": "text_field", "text": "hunter2", "password": true,
          "accessible_name": "Password", "position": [10, 220], "size": [200, 30] },
        { "name": "quality", "type": "dropdown", "value": 1, "accessible_name": "Quality",
          "position": [10, 260], "size": [160, 30],
          "children": [ { "name": "low", "type": "label", "text": "Low" },
                        { "name": "high", "type": "label", "text": "High" } ] },
        { "name": "box", "type": "panel", "position": [300, 10], "size": [200, 100],
          "children": [ { "name": "hint", "type": "label", "text_key": "menu.hint", "text": "hint",
                          "position": [10, 10] } ] },
        { "name": "logo", "type": "image", "position": [300, 200], "size": [64, 64] },
        { "name": "badge", "type": "image", "accessible_name": "Gold badge", "position": [400, 200],
          "size": [64, 64] },
        { "name": "pages", "type": "tab_view", "position": [600, 10], "size": [300, 300],
          "children": [
            { "name": "audio", "type": "group", "text": "Audio",
              "children": [ { "name": "mute", "type": "button", "text": "Mute", "position": [10, 50],
                              "size": [100, 30] } ] },
            { "name": "video", "type": "group", "text": "Video",
              "children": [ { "name": "vsync", "type": "toggle", "text": "VSync", "position": [10, 50],
                              "size": [100, 30] } ] } ] }
        ] })";

    // A document instantiated in a scene of no engine and styled, as a running engine's is before a frame.
    struct fixture
    {
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::ui_instance instance;

        explicit fixture(const char* text = menu_document)
        {
            scenes.init();
            runtime::scene& scene = scenes.persistent_scene();
            runtime::node& holder = scene.create_node(core::string_id{"menu"});
            instance = runtime::instantiate_ui(scene, &holder, parse(text));
            instance.document->restyle(nullptr, true);
        }

        ~fixture()
        {
            scenes.quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;

        accessibility_tree tree(std::uint64_t key = 7) const
        {
            instance.document->restyle(nullptr);
            return runtime::build_accessibility_tree(*instance.document,
                                                     key,
                                                     [](std::string_view text_key)
                                                     {
                                                         if (text_key == "menu.danger")
                                                         {
                                                             return std::string{"[color=#f00]Danger[/color]"};
                                                         }
                                                         return text_key == "menu.hint" ? std::string{"Pick a setting"}
                                                                                        : std::string{text_key};
                                                     });
        }
    };

    const accessibility_node& node_of(const accessibility_tree& tree, std::string_view widget)
    {
        const accessibility_node* found = tree.find_widget(widget);
        REQUIRE_MESSAGE(found != nullptr, std::string{widget});
        return *found;
    }

    std::vector<std::string> widgets_of(const accessibility_tree& tree, const std::vector<std::size_t>& indices)
    {
        std::vector<std::string> out;
        for (const std::size_t index : indices)
        {
            out.push_back(tree.nodes[index].widget);
        }
        return out;
    }
} // namespace

TEST_CASE("ui accessibility: a document's widgets are nodes of their roles, names, values and states")
{
    fixture test;
    const accessibility_tree tree = test.tree();

    CHECK(widgets_of(tree, tree.roots) ==
          std::vector<std::string>{
              "title", "play", "sound", "volume", "loading", "player", "secret", "quality", "hint", "badge", "pages"});

    const accessibility_node& title = node_of(tree, "title");
    CHECK(title.role == accessibility_role::text);
    CHECK(title.name == "Settings");

    const accessibility_node& play = node_of(tree, "play");
    CHECK(play.role == accessibility_role::button);
    CHECK(play.name == "Play");
    CHECK(play.description == "Start a new game");
    CHECK(play.focusable);
    // A button's text is its own drawing, no node of its own.
    CHECK(play.children.empty());
    CHECK(tree.find_widget("play/text") == nullptr);

    const accessibility_node& sound = node_of(tree, "sound");
    CHECK(sound.role == accessibility_role::checkbox);
    CHECK(sound.name == "Sound");
    CHECK(sound.checked);

    const accessibility_node& volume = node_of(tree, "volume");
    CHECK(volume.role == accessibility_role::slider);
    CHECK(volume.name == "Volume");
    CHECK(volume.description == "How loud the game plays");
    CHECK(volume.has_range);
    CHECK(volume.number == 5.0f);
    CHECK(volume.min == 0.0f);
    CHECK(volume.max == 10.0f);
    CHECK(volume.step == 1.0f);
    CHECK(volume.value == "5");
    CHECK(volume.bounds_min.x == 10.0f);
    CHECK(volume.bounds_max.x == 210.0f);

    const accessibility_node& loading = node_of(tree, "loading");
    CHECK(loading.role == accessibility_role::progress_bar);
    CHECK(loading.value == "0.25");
    CHECK_FALSE(loading.focusable);

    const accessibility_node& player = node_of(tree, "player");
    CHECK(player.role == accessibility_role::text_field);
    CHECK(player.value == "Ada");
    CHECK(player.description == "Your name");
    // A password's text is never told.
    CHECK(node_of(tree, "secret").value.empty());

    const accessibility_node& quality = node_of(tree, "quality");
    CHECK(quality.role == accessibility_role::combo_box);
    CHECK(quality.value == "High");
    CHECK_FALSE(quality.expanded);
    CHECK(quality.children.empty());

    // A panel that means nothing passes its children through, a label's text key reads in the locale shown, an
    // image without a name is left out and one with a name is an image.
    const accessibility_node& hint = node_of(tree, "hint");
    CHECK(hint.name == "Pick a setting");
    CHECK(hint.parent == accessibility_node::npos);
    CHECK(tree.find_widget("box") == nullptr);
    CHECK(tree.find_widget("logo") == nullptr);
    CHECK(node_of(tree, "badge").role == accessibility_role::image);
    CHECK(node_of(tree, "badge").name == "Gold badge");

    // A tab view lists its tabs, the one shown selected, and the page shown; the hidden page is left out.
    const accessibility_node& pages = node_of(tree, "pages");
    CHECK(pages.role == accessibility_role::tab_list);
    CHECK(widgets_of(tree, pages.children) == std::vector<std::string>{"pages/tab_0", "pages/tab_1", "mute"});
    CHECK(node_of(tree, "pages/tab_0").role == accessibility_role::tab);
    CHECK(node_of(tree, "pages/tab_0").name == "Audio");
    CHECK(node_of(tree, "pages/tab_0").selected);
    CHECK_FALSE(node_of(tree, "pages/tab_1").selected);
    CHECK(tree.find_widget("vsync") == nullptr);
    CHECK(tree.nodes[node_of(tree, "mute").parent].widget == "pages");

    // Every node comes after its parent.
    for (std::size_t index = 0; index < tree.nodes.size(); ++index)
    {
        CHECK((tree.nodes[index].parent == accessibility_node::npos || tree.nodes[index].parent < index));
    }
}

TEST_CASE("ui accessibility: the focus order is the navigation's, and follows the focus and the states")
{
    fixture test;
    accessibility_tree tree = test.tree();
    CHECK(widgets_of(tree, tree.focus_order) ==
          std::vector<std::string>{
              "play", "sound", "volume", "player", "secret", "quality", "pages/tab_0", "pages/tab_1", "mute"});
    CHECK(tree.focused == accessibility_node::npos);

    test.instance.set_state("volume", ui::widget_state::focus, true);
    test.instance.set_state("play", ui::widget_state::disabled, true);
    tree = test.tree();
    REQUIRE(tree.focused != accessibility_node::npos);
    CHECK(tree.nodes[tree.focused].widget == "volume");
    CHECK(tree.nodes[tree.focused].focused);
    CHECK(node_of(tree, "play").disabled);
    CHECK(widgets_of(tree, tree.focus_order).front() == "sound");

    // An open dropdown lists its options, the one it shows selected.
    test.instance.set_open("quality", true);
    tree = test.tree();
    const accessibility_node& quality = node_of(tree, "quality");
    CHECK(quality.expanded);
    CHECK(widgets_of(tree, quality.children) == std::vector<std::string>{"quality/option_0", "quality/option_1"});
    CHECK(node_of(tree, "quality/option_1").role == accessibility_role::option);
    CHECK(node_of(tree, "quality/option_1").name == "High");
    CHECK(node_of(tree, "quality/option_1").selected);
    CHECK_FALSE(node_of(tree, "quality/option_0").selected);

    // Selecting the other tab shows its page.
    test.instance.set_value("pages", 1.0f);
    tree = test.tree();
    CHECK(node_of(tree, "pages/tab_1").selected);
    CHECK(tree.find_widget("vsync") != nullptr);
    CHECK(tree.find_widget("mute") == nullptr);
}

TEST_CASE("ui accessibility: ids stay with their widgets, and the revision moves with a change and only then")
{
    fixture test;
    const accessibility_tree first = test.tree();
    const accessibility_tree again = test.tree();
    CHECK(first.revision == again.revision);
    CHECK(node_of(first, "volume").id == node_of(again, "volume").id);
    CHECK(node_of(first, "volume").id != node_of(first, "play").id);
    // Another document's widget of the same name is another node.
    CHECK(node_of(test.tree(8), "volume").id != node_of(first, "volume").id);

    test.instance.set_value("volume", 7.0f);
    const accessibility_tree moved = test.tree();
    CHECK(moved.revision != first.revision);
    CHECK(node_of(moved, "volume").value == "7");
    CHECK(node_of(moved, "volume").id == node_of(first, "volume").id);

    test.instance.set_value("volume", 5.0f);
    CHECK(test.tree().revision == first.revision);

    test.instance.set_text("player", "Grace");
    CHECK(test.tree().revision != first.revision);
}

TEST_CASE("ui accessibility: a text field is named by its placeholder, never by what was typed in it")
{
    fixture test{R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "secret", "type": "text_field", "text": "hunter2", "password": true, "placeholder": "Password",
          "position": [10, 10], "size": [200, 30] },
        { "name": "nick", "type": "text_field", "text": "ada", "position": [10, 50], "size": [200, 30] }
        ] })"};
    test.instance.set_text("secret", "swordfish");
    const accessibility_tree tree = test.tree();
    const accessibility_node& secret = node_of(tree, "secret");
    CHECK(secret.name == "Password");
    CHECK(secret.description.empty());
    CHECK(secret.value.empty());
    CHECK(node_of(tree, "nick").name.empty());
    CHECK(node_of(tree, "nick").value == "ada");
    for (const accessibility_node& node : tree.nodes)
    {
        CHECK(node.name.find("swordfish") == std::string::npos);
        CHECK(node.name.find("hunter2") == std::string::npos);
    }
}

TEST_CASE("ui accessibility: a label is read by the text it shows, as a script set it")
{
    fixture test{R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "status", "type": "label", "text": "Offline", "position": [10, 10] },
        { "name": "score", "type": "label", "position": [10, 40] },
        { "name": "hint", "type": "label", "text_key": "menu.hint", "text": "hint", "position": [10, 70] }
        ] })"};
    // The labels an engine that draws would make, each with its document's text and text key.
    for (const auto& [name, text, key] :
         {std::tuple{"status", "Offline", ""}, std::tuple{"score", "", ""}, std::tuple{"hint", "hint", "menu.hint"}})
    {
        runtime::node* target = test.instance.find(name);
        REQUIRE(target != nullptr);
        auto* element = target->add_component(
            runtime::ui_element_component{std::make_unique<ui::label>(nullptr, nullptr, 16.0f, text)});
        REQUIRE(element != nullptr);
        element->set_text_key(key);
    }
    const accessibility_tree first = test.tree();
    CHECK(node_of(first, "status").name == "Offline");
    CHECK(first.find_widget("score") == nullptr);
    CHECK(node_of(first, "hint").name == "Pick a setting");

    // As Lua's widget.text sets it: the label's text, its text key let go.
    const auto set_text = [&](std::string_view name, const std::string& text)
    {
        auto* element = test.instance.find(name)->get_component<runtime::ui_element_component>();
        element->set_text_key({});
        element->get_as<ui::label>()->set_text(text);
    };
    set_text("status", "Connected");
    set_text("score", "42");
    set_text("hint", "Press start");
    const accessibility_tree changed = test.tree();
    CHECK(changed.revision != first.revision);
    CHECK(node_of(changed, "status").name == "Connected");
    CHECK(node_of(changed, "score").name == "42");
    CHECK(node_of(changed, "hint").name == "Press start");
}

TEST_CASE("ui accessibility: a list view's rows hold their own widgets, named, focusable and focused")
{
    fixture test{R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "saves", "type": "list_view", "items": 3, "position": [10, 10], "size": [200, 100],
          "children": [ { "name": "slot", "type": "panel", "size": [200, 30],
                          "children": [ { "name": "title", "type": "label", "text": "Slot" },
                                        { "name": "buy", "type": "button", "text": "Buy",
                                          "position": [120, 0], "size": [60, 24] },
                                        { "name": "keep", "type": "toggle", "text": "Keep",
                                          "position": [60, 0], "size": [50, 24] },
                                        { "name": "code", "type": "text_field", "text": "1234", "password": true,
                                          "placeholder": "Code", "position": [0, 0], "size": [50, 24] } ] } ] }
        ] })"};
    accessibility_tree tree = test.tree();
    const accessibility_node& row = node_of(tree, "saves/row_0");
    CHECK(row.role == accessibility_role::list_item);
    CHECK(widgets_of(tree, row.children) ==
          std::vector<std::string>{"saves/row_0/title", "saves/row_0/buy", "saves/row_0/keep", "saves/row_0/code"});
    CHECK(node_of(tree, "saves/row_0/title").name == "Slot");
    CHECK(node_of(tree, "saves/row_0/buy").role == accessibility_role::button);
    CHECK(node_of(tree, "saves/row_0/buy").name == "Buy");
    CHECK(node_of(tree, "saves/row_0/keep").name == "Keep");
    CHECK(node_of(tree, "saves/row_0/code").name == "Code");
    // A control's parts are named under the row as its own are, and are no nodes: no text read twice.
    for (const char* control : {"saves/row_0/buy", "saves/row_0/keep", "saves/row_0/code"})
    {
        CHECK_MESSAGE(node_of(tree, control).children.empty(), control);
        CHECK_MESSAGE(test.instance.find(std::string{control} + "/text") != nullptr, control);
    }
    for (const accessibility_node& node : tree.nodes)
    {
        const bool title_or_no_text = node.role != accessibility_role::text || node.widget.ends_with("/title");
        CHECK_MESSAGE(title_or_no_text, node.widget);
    }
    const std::vector<std::string> order = widgets_of(tree, tree.focus_order);
    CHECK(std::find(order.begin(), order.end(), "saves/row_0/buy") != order.end());

    test.instance.set_state("saves/row_1/buy", ui::widget_state::focus, true);
    tree = test.tree();
    REQUIRE(tree.focused != accessibility_node::npos);
    CHECK(tree.nodes[tree.focused].widget == "saves/row_1/buy");
}

TEST_CASE(
    "ui accessibility: a rich label's markup is not read, from its text or its key's, and an empty label passes its "
    "children on")
{
    fixture test{R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "warning", "type": "label", "rich": true, "text_key": "menu.danger", "position": [10, 10] },
        { "name": "note", "type": "label", "rich": true, "text": "[b]Saved[/b]", "position": [10, 40] },
        { "name": "frame", "type": "label", "position": [10, 70],
          "children": [ { "name": "medal", "type": "image", "accessible_name": "Gold medal",
                          "position": [0, 0], "size": [32, 32] } ] }
        ] })"};
    const accessibility_tree tree = test.tree();
    CHECK(node_of(tree, "warning").name == "Danger");
    CHECK(node_of(tree, "note").name == "Saved");
    CHECK(tree.find_widget("frame") == nullptr);
    const accessibility_node& medal = node_of(tree, "medal");
    CHECK(medal.role == accessibility_role::image);
    CHECK(medal.parent == accessibility_node::npos);
}

TEST_CASE("ui accessibility: a document with nothing to tell adds nothing to the engine's tree, its revision included")
{
    fixture test;
    accessibility_tree combined;
    runtime::append_accessibility_tree(combined, test.tree());
    const std::uint64_t revision = combined.revision;
    runtime::append_accessibility_tree(combined, accessibility_tree{});
    CHECK(combined.revision == revision);
}

TEST_CASE("ui accessibility: the engine's tree leaves out what a modal screen covers")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::node& holder = scene.create_node(core::string_id{"hud"});
    const runtime::ui_instance hud =
        runtime::instantiate_ui(scene, &holder, parse(R"({ "format": "alphaengine.ui", "version": 2,
        "widgets": [ { "name": "inventory", "type": "button", "text": "Inventory", "size": [100, 40] } ] })"));
    hud.document->restyle(nullptr, true);
    runtime::ui_screens screens;
    screens.attach(scene, nullptr, nullptr);

    accessibility_tree tree = runtime::collect_accessibility_tree(scenes, &screens, nullptr);
    CHECK(widgets_of(tree, tree.roots) == std::vector<std::string>{"inventory"});

    const std::shared_ptr<runtime::ui_instance> menu = screens.push(parse(R"({ "format": "alphaengine.ui",
        "version": 2, "widgets": [ { "name": "resume", "type": "button", "text": "Resume", "size": [200, 40] },
        { "name": "quit", "type": "button", "text": "Quit", "position": [0, 60], "size": [200, 40] } ] })"),
                                                                    true);
    REQUIRE(menu != nullptr);
    menu->document->restyle(nullptr, true);
    tree = runtime::collect_accessibility_tree(scenes, &screens, nullptr);
    CHECK(widgets_of(tree, tree.roots) == std::vector<std::string>{"resume", "quit"});
    CHECK(widgets_of(tree, tree.focus_order) == std::vector<std::string>{"resume", "quit"});

    // An overlay over it hides nothing.
    const std::shared_ptr<runtime::ui_instance> toast = screens.push(parse(R"({ "format": "alphaengine.ui",
        "version": 2, "widgets": [ { "name": "dismiss", "type": "button", "text": "Dismiss", "size": [100, 40] } ] })"),
                                                                     false);
    REQUIRE(toast != nullptr);
    toast->document->restyle(nullptr, true);
    tree = runtime::collect_accessibility_tree(scenes, &screens, nullptr);
    CHECK(widgets_of(tree, tree.roots) == std::vector<std::string>{"resume", "quit", "dismiss"});

    screens.pop();
    screens.pop();
    tree = runtime::collect_accessibility_tree(scenes, &screens, nullptr);
    CHECK(widgets_of(tree, tree.roots) == std::vector<std::string>{"inventory"});

    screens.detach();
    scenes.quit();
}
