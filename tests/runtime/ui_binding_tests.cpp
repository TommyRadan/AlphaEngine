// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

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

    // Its fields, as a tool lists them to bind, and a nested object's.
    CHECK(model->fields() == std::vector<std::string>{"volume", "muted", "difficulty", "player", "audio"});
    CHECK(model->fields("audio") == std::vector<std::string>{"master"});
    CHECK(model->fields("volume").empty());
    CHECK(model->fields("nowhere").empty());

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

namespace
{
    struct inventory_item
    {
        std::string id;
        std::string name;
        bool picked{false};
    };

    // A view model of one collection, items, each element's fields reached as "items.<n>.<field>" from 1.
    class inventory_model final : public runtime::ui_view_model
    {
    public:
        std::vector<inventory_item> items;

        std::optional<runtime::ui_value> get(std::string_view path) const override
        {
            const inventory_item* item = nullptr;
            std::string_view field;
            if (!resolve(path, item, field))
            {
                return std::nullopt;
            }
            if (field == "id")
            {
                return runtime::ui_value{item->id};
            }
            if (field == "name")
            {
                return runtime::ui_value{item->name};
            }
            if (field == "picked")
            {
                return runtime::ui_value{item->picked};
            }
            return std::nullopt;
        }

        bool set(std::string_view path, const runtime::ui_value& value) override
        {
            const inventory_item* found = nullptr;
            std::string_view field;
            const bool* flag = std::get_if<bool>(&value);
            if (!resolve(path, found, field) || field != "picked" || flag == nullptr)
            {
                return false;
            }
            const_cast<inventory_item*>(found)->picked = *flag;
            notify(path);
            return true;
        }

        std::optional<std::size_t> count(std::string_view path) const override
        {
            return path == "items" ? std::optional<std::size_t>{items.size()} : std::nullopt;
        }

    private:
        bool resolve(std::string_view path, const inventory_item*& item, std::string_view& field) const
        {
            constexpr std::string_view prefix = "items.";
            if (path.substr(0, prefix.size()) != prefix)
            {
                return false;
            }
            path.remove_prefix(prefix.size());
            const std::size_t dot = path.find('.');
            if (dot == std::string_view::npos)
            {
                return false;
            }
            std::size_t index = 0;
            for (const char digit : path.substr(0, dot))
            {
                index = index * 10 + static_cast<std::size_t>(digit - '0');
            }
            if (index == 0 || index > items.size())
            {
                return false;
            }
            item = &items[index - 1];
            field = path.substr(dot + 1);
            return true;
        }
    };

    const char* const inventory_document = R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "inventory", "type": "group", "position": [0, 0], "size": [300, 400],
          "bind": { "items": { "path": "items", "key": "id" } },
          "children": [
            { "name": "slot", "type": "group", "size": [300, 40], "children": [
                { "name": "pick", "type": "toggle", "size": [20, 20],
                  "bind": { "value": { "path": "picked", "mode": "two_way" } } },
                { "name": "amount", "type": "slider", "size": [100, 20] },
                { "name": "label", "type": "text_field", "size": [100, 20], "bind": { "text": "name" } } ] } ] },
        { "name": "names", "type": "list_view", "position": [400, 0], "size": [200, 100],
          "bind": { "items": "/items" },
          "children": [
            { "name": "line", "type": "text_field", "size": [200, 20], "bind": { "text": "name" } } ] },
        { "name": "after", "type": "button", "position": [0, 500], "size": [100, 40] } ] })";

    struct inventory_fixture
    {
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        std::shared_ptr<inventory_model> model = std::make_shared<inventory_model>();
        runtime::ui_instance instance;

        inventory_fixture()
        {
            scenes.init();
            model->items = {{"a", "Apple"}, {"b", "Bread"}, {"c", "Cheese"}};
            runtime::scene& scene = scenes.persistent_scene();
            runtime::node& holder = scene.create_node(core::string_id{"inventory"});
            instance = runtime::instantiate_ui(scene, &holder, parse(inventory_document));
            instance.set_view_model(model);
            update();
        }

        ~inventory_fixture()
        {
            scenes.quit();
        }

        inventory_fixture(const inventory_fixture&) = delete;
        inventory_fixture& operator=(const inventory_fixture&) = delete;
        inventory_fixture(inventory_fixture&&) = delete;
        inventory_fixture& operator=(inventory_fixture&&) = delete;

        void update()
        {
            instance.document->restyle(nullptr);
            scenes.apply_deferred();
        }

        // The rows the inventory holds, by name, in the document's order.
        std::vector<std::string> rows() const
        {
            const rendering_engine::ui::widget* inventory = ui::find_widget(instance.document->doc, "inventory");
            REQUIRE(inventory != nullptr);
            std::vector<std::string> names;
            for (const rendering_engine::ui::widget& row : inventory->children)
            {
                names.push_back(row.name);
            }
            return names;
        }

        runtime::node_handle node(std::string_view name) const
        {
            const runtime::ui_document_state::widget_entry* entry = instance.document->find(name);
            REQUIRE(entry != nullptr);
            return entry->node;
        }
    };
} // namespace

TEST_CASE("ui binding: a container builds a row per element of its collection from its template")
{
    inventory_fixture f;
    CHECK(f.rows() == std::vector<std::string>{"inventory/a", "inventory/b", "inventory/c"});
    CHECK(f.instance.document->find("slot") == nullptr);
    CHECK(f.instance.text("inventory/b/label") == "Bread");
    CHECK(f.node("inventory/c/pick").get() != nullptr);
    CHECK(f.instance.find("inventory/a/amount") != nullptr);
    // The widgets after the rows keep their place in the document's order.
    CHECK(f.instance.document->widgets.back().name.rfind("after", 0) == 0);

    // A row's two-way binding writes its own element.
    f.instance.click("inventory/b/pick");
    CHECK(f.model->items[1].picked);
    CHECK_FALSE(f.model->items[0].picked);
}

TEST_CASE("ui binding: inserting, removing and reordering elements keeps the other rows and their state")
{
    inventory_fixture f;
    const runtime::node_handle apple = f.node("inventory/a");
    const runtime::node_handle bread = f.node("inventory/b/amount");
    const runtime::node_handle cheese = f.node("inventory/c");
    // State the model does not hold: a slider moved by the player.
    CHECK(f.instance.set_value("inventory/b/amount", 0.75f));

    SUBCASE("insert")
    {
        f.model->items.insert(f.model->items.begin(), inventory_item{"d", "Dates"});
        f.model->notify("items");
        f.update();
        CHECK(f.rows() == std::vector<std::string>{"inventory/d", "inventory/a", "inventory/b", "inventory/c"});
        CHECK(f.node("inventory/a") == apple);
        CHECK(f.node("inventory/b/amount") == bread);
        CHECK(f.instance.value("inventory/b/amount") == doctest::Approx(0.75f));
        CHECK(f.instance.text("inventory/d/label") == "Dates");
        // Each kept row reads its element at its new place.
        f.instance.click("inventory/a/pick");
        CHECK(f.model->items[1].picked);
    }
    SUBCASE("removal")
    {
        f.model->items.erase(f.model->items.begin());
        f.model->notify("items");
        f.update();
        CHECK(f.rows() == std::vector<std::string>{"inventory/b", "inventory/c"});
        CHECK(apple.get() == nullptr);
        CHECK(f.instance.document->find("inventory/a/pick") == nullptr);
        CHECK(f.node("inventory/b/amount") == bread);
        CHECK(f.instance.value("inventory/b/amount") == doctest::Approx(0.75f));
        CHECK(f.node("inventory/c") == cheese);
    }
    SUBCASE("reorder")
    {
        std::swap(f.model->items[0], f.model->items[2]);
        f.model->notify("items");
        f.update();
        CHECK(f.rows() == std::vector<std::string>{"inventory/c", "inventory/b", "inventory/a"});
        CHECK(f.node("inventory/a") == apple);
        CHECK(f.node("inventory/c") == cheese);
        CHECK(f.instance.value("inventory/b/amount") == doctest::Approx(0.75f));
        f.instance.click("inventory/c/pick");
        CHECK(f.model->items[0].picked);
        CHECK(f.model->items[0].id == "c");
    }
    // The live widgets follow the document's order, whatever happened.
    const std::vector<const rendering_engine::ui::widget*> order = ui::document_widgets(f.instance.document->doc);
    REQUIRE(order.size() == f.instance.document->widgets.size());
    for (std::size_t index = 0; index < order.size(); ++index)
    {
        CHECK(order[index]->name == f.instance.document->widgets[index].name);
    }
}

TEST_CASE("ui binding: a list view counts its collection and each row reads the item it shows")
{
    inventory_fixture f;
    const rendering_engine::ui::widget* names = ui::find_widget(f.instance.document->doc, "names");
    REQUIRE(names != nullptr);
    CHECK(names->items.value_or(0) == 3);
    CHECK(f.instance.text("names/row_0") == "Apple");
    CHECK(f.instance.text("names/row_2") == "Cheese");

    f.model->items.push_back({"e", "Eggs"});
    f.model->items[0].name = "Apricot";
    f.model->notify();
    f.update();
    names = ui::find_widget(f.instance.document->doc, "names");
    CHECK(names->items.value_or(0) == 4);
    CHECK(f.instance.text("names/row_0") == "Apricot");
    CHECK(f.instance.text("names/row_3") == "Eggs");
}
