// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/input.hpp>
#include <core/math/vec2.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_instance.hpp>
#include <runtime/ui_pointer.hpp>
#include <runtime/ui_screens.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    const math::vec2 drawable{1280.0f, 720.0f};

    ui::document parse(const char* text)
    {
        std::string error;
        std::optional<ui::document> doc = ui::parse_document(text, error);
        REQUIRE(doc.has_value());
        return std::move(*doc);
    }

    const char* const hud_document = R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "inventory", "type": "button", "position": [10, 10], "size": [100, 40] } ] })";
    const char* const menu_document = R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "resume", "type": "button", "position": [500, 300], "size": [200, 40] },
        { "name": "quit", "type": "button", "position": [500, 360], "size": [200, 40] } ] })";
    const char* const toast_document = R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "dismiss", "type": "button", "position": [1000, 10], "size": [100, 40] } ] })";

    // A scene manager of no engine, its documents' panels given elements on the null device, with a pointer, an
    // input and the screen stack over them.
    struct fixture
    {
        rendering_engine::gpu::backend::null::null_device device;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        core::event_bus bus;
        core::input input;
        runtime::ui_pointer pointer;
        runtime::ui_screens screens;
        runtime::ui_instance hud;
        std::vector<std::string> clicks;

        fixture()
        {
            scenes.init();
            input.init(bus, core::input_settings{});
            input.bind_action("fire", {core::action_binding::from_key(core::key_code::space)});
            runtime::scene& scene = scenes.persistent_scene();
            runtime::node& holder = scene.create_node(core::string_id{"hud"});
            hud = runtime::instantiate_ui(scene, &holder, parse(hud_document));
            draw(hud);
            screens.attach(scene, &pointer, &input);
        }

        ~fixture()
        {
            screens.detach();
            input.quit();
            scenes.quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;

        // Gives each widget a panel at its rect, as a running engine's instantiation does, and records its clicks.
        void draw(runtime::ui_instance& instance)
        {
            for (const runtime::ui_document_state::widget_entry& entry : instance.document->widgets)
            {
                if (entry.kind == ui::widget_kind::label)
                {
                    continue;
                }
                auto panel = std::make_unique<ui::panel>(device, nullptr, math::vec2{0.0f, 0.0f});
                panel->set_rect(entry.rect);
                entry.node.get()->add_component(runtime::ui_element_component{std::move(panel)});
                instance.on(entry.name,
                            runtime::ui_event_type::click,
                            [this](const runtime::ui_event& event) { clicks.push_back(event.widget); });
            }
            instance.document->restyle(nullptr, true);
        }

        std::shared_ptr<runtime::ui_instance> push(const char* text, bool modal)
        {
            std::shared_ptr<runtime::ui_instance> instance = screens.push(parse(text), modal);
            REQUIRE(instance != nullptr);
            draw(*instance);
            return instance;
        }

        void click(const math::vec2& point)
        {
            pointer.press(scenes, point, drawable);
            pointer.release(scenes, point, drawable);
        }
    };
} // namespace

TEST_CASE("ui screens: only the top modal screen and the overlays over it take input")
{
    fixture test;
    test.click({50.0f, 30.0f});
    CHECK(test.clicks == std::vector<std::string>{"inventory"});

    const std::shared_ptr<runtime::ui_instance> menu = test.push(menu_document, true);
    CHECK(test.screens.size() == 1);
    test.clicks.clear();
    // The HUD under the menu takes nothing, nor claims the press from the game.
    test.click({50.0f, 30.0f});
    CHECK(test.clicks.empty());
    CHECK_FALSE(test.pointer.claims(test.scenes, {50.0f, 30.0f}, drawable));
    test.click({600.0f, 320.0f});
    CHECK(test.clicks == std::vector<std::string>{"resume"});
    // The focus walks the menu alone.
    test.pointer.focus_next(test.scenes, true);
    CHECK(test.pointer.focused() == menu->find("resume")->handle());
    test.pointer.focus_next(test.scenes, true);
    CHECK(test.pointer.focused() == menu->find("quit")->handle());
    test.pointer.focus_next(test.scenes, true);
    CHECK(test.pointer.focused() == menu->find("resume")->handle());

    // An overlay over the menu takes input with it.
    test.push(toast_document, false);
    test.clicks.clear();
    test.click({1050.0f, 30.0f});
    test.click({600.0f, 380.0f});
    CHECK(test.clicks == std::vector<std::string>{"dismiss", "quit"});

    // With both popped, the HUD takes input again.
    CHECK(test.screens.pop());
    CHECK(test.screens.pop());
    CHECK_FALSE(test.screens.pop());
    test.clicks.clear();
    test.click({50.0f, 30.0f});
    CHECK(test.clicks == std::vector<std::string>{"inventory"});
}

TEST_CASE("ui screens: a modal screen puts the focus away and gives it back when it is popped")
{
    fixture test;
    test.pointer.focus(test.hud.find("inventory")->handle());
    test.push(menu_document, true);
    CHECK(test.pointer.focused().get() == nullptr);
    test.pointer.navigate(test.scenes, {0.0f, 1.0f});
    CHECK(test.pointer.focused().get() != nullptr);
    test.screens.pop();
    CHECK(test.pointer.focused() == test.hud.find("inventory")->handle());
    CHECK((test.hud.states("inventory") & ui::widget_state::focus) != 0);
}

TEST_CASE("ui screens: the game's actions are held under a modal screen, but not under an overlay")
{
    fixture test;
    test.push(menu_document, true);
    test.bus.emit<core::key_down>(core::key_code::space);
    test.input.begin_step();
    CHECK_FALSE(test.input.was_action_pressed("fire"));
    test.bus.emit<core::key_up>(core::key_code::space);
    test.input.begin_step();

    test.screens.pop();
    test.push(toast_document, false);
    test.bus.emit<core::key_down>(core::key_code::space);
    test.input.begin_step();
    CHECK(test.input.was_action_pressed("fire"));
    CHECK(test.input.top_context().empty());
}
