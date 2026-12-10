// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <core/clipboard.hpp>
#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/input.hpp>
#include <core/math/vec2.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_events.hpp>
#include <runtime/ui_instance.hpp>
#include <runtime/ui_pointer.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    const char* const widgets_document = R"({
        "format": "alphaengine.ui", "version": 2,
        "widgets": [
            { "name": "ok", "type": "button", "text": "OK", "position": [10, 10], "size": [100, 40] },
            { "name": "cover", "type": "label", "text": "over the button", "position": [10, 10] },
            { "name": "under", "type": "button", "position": [200, 10], "size": [100, 40] },
            { "name": "over", "type": "button", "position": [250, 10], "size": [100, 40] },
            { "name": "sound", "type": "toggle", "text": "Sound", "position": [10, 100], "size": [150, 30] },
            { "name": "volume", "type": "slider", "min": 0, "max": 10, "step": 1, "value": 5,
              "position": [10, 200], "size": [210, 20] },
            { "name": "off", "type": "button", "position": [10, 300], "size": [100, 40] }
        ] })";

    const math::vec2 drawable{1280.0f, 720.0f};

    // A document instantiated in a scene of no engine, its panels given elements on the null device at the rects
    // its layout placed them at, as a running engine's would be.
    struct fixture
    {
        rendering_engine::gpu::backend::null::null_device device;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::ui_instance instance;
        runtime::ui_pointer pointer;
        std::vector<std::string> events;

        explicit fixture(const char* text = widgets_document)
        {
            scenes.init();
            runtime::scene& scene = scenes.persistent_scene();
            runtime::node& holder = scene.create_node(core::string_id{"hud"});
            std::string error;
            const std::optional<ui::document> doc = ui::parse_document(text, error);
            REQUIRE(doc.has_value());
            instance = runtime::instantiate_ui(scene, &holder, *doc);
            for (const runtime::ui_document_state::widget_entry& entry : instance.document->widgets)
            {
                if (entry.kind == ui::widget_kind::label || entry.kind == ui::widget_kind::group)
                {
                    continue;
                }
                auto panel = std::make_unique<ui::panel>(device, nullptr, math::vec2{0.0f, 0.0f});
                panel->set_rect(entry.rect);
                entry.node.get()->add_component(runtime::ui_element_component{std::move(panel)});
            }
            // The styles reach the elements (a hidden part's visibility, say), as a running engine's restyle does.
            instance.document->restyle(nullptr, true);
            for (const runtime::ui_document_state::widget_entry& entry : instance.document->widgets)
            {
                const std::string& name = entry.name;
                for (const runtime::ui_event_type type : {runtime::ui_event_type::click,
                                                          runtime::ui_event_type::value_changed,
                                                          runtime::ui_event_type::bind})
                {
                    instance.on(name,
                                type,
                                [this](const runtime::ui_event& event)
                                {
                                    events.push_back(event.widget + " " +
                                                     std::string{runtime::ui_event_name(event.type)} + " " +
                                                     std::to_string(static_cast<int>(event.value)));
                                });
                }
                // A text field's events carry its text.
                for (const runtime::ui_event_type type :
                     {runtime::ui_event_type::text_changed, runtime::ui_event_type::submit})
                {
                    instance.on(name,
                                type,
                                [this](const runtime::ui_event& event) {
                                    events.push_back(event.widget + " " +
                                                     std::string{runtime::ui_event_name(event.type)} + " " +
                                                     event.text);
                                });
                }
            }
        }

        ~fixture()
        {
            scenes.quit();
        }

        // What the engine does before the next frame: restyles and lays out what changed.
        void frame()
        {
            instance.document->restyle(nullptr);
        }

        void click(const math::vec2& point)
        {
            pointer.press(scenes, point, drawable);
            pointer.release(scenes, point, drawable);
        }

        ui::state_flags states(const char* name) const
        {
            return instance.states(name);
        }
    };
} // namespace

TEST_CASE("ui pointer: a click goes to the button under the pointer, through a label over it")
{
    fixture test;
    test.pointer.move(test.scenes, {50.0f, 30.0f}, drawable);
    CHECK(test.pointer.hovered() == test.instance.find("ok")->handle());
    CHECK((test.states("ok") & ui::widget_state::hover) != 0);

    test.pointer.press(test.scenes, {50.0f, 30.0f}, drawable);
    CHECK((test.states("ok") & ui::widget_state::pressed) != 0);
    CHECK(test.events.empty());
    test.pointer.release(test.scenes, {50.0f, 30.0f}, drawable);
    CHECK((test.states("ok") & ui::widget_state::pressed) == 0);
    CHECK(test.events == std::vector<std::string>{"ok click 0"});

    // Moving off takes the hover away.
    test.pointer.move(test.scenes, {600.0f, 600.0f}, drawable);
    CHECK((test.states("ok") & ui::widget_state::hover) == 0);
    CHECK(test.pointer.hovered().get() == nullptr);
}

TEST_CASE("ui pointer: a release away from the pressed widget clicks nothing")
{
    fixture test;
    test.pointer.press(test.scenes, {50.0f, 30.0f}, drawable);
    test.pointer.release(test.scenes, {50.0f, 90.0f}, drawable);
    CHECK(test.events.empty());
    CHECK((test.states("ok") & ui::widget_state::pressed) == 0);
}

TEST_CASE("ui pointer: of two overlapping buttons the one painted last takes the click")
{
    fixture test;
    test.click({275.0f, 30.0f});
    CHECK(test.events == std::vector<std::string>{"over click 0"});
    test.click({220.0f, 30.0f});
    CHECK(test.events.back() == "under click 0");
}

TEST_CASE("ui pointer: a toggle flips and is selected, and a disabled widget takes nothing")
{
    fixture test;
    test.click({20.0f, 115.0f});
    CHECK(test.events == std::vector<std::string>{"sound value_changed 1", "sound click 1"});
    CHECK(test.instance.value("sound") == 1.0f);
    CHECK((test.states("sound") & ui::widget_state::selected) != 0);
    test.click({20.0f, 115.0f});
    CHECK(test.instance.value("sound") == 0.0f);
    CHECK((test.states("sound") & ui::widget_state::selected) == 0);

    test.events.clear();
    test.instance.set_state("off", ui::widget_state::disabled, true);
    test.click({50.0f, 320.0f});
    CHECK(test.events.empty());
    test.instance.click("off");
    CHECK(test.events.empty());
}

TEST_CASE("ui pointer: a slider takes the stepped value under the pointer as it is pressed and dragged")
{
    fixture test;
    // The track spans the slider's 210 points from x 10.
    test.pointer.press(test.scenes, {10.0f + 0.32f * 210.0f, 210.0f}, drawable);
    CHECK(test.instance.value("volume") == 3.0f);
    test.pointer.move(test.scenes, {10.0f + 0.81f * 210.0f, 260.0f}, drawable);
    CHECK(test.instance.value("volume") == 8.0f);
    // Past the end it holds at the maximum.
    test.pointer.move(test.scenes, {900.0f, 210.0f}, drawable);
    CHECK(test.instance.value("volume") == 10.0f);
    test.pointer.release(test.scenes, {900.0f, 210.0f}, drawable);
    CHECK(test.events ==
          std::vector<std::string>{"volume value_changed 3", "volume value_changed 8", "volume value_changed 10"});
    // Released, a move no longer drags it.
    test.pointer.move(test.scenes, {50.0f, 210.0f}, drawable);
    CHECK(test.instance.value("volume") == 10.0f);
}

TEST_CASE("ui pointer: code drives the widgets as the pointer does")
{
    fixture test;
    CHECK(test.instance.click("ok"));
    CHECK(test.instance.click("sound"));
    CHECK(test.instance.set_value("volume", 7.4f));
    CHECK_FALSE(test.instance.set_value("volume", 7.0f));
    CHECK_FALSE(test.instance.set_value("ok", 1.0f));
    CHECK(test.events ==
          std::vector<std::string>{"ok click 0", "sound value_changed 1", "sound click 1", "volume value_changed 7"});
    // A value moves its parts: the next restyle lays them out at it.
    CHECK(test.instance.document->dirty);
}

namespace
{
    const char* const views_document = R"({
        "format": "alphaengine.ui", "version": 2,
        "widgets": [
            { "name": "saves", "type": "list_view", "items": 100, "position": [10, 10], "size": [200, 100],
              "children": [ { "name": "slot", "type": "panel", "size": [200, 20] } ] },
            { "name": "menu", "type": "tab_view", "position": [300, 10], "size": [300, 200],
              "children": [ { "name": "video", "type": "group" }, { "name": "audio", "type": "group" } ] }
        ] })";

    std::vector<std::string> binds_of(const std::vector<std::string>& events)
    {
        std::vector<std::string> out;
        for (const std::string& event : events)
        {
            if (event.find(" bind ") != std::string::npos)
            {
                out.push_back(event);
            }
        }
        return out;
    }
} // namespace

TEST_CASE("ui pointer: a list view binds the rows that show and recycles them as it scrolls")
{
    fixture test{views_document};
    // A 100-point list of 20-point rows makes six rows, bound to the first six items on the first frame.
    test.pointer.update(test.scenes, 0.0f);
    CHECK(binds_of(test.events) == std::vector<std::string>{"saves/row_0 bind 0",
                                                            "saves/row_1 bind 1",
                                                            "saves/row_2 bind 2",
                                                            "saves/row_3 bind 3",
                                                            "saves/row_4 bind 4",
                                                            "saves/row_5 bind 5"});
    test.events.clear();
    // Scrolled two rows down, the two rows that left the top come back as the items under the bottom.
    CHECK(test.instance.scroll_to("saves", 45.0f));
    CHECK(binds_of(test.events) == std::vector<std::string>{"saves/row_0 bind 6", "saves/row_1 bind 7"});
    test.events.clear();
    // Past the end it holds at the last rows.
    test.instance.scroll_to("saves", 5000.0f);
    CHECK(test.instance.document->find("saves")->scroll.offset == doctest::Approx(2000.0f - 100.0f));
    // Fewer items than rows hide the rest.
    test.events.clear();
    test.instance.set_items("saves", 3);
    CHECK(test.instance.document->find("saves")->scroll.offset == 0.0f);
    CHECK(binds_of(test.events) ==
          std::vector<std::string>{"saves/row_0 bind 0", "saves/row_1 bind 1", "saves/row_2 bind 2"});
}

TEST_CASE("ui pointer: the wheel scrolls the view under the pointer, and a drag keeps its speed when let go")
{
    fixture test{views_document};
    test.pointer.update(test.scenes, 0.0f);
    test.pointer.wheel(test.scenes, {50.0f, 50.0f}, drawable, -1.0f);
    CHECK(test.instance.document->find("saves")->scroll.offset == doctest::Approx(runtime::ui_pointer::wheel_step));
    // Away from it, nothing scrolls.
    test.pointer.wheel(test.scenes, {900.0f, 600.0f}, drawable, -1.0f);
    CHECK(test.instance.document->find("saves")->scroll.offset == doctest::Approx(runtime::ui_pointer::wheel_step));

    test.instance.scroll_to("saves", 0.0f);
    test.pointer.press(test.scenes, {50.0f, 90.0f}, drawable);
    test.pointer.move(test.scenes, {50.0f, 60.0f}, drawable);
    test.pointer.update(test.scenes, 0.1f);
    CHECK(test.instance.document->find("saves")->scroll.offset == doctest::Approx(30.0f));
    test.pointer.move(test.scenes, {50.0f, 30.0f}, drawable);
    test.pointer.update(test.scenes, 0.1f);
    test.pointer.release(test.scenes, {50.0f, 30.0f}, drawable);
    const float released = test.instance.document->find("saves")->scroll.offset;
    CHECK(released == doctest::Approx(60.0f));
    CHECK(test.instance.document->find("saves")->scroll.velocity > 0.0f);
    // Let go, it glides on and slows to a stop.
    for (int frame = 0; frame < 300; ++frame)
    {
        test.pointer.update(test.scenes, 1.0f / 60.0f);
    }
    CHECK(test.instance.document->find("saves")->scroll.offset > released);
    CHECK(test.instance.document->find("saves")->scroll.velocity == 0.0f);
}

TEST_CASE("ui pointer: a tab button selects its page")
{
    fixture test{views_document};
    CHECK(test.instance.value("menu") == 0.0f);
    CHECK((test.states("menu/tab_0") & ui::widget_state::selected) != 0);
    CHECK(test.instance.click("menu/tab_1"));
    CHECK(test.instance.value("menu") == 1.0f);
    CHECK((test.states("menu/tab_0") & ui::widget_state::selected) == 0);
    CHECK((test.states("menu/tab_1") & ui::widget_state::selected) != 0);
    CHECK(test.events == std::vector<std::string>{"menu value_changed 1", "menu/tab_1 click 0"});
    // The pages part shows the selected page alone.
    const ui::widget* audio = ui::find_widget(test.instance.document->doc, "audio");
    REQUIRE(audio != nullptr);
    CHECK(std::find_if(audio->inline_style.begin(),
                       audio->inline_style.end(),
                       [](const ui::declaration& item) {
                           return item.property == "visibility" && item.value == "visible";
                       }) != audio->inline_style.end());
    // Out of range, a page is held to the last.
    test.instance.set_value("menu", 7.0f);
    CHECK(test.instance.value("menu") == 1.0f);
}

namespace
{
    const char* const overlays_document = R"({
        "format": "alphaengine.ui", "version": 2,
        "widgets": [
            { "name": "mode", "type": "dropdown", "value": 1, "position": [10, 10], "size": [150, 30],
              "children": [ { "name": "easy", "type": "label", "text": "Easy" },
                            { "name": "normal", "type": "label", "text": "Normal" },
                            { "name": "hard", "type": "label", "text": "Hard" } ] },
            { "name": "help", "type": "button", "text": "?", "tooltip": "Shows the help", "position": [300, 10],
              "size": [40, 30] },
            { "name": "behind", "type": "button", "position": [500, 300], "size": [100, 40] },
            { "name": "confirm", "type": "dialog", "anchor_min": "top_left", "anchor_max": "bottom_right",
              "size": [0, 0],
              "children": [ { "name": "yes", "type": "button", "text": "Yes",
                              "inline_style": "width: 80px; height: 30px" } ] }
        ] })";

    std::string inline_of(const runtime::ui_instance& instance, const char* name, const char* property)
    {
        const ui::widget* source = ui::find_widget(instance.document->doc, name);
        REQUIRE(source != nullptr);
        for (const ui::declaration& item : source->inline_style)
        {
            if (item.property == property)
            {
                return item.value;
            }
        }
        return {};
    }
} // namespace

TEST_CASE("ui pointer: a dropdown opens on a click, an option selects itself and closes it")
{
    fixture test{overlays_document};
    // Closed, its options take nothing.
    test.click({50.0f, 60.0f});
    CHECK(test.events.empty());

    test.click({50.0f, 25.0f});
    CHECK(test.instance.document->find("mode")->open);
    CHECK((test.states("mode") & ui::widget_state::selected) != 0);
    CHECK(inline_of(test.instance, "mode/options", "visibility") == "visible");
    // Open, its options paint over every widget after it.
    const auto paint_order = [&test](const char* name)
    {
        const auto* component = test.instance.find(name)->get_component<runtime::ui_element_component>();
        return test.world.ui_element_position(component->proxy());
    };
    CHECK(paint_order("mode/option_2") > paint_order("behind"));
    CHECK(paint_order("mode/option_2") > paint_order("mode/options"));
    test.frame();
    // The options column under it: each option 8 points tall (its padding; its text measures nothing here).
    const ui::rect hard = test.instance.document->find("mode/option_2")->rect.resolve(ui::drawable_rect(drawable));
    test.click((hard.min + hard.max) * 0.5f);
    CHECK(test.instance.value("mode") == 2.0f);
    CHECK_FALSE(test.instance.document->find("mode")->open);
    CHECK(test.events == std::vector<std::string>{"mode value_changed 2", "mode/option_2 click 0"});
    CHECK(ui::find_widget(test.instance.document->doc, "mode/text")->text == "Hard");
    CHECK((test.states("mode/option_2") & ui::widget_state::selected) != 0);

    // A press anywhere else closes it.
    CHECK(test.instance.set_open("mode", true));
    test.frame();
    test.click({900.0f, 600.0f});
    CHECK_FALSE(test.instance.document->find("mode")->open);
}

TEST_CASE("ui pointer: a tooltip shows once the pointer rests on its widget, and hides when it leaves")
{
    fixture test{overlays_document};
    test.pointer.move(test.scenes, {320.0f, 25.0f}, drawable);
    CHECK(test.pointer.tooltip_owner() == test.instance.find("help")->handle());
    test.pointer.update(test.scenes, 0.3f);
    CHECK(inline_of(test.instance, "help/tooltip", "visibility") == "hidden");
    test.pointer.update(test.scenes, 0.3f);
    CHECK(inline_of(test.instance, "help/tooltip", "visibility") == "visible");
    test.frame();
    // Under the button's bottom-left corner.
    const ui::rect tip = test.instance.document->find("help/tooltip")->rect.resolve(ui::drawable_rect(drawable));
    CHECK(tip.min.x == doctest::Approx(300.0f));
    CHECK(tip.min.y == doctest::Approx(44.0f));

    test.pointer.move(test.scenes, {700.0f, 600.0f}, drawable);
    CHECK(inline_of(test.instance, "help/tooltip", "visibility") == "hidden");
    CHECK(test.pointer.tooltip_owner().get() == nullptr);
}

TEST_CASE("ui pointer: an open dialog's scrim holds the pointer from what is under it")
{
    fixture test{overlays_document};
    test.click({550.0f, 320.0f});
    CHECK(test.events == std::vector<std::string>{"behind click 0"});
    test.events.clear();

    CHECK(test.instance.set_open("confirm", true));
    test.frame();
    CHECK(test.events == std::vector<std::string>{"confirm value_changed 1"});
    test.events.clear();
    // Under the scrim the button takes nothing; the click is the dialog's own.
    test.click({550.0f, 320.0f});
    CHECK(test.events == std::vector<std::string>{"confirm click 1"});
    // Its box, in the middle, takes the pointer.
    test.events.clear();
    test.click({640.0f, 360.0f});
    CHECK(test.events == std::vector<std::string>{"yes click 0"});

    test.instance.set_open("confirm", false);
    test.frame();
    test.events.clear();
    test.click({550.0f, 320.0f});
    CHECK(test.events == std::vector<std::string>{"behind click 0"});
}

namespace
{
    const char* const text_field_document = R"({
        "format": "alphaengine.ui", "version": 2,
        "widgets": [
            { "name": "player", "type": "text_field", "placeholder": "Your name", "max_length": 8,
              "position": [10, 10], "size": [200, 32] },
            { "name": "pin", "type": "text_field", "password": true, "text": "1234",
              "position": [10, 60], "size": [200, 32] },
            { "name": "ok", "type": "button", "position": [10, 120], "size": [100, 40] }
        ] })";

    std::string shown_text(const runtime::ui_instance& instance, const char* field)
    {
        const ui::widget* text = ui::find_widget(instance.document->doc, std::string{field} + "/text");
        REQUIRE(text != nullptr);
        return text->text;
    }

    bool has_class(const runtime::ui_instance& instance, const char* name, const char* class_name)
    {
        return instance.has_class(name, class_name);
    }
} // namespace

TEST_CASE("ui pointer: a click gives a text field the keyboard, and typing edits it")
{
    fixture test{text_field_document};
    CHECK(shown_text(test.instance, "player") == "Your name");
    CHECK(has_class(test.instance, "player", "empty"));
    CHECK(inline_of(test.instance, "player/caret", "visibility") == "hidden");

    // Typing with no field focused goes nowhere.
    test.pointer.type("lost");
    CHECK(test.instance.text("player").empty());

    test.click({50.0f, 26.0f});
    CHECK(test.pointer.focused() == test.instance.find("player")->handle());
    CHECK((test.states("player") & ui::widget_state::focus) != 0);
    CHECK(inline_of(test.instance, "player/caret", "visibility") == "visible");
    CHECK(test.events.empty());

    test.pointer.type("Ada");
    test.pointer.type(" Lovelace");
    CHECK(test.instance.text("player") == "Ada Love");
    CHECK(shown_text(test.instance, "player") == "Ada Love");
    CHECK_FALSE(has_class(test.instance, "player", "empty"));
    CHECK(test.events == std::vector<std::string>{"player text_changed Ada", "player text_changed Ada Love"});
    test.events.clear();

    // Keys edit it: Backspace, Home, Shift+End selecting, Delete taking the selection.
    test.pointer.key_down(core::key_code::backspace);
    CHECK(test.instance.text("player") == "Ada Lov");
    test.pointer.key_down(core::key_code::home);
    test.pointer.key_down(core::key_code::right);
    test.pointer.key_down(core::key_code::left_shift);
    test.pointer.key_down(core::key_code::end);
    test.pointer.key_up(core::key_code::left_shift);
    CHECK(inline_of(test.instance, "player/selection", "visibility") == "visible");
    test.pointer.key_down(core::key_code::del);
    CHECK(test.instance.text("player") == "A");
    CHECK(inline_of(test.instance, "player/selection", "visibility") == "hidden");

    // Ctrl+Z undoes, and Enter submits.
    test.pointer.key_down(core::key_code::left_ctrl);
    test.pointer.key_down(core::key_code::z);
    test.pointer.key_up(core::key_code::left_ctrl);
    CHECK(test.instance.text("player") == "Ada Lov");
    test.pointer.key_down(core::key_code::enter);
    CHECK(test.events.back() == "player submit Ada Lov");
}

TEST_CASE("ui pointer: a text field copies, cuts and pastes through the clipboard, but a password does not copy")
{
    fixture test{text_field_document};
    core::set_clipboard_text("");
    test.click({50.0f, 26.0f});
    test.pointer.type("copy me");
    test.pointer.key_down(core::key_code::left_ctrl);
    test.pointer.key_down(core::key_code::a);
    test.pointer.key_down(core::key_code::c);
    CHECK(core::clipboard_text() == "copy me");
    test.pointer.key_down(core::key_code::x);
    CHECK(test.instance.text("player").empty());
    test.pointer.key_down(core::key_code::v);
    test.pointer.key_down(core::key_code::v);
    CHECK(test.instance.text("player") == "copy mec");

    // The password field shows stars and never hands its text out.
    CHECK(shown_text(test.instance, "pin") == "****");
    test.pointer.key_up(core::key_code::left_ctrl);
    test.click({50.0f, 76.0f});
    CHECK(test.pointer.focused() == test.instance.find("pin")->handle());
    test.pointer.key_down(core::key_code::left_ctrl);
    test.pointer.key_down(core::key_code::a);
    test.pointer.key_down(core::key_code::c);
    test.pointer.key_down(core::key_code::x);
    test.pointer.key_up(core::key_code::left_ctrl);
    CHECK(core::clipboard_text() == "copy me");
    CHECK(test.instance.text("pin") == "1234");
    test.pointer.type("5");
    CHECK(test.instance.text("pin") == "5");
    CHECK(shown_text(test.instance, "pin") == "*");
}

TEST_CASE("ui pointer: a text field shows a composition, blinks its caret and gives the keyboard back")
{
    fixture test{text_field_document};
    test.click({50.0f, 26.0f});
    test.pointer.compose("\xE3\x81\x8B", 1);
    CHECK(test.instance.text("player").empty());
    CHECK(shown_text(test.instance, "player") == "\xE3\x81\x8B");
    CHECK(inline_of(test.instance, "player/composition", "visibility") == "visible");
    // While composing, the input method has the editing keys.
    test.pointer.key_down(core::key_code::backspace);
    CHECK(test.instance.text("player").empty());
    test.pointer.compose("", 0);
    test.pointer.type("\xE3\x81\x8B");
    CHECK(test.instance.text("player") == "\xE3\x81\x8B");
    CHECK(inline_of(test.instance, "player/composition", "visibility") == "hidden");

    // The caret blinks off and on while the field has the keyboard.
    CHECK(inline_of(test.instance, "player/caret", "visibility") == "visible");
    test.pointer.update(test.scenes, 0.6f);
    CHECK(inline_of(test.instance, "player/caret", "visibility") == "hidden");
    test.pointer.update(test.scenes, 0.6f);
    CHECK(inline_of(test.instance, "player/caret", "visibility") == "visible");

    // A press elsewhere takes the keyboard, as does Escape.
    test.click({50.0f, 140.0f});
    CHECK(test.pointer.focused().get() == nullptr);
    CHECK((test.states("player") & ui::widget_state::focus) == 0);
    CHECK(inline_of(test.instance, "player/caret", "visibility") == "hidden");
    test.click({50.0f, 26.0f});
    test.pointer.key_down(core::key_code::escape);
    CHECK(test.pointer.focused().get() == nullptr);

    // Code sets the text; a disabled field takes no keyboard.
    CHECK(test.instance.set_text("player", "set from code, too long"));
    CHECK(test.instance.text("player") == "set from");
    CHECK(test.events.back() == "player text_changed set from");
    CHECK_FALSE(test.instance.set_text("ok", "nothing"));
    test.instance.set_state("player", ui::widget_state::disabled, true);
    test.click({50.0f, 26.0f});
    CHECK(test.pointer.focused().get() == nullptr);
}

namespace
{
    // Panels inside panels, a button at the bottom, and a clipped panel whose child reaches past its clip.
    const char* const nested_document = R"({
        "format": "alphaengine.ui", "version": 2,
        "widgets": [
            { "name": "outer", "type": "panel", "position": [0, 0], "size": [400, 300], "children": [
                { "name": "inner", "type": "panel", "position": [10, 10], "size": [300, 200], "children": [
                    { "name": "go", "type": "button", "position": [10, 10], "size": [100, 40] } ] } ] },
            { "name": "frame", "type": "panel", "position": [500, 0], "size": [100, 100], "clip_children": true,
              "children": [ { "name": "wide", "type": "panel", "position": [0, 0], "size": [300, 50] } ] }
        ] })";

    // Records every listener's call as "<widget> <phase> <event>".
    void record(fixture& test, std::vector<std::string>& heard, const char* name, runtime::ui_input_type type)
    {
        for (const bool capture : {true, false})
        {
            test.instance.listen(
                name,
                type,
                [&heard](runtime::ui_input& event)
                {
                    const char* phase = event.phase == runtime::ui_phase::capture  ? "capture"
                                        : event.phase == runtime::ui_phase::target ? "target"
                                                                                   : "bubble";
                    heard.push_back(event.current + " " + phase + " " +
                                    std::string{runtime::ui_input_name(event.type)});
                },
                capture);
        }
    }
} // namespace

TEST_CASE("ui events: a press goes down through the ancestors to the target and bubbles back up")
{
    fixture test{nested_document};
    std::vector<std::string> heard;
    for (const char* name : {"outer", "inner", "go"})
    {
        record(test, heard, name, runtime::ui_input_type::pointer_down);
    }
    test.pointer.press(test.scenes, {40.0f, 40.0f}, drawable);
    CHECK(heard == std::vector<std::string>{"outer capture pointer_down",
                                            "inner capture pointer_down",
                                            "go target pointer_down",
                                            "go target pointer_down",
                                            "inner bubble pointer_down",
                                            "outer bubble pointer_down"});
    test.pointer.release(test.scenes, {40.0f, 40.0f}, drawable);
    CHECK(test.events == std::vector<std::string>{"go click 0"});
}

TEST_CASE("ui events: a listener stops an event, or prevents the widget's own reaction")
{
    fixture test{nested_document};
    std::vector<std::string> heard;
    record(test, heard, "go", runtime::ui_input_type::pointer_down);
    test.instance.listen(
        "inner", runtime::ui_input_type::pointer_down, [](runtime::ui_input& event) { event.stop(); }, true);
    test.click({40.0f, 40.0f});
    // Stopped on the way down, it never reached the button; a stopped event still lets the button click.
    CHECK(heard.empty());
    CHECK(test.events == std::vector<std::string>{"go click 0"});

    fixture other{nested_document};
    other.instance.listen(
        "go", runtime::ui_input_type::pointer_down, [](runtime::ui_input& event) { event.prevent_default(); });
    other.click({40.0f, 40.0f});
    CHECK(other.events.empty());
    CHECK((other.states("go") & ui::widget_state::pressed) == 0);
}

TEST_CASE("ui events: the target is the topmost widget under the pointer, inside its clip")
{
    fixture test{nested_document};
    test.pointer.move(test.scenes, {550.0f, 20.0f}, drawable);
    CHECK(test.pointer.over() == test.instance.find("wide")->handle());
    // Past the frame's clip the wide child takes nothing; nothing else is there.
    test.pointer.move(test.scenes, {650.0f, 20.0f}, drawable);
    CHECK(test.pointer.over().get() == nullptr);
    test.pointer.move(test.scenes, {350.0f, 250.0f}, drawable);
    CHECK(test.pointer.over() == test.instance.find("outer")->handle());
}

TEST_CASE("ui events: a press captures the pointer, which leaves and drags at the pressed widget")
{
    fixture test{nested_document};
    std::vector<std::string> heard;
    for (const runtime::ui_input_type type : {runtime::ui_input_type::pointer_enter,
                                              runtime::ui_input_type::pointer_leave,
                                              runtime::ui_input_type::drag,
                                              runtime::ui_input_type::pointer_up})
    {
        test.instance.listen("go",
                             type,
                             [&heard](runtime::ui_input& event)
                             { heard.push_back(std::string{runtime::ui_input_name(event.type)}); });
    }
    test.pointer.move(test.scenes, {40.0f, 40.0f}, drawable);
    test.pointer.press(test.scenes, {40.0f, 40.0f}, drawable);
    CHECK(test.pointer.captured() == test.instance.find("go")->handle());
    test.pointer.move(test.scenes, {300.0f, 250.0f}, drawable);
    test.pointer.release(test.scenes, {300.0f, 250.0f}, drawable);
    CHECK(heard == std::vector<std::string>{"pointer_enter", "pointer_leave", "drag", "pointer_up"});
    CHECK(test.pointer.captured().get() == nullptr);
    // Let go away from it, the button does not click.
    CHECK(test.events.empty());
}

TEST_CASE("ui events: a press the UI takes reaches no input action of the game's")
{
    fixture test{nested_document};
    core::event_bus bus;
    core::input input;
    input.init(bus, core::input_settings{});
    input.bind_action("fire", {core::action_binding::from_mouse_button(core::mouse_key_code::left)});
    // The window's points are the drawable's pixels here.
    input.set_pointer_claim([&test](core::mouse_key_code, const math::vec2& position)
                            { return test.pointer.claims(test.scenes, position, drawable); });

    bus.emit<core::mouse_key_down>(core::mouse_key_code::left, 40.0f, 40.0f);
    input.begin_step();
    CHECK_FALSE(input.was_action_pressed("fire"));
    bus.emit<core::mouse_key_up>(core::mouse_key_code::left, 40.0f, 40.0f);
    input.begin_step();
    CHECK_FALSE(input.was_action_released("fire"));

    // A plain panel takes no press; one with a listener of presses does.
    bus.emit<core::mouse_key_down>(core::mouse_key_code::left, 350.0f, 250.0f);
    input.begin_step();
    CHECK(input.was_action_pressed("fire"));
    bus.emit<core::mouse_key_up>(core::mouse_key_code::left, 350.0f, 250.0f);
    test.instance.listen("outer", runtime::ui_input_type::pointer_down, [](runtime::ui_input&) {});
    bus.emit<core::mouse_key_down>(core::mouse_key_code::left, 350.0f, 250.0f);
    input.begin_step();
    CHECK_FALSE(input.was_action_pressed("fire"));
    input.quit();
}

TEST_CASE("ui events: a finger is a pointer of its own")
{
    fixture test{nested_document};
    std::uint64_t finger = 0;
    test.instance.listen(
        "go", runtime::ui_input_type::pointer_down, [&finger](runtime::ui_input& event) { finger = event.pointer; });
    test.pointer.press(test.scenes, {40.0f, 40.0f}, drawable, core::mouse_key_code::left, 4);
    test.pointer.release(test.scenes, {40.0f, 40.0f}, drawable, core::mouse_key_code::left, 4);
    CHECK(finger == 4);
    CHECK(test.events == std::vector<std::string>{"go click 0"});
}

TEST_CASE("ui events: a focused text field hears keys, text and its focus before it edits")
{
    fixture test{text_field_document};
    std::vector<std::string> heard;
    for (const runtime::ui_input_type type : {runtime::ui_input_type::focus,
                                              runtime::ui_input_type::blur,
                                              runtime::ui_input_type::key_down,
                                              runtime::ui_input_type::text,
                                              runtime::ui_input_type::submit,
                                              runtime::ui_input_type::cancel})
    {
        test.instance.listen("player",
                             type,
                             [&heard](runtime::ui_input& event)
                             {
                                 heard.push_back(std::string{runtime::ui_input_name(event.type)});
                                 // Digits are refused.
                                 if (event.type == runtime::ui_input_type::text && event.text == "7")
                                 {
                                     event.prevent_default();
                                 }
                             });
    }
    test.click({50.0f, 26.0f});
    test.pointer.type("a");
    test.pointer.type("7");
    CHECK(test.instance.text("player") == "a");
    test.pointer.key_down(core::key_code::enter);
    test.pointer.key_down(core::key_code::escape);
    CHECK(heard ==
          std::vector<std::string>{"focus", "text", "text", "key_down", "submit", "key_down", "cancel", "blur"});
}

namespace
{
    // A column of buttons, a slider and a row of two buttons below it, the last one sent elsewhere by its style.
    const char* const menu_document = R"({
        "format": "alphaengine.ui", "version": 2,
        "widgets": [
            { "name": "play", "type": "button", "position": [10, 10], "size": [200, 40] },
            { "name": "options", "type": "button", "position": [10, 60], "size": [200, 40] },
            { "name": "volume", "type": "slider", "min": 0, "max": 10, "step": 1, "value": 5,
              "position": [10, 110], "size": [200, 20] },
            { "name": "back", "type": "button", "position": [10, 150], "size": [95, 40],
              "inline_style": "nav-down: #play" },
            { "name": "quit", "type": "button", "position": [115, 150], "size": [95, 40] },
            { "name": "hidden", "type": "button", "position": [10, 200], "size": [200, 40],
              "inline_style": "visibility: hidden" }
        ] })";

    std::string focused_name(fixture& test)
    {
        runtime::node* focused = test.pointer.focused().get();
        for (const auto& [name, handle] : test.instance.widgets)
        {
            if (focused != nullptr && handle.get() == focused)
            {
                return name;
            }
        }
        return {};
    }
} // namespace

TEST_CASE("ui navigation: the focus walks a menu by direction, in the :focus state, and presses what it is on")
{
    fixture test{menu_document};
    CHECK(focused_name(test).empty());
    // The first move focuses the first widget that takes the focus.
    CHECK(test.pointer.navigate(test.scenes, {0.0f, 1.0f}));
    CHECK(focused_name(test) == "play");
    CHECK((test.states("play") & ui::widget_state::focus) != 0);
    test.pointer.navigate(test.scenes, {0.0f, 1.0f});
    CHECK(focused_name(test) == "options");
    CHECK((test.states("play") & ui::widget_state::focus) == 0);
    test.pointer.navigate(test.scenes, {0.0f, 1.0f});
    CHECK(focused_name(test) == "volume");
    // A slider steps its value left and right, and keeps the focus.
    test.pointer.navigate(test.scenes, {1.0f, 0.0f});
    test.pointer.navigate(test.scenes, {1.0f, 0.0f});
    CHECK(test.instance.value("volume") == doctest::Approx(7.0f));
    test.pointer.navigate(test.scenes, {0.0f, 1.0f});
    CHECK(focused_name(test) == "back");
    test.pointer.navigate(test.scenes, {1.0f, 0.0f});
    CHECK(focused_name(test) == "quit");
    // Nothing that takes the focus lies below the quit button: the hidden one does not count.
    CHECK_FALSE(test.pointer.navigate(test.scenes, {0.0f, 1.0f}));
    CHECK(focused_name(test) == "quit");
    // The back button's style sends the focus down to the play button.
    test.pointer.navigate(test.scenes, {-1.0f, 0.0f});
    test.pointer.navigate(test.scenes, {0.0f, 1.0f});
    CHECK(focused_name(test) == "play");

    test.events.clear();
    CHECK(test.pointer.submit());
    CHECK(test.events == std::vector<std::string>{"play click 0"});
}

TEST_CASE("ui navigation: the tab order follows paint order and wraps, and cancel lets the focus go")
{
    fixture test{menu_document};
    test.pointer.focus_next(test.scenes, true);
    CHECK(focused_name(test) == "play");
    test.pointer.focus_next(test.scenes, false);
    CHECK(focused_name(test) == "quit");
    test.pointer.focus_next(test.scenes, true);
    CHECK(focused_name(test) == "play");
    test.pointer.focus_next(test.scenes, true);
    CHECK(focused_name(test) == "options");

    // A listener of the focused widget may refuse a move.
    test.instance.listen(
        "options", runtime::ui_input_type::navigate, [](runtime::ui_input& event) { event.prevent_default(); });
    CHECK(test.pointer.navigate(test.scenes, {0.0f, 1.0f}));
    CHECK(focused_name(test) == "options");

    CHECK(test.pointer.cancel(test.scenes));
    CHECK(focused_name(test).empty());
    CHECK((test.states("options") & ui::widget_state::focus) == 0);
    CHECK_FALSE(test.pointer.submit());
}

TEST_CASE("ui navigation: submit opens a dropdown, navigation reaches its options, and cancel closes it")
{
    fixture test{overlays_document};
    test.pointer.focus(test.instance.find("mode")->handle());
    test.pointer.submit();
    REQUIRE(test.instance.document->find("mode")->open);
    // The options show once the document is restyled, as before the next frame.
    test.frame();
    test.pointer.navigate(test.scenes, {0.0f, 1.0f});
    CHECK(focused_name(test) == "mode/option_0");
    test.pointer.cancel(test.scenes);
    CHECK_FALSE(test.instance.document->find("mode")->open);
    CHECK(focused_name(test) == "mode");
}
