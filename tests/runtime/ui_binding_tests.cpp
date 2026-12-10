// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_binding.hpp>
#include <runtime/ui_instance.hpp>

namespace
{
    namespace ui = rendering_engine::ui;

    struct settings_model
    {
        float volume{0.5f};
        bool muted{false};
        int difficulty{1};
        std::string player{"Ada"};
        runtime::object_value audio;
    };

    ui::document parse(const char* text)
    {
        std::string error;
        std::optional<ui::document> doc = ui::parse_document(text, error);
        INFO(error);
        REQUIRE(doc.has_value());
        return std::move(*doc);
    }

    const char* const settings_document = R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "volume", "type": "slider", "position": [10, 10], "size": [200, 20],
          "bind": { "value": { "path": "volume", "mode": "two_way" } } },
        { "name": "mute", "type": "toggle", "position": [10, 40], "size": [20, 20],
          "bind": { "value": { "path": "muted", "mode": "two_way" }, "class": { "path": "muted", "class": "quiet" } } },
        { "name": "panel", "type": "panel", "position": [10, 70], "size": [20, 20],
          "bind": { "visible": { "path": "muted", "invert": true }, "disabled": "muted" } },
        { "name": "name", "type": "text_field", "position": [10, 100], "size": [200, 30],
          "bind": { "text": { "path": "player", "mode": "two_way" } } },
        { "name": "missing", "type": "panel", "position": [10, 140], "size": [20, 20],
          "bind": { "visible": "nowhere" } } ] })";

    struct fixture
    {
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        settings_model data;
        std::shared_ptr<runtime::reflected_view_model> model;
        runtime::ui_instance instance;

        fixture()
        {
            scenes.init();
            data.audio.type = "test_audio";
            data.audio.fields.push_back({"master", runtime::field_value{0.25f}});
            model = runtime::make_view_model(data, "test_settings_model");
            REQUIRE(model != nullptr);
            runtime::scene& scene = scenes.persistent_scene();
            runtime::node& holder = scene.create_node(core::string_id{"settings"});
            instance = runtime::instantiate_ui(scene, &holder, parse(settings_document));
            instance.set_view_model(model);
            instance.document->restyle(nullptr);
        }

        ~fixture()
        {
            scenes.quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;
        fixture(fixture&&) = delete;
        fixture& operator=(fixture&&) = delete;

        runtime::ui_document_state::widget_entry& entry(std::string_view name) const
        {
            runtime::ui_document_state::widget_entry* found = instance.document->find(name);
            REQUIRE(found != nullptr);
            return *found;
        }

        bool has_class(std::string_view name, std::string_view class_name) const
        {
            for (const std::string& held : entry(name).classes)
            {
                if (held == class_name)
                {
                    return true;
                }
            }
            return false;
        }
    };
} // namespace

REFLECT_TYPES()
{
    registry.register_object<settings_model>("test_settings_model")
        .field("volume", &settings_model::volume)
        .field("muted", &settings_model::muted)
        .field("difficulty", &settings_model::difficulty)
        .field("player", &settings_model::player)
        .field("audio", &settings_model::audio);
}

TEST_CASE("ui binding: a format string shows a value with the precision it names")
{
    CHECK(runtime::format_ui_value("", runtime::ui_value{3.0}) == "3");
    CHECK(runtime::format_ui_value("", runtime::ui_value{0.25}) == "0.25");
    CHECK(runtime::format_ui_value("{:.0f}%", runtime::ui_value{62.5}) == "62%");
    CHECK(runtime::format_ui_value("Volume {:.2f}", runtime::ui_value{0.5}) == "Volume 0.50");
    CHECK(runtime::format_ui_value("{:d} lives", runtime::ui_value{2.6}) == "3 lives");
    CHECK(runtime::format_ui_value("Hi, {}!", runtime::ui_value{std::string{"Ada"}}) == "Hi, Ada!");
    CHECK(runtime::format_ui_value("{}", runtime::ui_value{true}) == "true");
    CHECK(runtime::format_ui_value("{", runtime::ui_value{1.0}) == "{");
}

TEST_CASE("ui binding: a reflected view model reads and writes fields by name and nested objects by path")
{
    settings_model data;
    data.audio.type = "test_audio";
    data.audio.fields.push_back({"master", runtime::field_value{0.25f}});
    const std::shared_ptr<runtime::reflected_view_model> model = runtime::make_view_model(data, "test_settings_model");
    REQUIRE(model != nullptr);

    CHECK(model->get("volume") == std::optional<runtime::ui_value>{0.5});
    CHECK(model->get("muted") == std::optional<runtime::ui_value>{false});
    CHECK(model->get("difficulty") == std::optional<runtime::ui_value>{1.0});
    CHECK(model->get("player") == std::optional<runtime::ui_value>{std::string{"Ada"}});
    CHECK(model->get("audio.master") == std::optional<runtime::ui_value>{0.25});
    CHECK_FALSE(model->get("nowhere").has_value());
    CHECK_FALSE(model->get("audio.nowhere").has_value());
    CHECK_FALSE(model->get("volume.inner").has_value());

    const std::uint64_t before = model->revision();
    CHECK(model->set("difficulty", runtime::ui_value{2.6}));
    CHECK(data.difficulty == 3);
    CHECK(model->set("audio.master", runtime::ui_value{0.75}));
    REQUIRE(runtime::find_field(data.audio, "master") != nullptr);
    CHECK(std::get<float>(*runtime::find_field(data.audio, "master")) == doctest::Approx(0.75f));
    CHECK(model->revision() == before + 2);

    // A value of another kind, or a path the model lacks, is refused and notifies nothing.
    CHECK_FALSE(model->set("muted", runtime::ui_value{std::string{"yes"}}));
    CHECK_FALSE(model->set("nowhere", runtime::ui_value{1.0}));
    CHECK(model->revision() == before + 2);

    struct unregistered
    {
    };
    unregistered other;
    CHECK(runtime::make_view_model(other) == nullptr);
    CHECK(runtime::make_view_model(other, "test_settings_model") == nullptr);
}

TEST_CASE("ui binding: one-way bindings apply the model before the layout and again when it notifies")
{
    fixture f;
    CHECK(f.instance.value("volume") == doctest::Approx(0.5f));
    CHECK(f.instance.value("mute") == 0.0f);
    CHECK(f.instance.text("name") == "Ada");
    CHECK_FALSE(f.has_class("mute", "quiet"));
    CHECK((f.entry("panel").states & ui::widget_state::disabled) == 0);
    CHECK(f.entry("panel").style.visible);

    // A change to the object is applied only once its owner notifies.
    f.data.volume = 0.8f;
    f.data.muted = true;
    f.data.player = "Grace";
    f.instance.document->restyle(nullptr);
    CHECK(f.instance.value("volume") == doctest::Approx(0.5f));
    f.model->notify("volume");
    f.instance.document->restyle(nullptr);
    CHECK(f.instance.value("volume") == doctest::Approx(0.8f));
    CHECK(f.instance.value("mute") == 1.0f);
    CHECK(f.instance.text("name") == "Grace");
    CHECK(f.has_class("mute", "quiet"));
    CHECK((f.entry("panel").states & ui::widget_state::disabled) != 0);
    CHECK_FALSE(f.entry("panel").style.visible);

    f.data.muted = false;
    f.model->notify();
    f.instance.document->restyle(nullptr);
    CHECK_FALSE(f.has_class("mute", "quiet"));
    CHECK(f.entry("panel").style.visible);
}

TEST_CASE("ui binding: a two-way binding writes the player's change back, and a one-way one never does")
{
    fixture f;
    std::size_t changes = 0;
    f.instance.on("volume", runtime::ui_event_type::value_changed, [&](const runtime::ui_event&) { ++changes; });

    CHECK(f.instance.set_value("volume", 0.25f));
    CHECK(f.data.volume == doctest::Approx(0.25f));
    CHECK(changes == 1);

    // A toggle writes a flag where the model holds one.
    f.instance.click("mute");
    CHECK(f.data.muted);

    CHECK(f.instance.set_text("name", "Hopper"));
    CHECK(f.data.player == "Hopper");

    // The write notified: the toggle's class binding follows it at the next update.
    f.instance.document->restyle(nullptr);
    CHECK(f.has_class("mute", "quiet"));
    // Applying the model moved nothing the player had set, so no further event was emitted.
    CHECK(changes == 1);
}

TEST_CASE("ui binding: a path the model lacks is reported once, and unbinding stops the updates")
{
    fixture f;
    const runtime::ui_document_state::widget_entry& missing = f.entry("missing");
    CHECK(missing.binding_reported == 1);
    f.model->notify();
    f.instance.document->restyle(nullptr);
    CHECK(missing.binding_reported == 1);

    f.instance.set_view_model(nullptr);
    f.data.volume = 0.9f;
    f.instance.document->restyle(nullptr);
    CHECK(f.instance.value("volume") == doctest::Approx(0.5f));
    // Without a model nothing is written back either.
    CHECK(f.instance.set_value("volume", 0.1f));
    CHECK(f.data.volume == doctest::Approx(0.9f));
}

TEST_CASE("ui binding: a document reads and writes its bind entries")
{
    const ui::document doc = parse(settings_document);
    const ui::widget* mute = ui::find_widget(doc, "mute");
    REQUIRE(mute != nullptr);
    REQUIRE(mute->bindings.size() == 2);
    CHECK(mute->bindings[0].property == "class");
    CHECK(mute->bindings[0].class_name == "quiet");
    CHECK(mute->bindings[1].property == "value");
    CHECK(mute->bindings[1].two_way);

    std::string error;
    const std::optional<ui::document> again = ui::parse_document(ui::serialize_document(doc), error);
    INFO(error);
    REQUIRE(again.has_value());
    CHECK(ui::find_widget(*again, "mute")->bindings == mute->bindings);
    CHECK(ui::find_widget(*again, "panel")->bindings == ui::find_widget(doc, "panel")->bindings);

    const char* const bad[] = {
        R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
            { "name": "a", "type": "panel", "bind": { "colour": "x" } } ] })",
        R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
            { "name": "a", "type": "panel", "bind": { "class": "x" } } ] })",
        R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
            { "name": "a", "type": "panel", "bind": { "text": "" } } ] })",
        R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
            { "name": "a", "type": "panel", "bind": { "value": { "path": "v", "mode": "sideways" } } } ] })",
    };
    for (const char* text : bad)
    {
        CAPTURE(text);
        CHECK_FALSE(ui::parse_document(text, error).has_value());
        CHECK_FALSE(error.empty());
    }
}
