// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include <core/input.hpp>
#include <rendering_engine/ui/document.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#include <runtime/ui_binding.hpp>
#include <tests/support/test_support.hpp>

// A UI document bound to a Lua view model: the engine constructed without init, with its input, its script host and
// its scenes up, so the document's widgets are nodes without elements and the test drives them through their state.

namespace
{
    const char* const document_text = R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "volume", "type": "slider", "position": [10, 10], "size": [200, 20],
          "bind": { "value": { "path": "volume", "mode": "two_way" } } },
        { "name": "name", "type": "text_field", "position": [10, 40], "size": [200, 30],
          "bind": { "text": { "path": "profile.name", "mode": "two_way" } } },
        { "name": "party", "type": "group", "position": [10, 80], "size": [200, 200],
          "bind": { "items": { "path": "party", "key": "id" } },
          "children": [
            { "name": "member", "type": "text_field", "size": [200, 30], "bind": { "text": "name" } } ] } ] })";

    const char* const script_text = R"(
local binding = {
    properties = { path = "", volume = 0.0, name = "", fields = 0, refused = false, grow = false },
}

function binding:on_start()
    self.model = ui.view_model({
        volume = 0.5,
        profile = { name = "Ada" },
        party = { { id = "k", name = "Knight" }, { id = "m", name = "Mage" } },
        -- Names a path cannot reach: digits alone read as an element's number, a dot splits the path.
        ["7"] = "seven",
        ["a.b"] = 1,
    })
    self.document = self.node:load_ui(self.path)
    self.document:set_view_model(self.model)
    -- A nested table's write notifies as the root's does.
    self.model.profile.name = "Grace"
    for _ in pairs(self.model) do
        self.fields = self.fields + 1
    end
    self.refused = not pcall(function() self.document:set_view_model({}) end)
end

function binding:on_update()
    if self.grow then
        self.grow = false
        table.insert(self.model.party, 1, { id = "r", name = "Rogue" })
    end
    self.volume = self.model.volume
    self.name = self.model.profile.name
end

return binding
)";

    struct engine_fixture
    {
        engine_fixture()
        {
            engine.input->init(*engine.events, core::input_settings{});
            engine.scripts->init(engine.services());
            engine.scenes->init();
        }

        ~engine_fixture()
        {
            engine.scenes->quit();
            engine.scripts->quit();
            engine.input->quit();
        }

        engine_fixture(const engine_fixture&) = delete;
        engine_fixture& operator=(const engine_fixture&) = delete;
        engine_fixture(engine_fixture&&) = delete;
        engine_fixture& operator=(engine_fixture&&) = delete;

        tests::temporary_directory directory;
        runtime::engine engine{runtime::engine_settings{}};
    };

    template<typename T>
    T property(const runtime::lua_behavior& behavior, const char* name)
    {
        const std::optional<runtime::field_value> value = behavior.property(name);
        REQUIRE(value.has_value());
        const T* held = std::get_if<T>(&*value);
        REQUIRE(held != nullptr);
        return *held;
    }
} // namespace

TEST_CASE("ui binding: a Lua view model drives a document's widgets, and their changes write back into it")
{
    engine_fixture f;
    const std::string document = f.directory.write_file("settings.ui.json", document_text).string();
    const std::string script = f.directory.write_file("binding.lua", script_text).string();
    runtime::node& owner = f.engine.scenes->persistent_scene().create_node(core::string_id{"settings"});
    auto* behavior = runtime::add_behavior<runtime::lua_behavior>(owner, *f.engine.scripts, script);
    REQUIRE(behavior != nullptr);
    REQUIRE(behavior->set_property("path", runtime::field_value{document}));

    f.engine.scenes->update();
    f.engine.scenes->apply_deferred();
    CHECK(property<float>(*behavior, "fields") == 5.0f);
    CHECK(property<bool>(*behavior, "refused"));

    // Its fields as a tool lists them: named ones a path reaches, sorted, a collection's elements by number.
    auto* holder_of_model = owner.get_component<runtime::ui_document_component>();
    REQUIRE(holder_of_model != nullptr);
    REQUIRE(holder_of_model->documents.size() == 1);
    const std::shared_ptr<runtime::ui_view_model>& model = holder_of_model->documents.front()->model;
    REQUIRE(model != nullptr);
    CHECK(model->fields() == std::vector<std::string>{"party", "profile", "volume"});
    CHECK(model->fields("profile") == std::vector<std::string>{"name"});
    CHECK(model->fields("party") == std::vector<std::string>{"1", "2"});
    CHECK(model->fields("party.1") == std::vector<std::string>{"id", "name"});
    CHECK(model->fields("volume").empty());

    auto* holder = owner.get_component<runtime::ui_document_component>();
    REQUIRE(holder != nullptr);
    REQUIRE(holder->documents.size() == 1);
    runtime::ui_document_state& state = *holder->documents.front();
    state.restyle(nullptr);
    runtime::ui_document_state::widget_entry* volume = state.find("volume");
    runtime::ui_document_state::widget_entry* name = state.find("name");
    REQUIRE(volume != nullptr);
    REQUIRE(name != nullptr);
    CHECK(state.value(*volume) == doctest::Approx(0.5f));
    CHECK(state.text(*name) == "Grace");

    CHECK(state.text(*state.find("party/k")) == "Knight");
    CHECK(state.text(*state.find("party/m")) == "Mage");
    const runtime::node_handle knight = state.find("party/k")->node;

    CHECK(state.set_value(*volume, 0.75f));
    CHECK(state.set_text(*name, "Hopper"));
    f.engine.scenes->update();
    CHECK(property<float>(*behavior, "volume") == doctest::Approx(0.75f));
    CHECK(property<std::string>(*behavior, "name") == "Hopper");

    // An element inserted at the front through the proxy makes its row ahead of the others, which stay.
    REQUIRE(behavior->set_property("grow", runtime::field_value{true}));
    f.engine.scenes->update();
    state.restyle(nullptr);
    const runtime::ui_document_state::widget_entry* rogue = state.find("party/r");
    REQUIRE(rogue != nullptr);
    CHECK(state.text(*rogue) == "Rogue");
    CHECK(state.find("party/k")->node == knight);
    const rendering_engine::ui::widget* party = rendering_engine::ui::find_widget(state.doc, "party");
    REQUIRE(party != nullptr);
    REQUIRE(party->children.size() == 3);
    CHECK(party->children[0].name == "party/r");
    CHECK(party->children[2].name == "party/m");
}
