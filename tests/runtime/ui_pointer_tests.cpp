// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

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
