// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <variant>

#include <core/input.hpp>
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
#include <tests/support/test_support.hpp>

// A UI document's animations played from Lua: the engine constructed without init, with its input, its script host
// and its scenes up; the test moves the document's clock as the engine's UI system would.

namespace
{
    const char* const document_text = R"({ "format": "alphaengine.ui", "version": 2,
        "widgets": [ { "name": "menu", "type": "panel", "position": [10, 10], "size": [200, 100] } ] })";

    const char* const animation_text = R"({ "format": "alphaengine.uianim", "version": 1, "animations": [
        { "name": "fade", "tracks": [ { "widget": "menu", "property": "opacity",
            "keys": [ { "time": 0, "value": 0 }, { "time": 1, "value": 1 } ] } ],
          "events": [ { "time": 0.5, "name": "half" } ] } ] })";

    const char* const script_text = R"(
local player = {
    properties = { document = "", animations = "", heard = "", finished = 0, playing = false, missing = true },
}

function player:on_start()
    self.ui = self.node:load_ui(self.document)
    self.ui:load_animations(self.animations)
    self.missing = self.ui:play("nowhere")
    self.ui:play("fade", {
        on_event = function(name) self.heard = self.heard .. name end,
        on_finished = function() self.finished = self.finished + 1 end,
    })
    self.playing = self.ui:is_playing("fade")
end

return player
)";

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

TEST_CASE("ui animation: Lua plays a document's animation loaded from a file and hears its events and its end")
{
    tests::temporary_directory directory;
    runtime::engine engine{runtime::engine_settings{}};
    engine.input->init(*engine.events, core::input_settings{});
    engine.scripts->init(engine.services());
    engine.scenes->init();
    {
        const std::string document = directory.write_file("menu.ui.json", document_text).string();
        const std::string animations = directory.write_file("menu.uianim.json", animation_text).string();
        const std::string script = directory.write_file("player.lua", script_text).string();
        runtime::node& owner = engine.scenes->persistent_scene().create_node(core::string_id{"menu"});
        auto* behavior = runtime::add_behavior<runtime::lua_behavior>(owner, *engine.scripts, script);
        REQUIRE(behavior != nullptr);
        REQUIRE(behavior->set_property("document", runtime::field_value{document}));
        REQUIRE(behavior->set_property("animations", runtime::field_value{animations}));
        engine.scenes->update();
        CHECK_FALSE(property<bool>(*behavior, "missing"));
        CHECK(property<bool>(*behavior, "playing"));

        auto* holder = owner.get_component<runtime::ui_document_component>();
        REQUIRE(holder != nullptr);
        runtime::ui_document_state& state = *holder->documents.front();
        state.tick(0.6f);
        state.restyle(nullptr);
        CHECK(state.find("menu")->style.opacity == doctest::Approx(0.6f));
        CHECK(property<std::string>(*behavior, "heard") == "half");
        state.tick(1.0f);
        CHECK(property<float>(*behavior, "finished") == 1.0f);
    }
    engine.scenes->quit();
    engine.scripts->quit();
    engine.input->quit();
}
