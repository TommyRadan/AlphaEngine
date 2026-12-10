// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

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

        fixture()
        {
            scenes.init();
            runtime::scene& scene = scenes.persistent_scene();
            runtime::node& holder = scene.create_node(core::string_id{"hud"});
            std::string error;
            const std::optional<ui::document> doc = ui::parse_document(widgets_document, error);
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
            for (const char* name : {"ok", "under", "over", "sound", "volume", "off"})
            {
                for (const runtime::ui_event_type type :
                     {runtime::ui_event_type::click, runtime::ui_event_type::value_changed})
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
