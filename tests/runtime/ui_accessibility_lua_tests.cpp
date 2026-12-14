// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include <core/input.hpp>
#include <core/string_id.hpp>
#include <runtime/accessibility_bridge.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#include <tests/support/test_support.hpp>

// Lua's read of the accessibility tree: the engine constructed without init, with its input, its script host and its
// scenes up, a script loading a document and reading the tree of the UI shown.

TEST_CASE("ui accessibility: Lua reads the tree of the UI shown")
{
    tests::temporary_directory directory;
    runtime::engine engine{runtime::engine_settings{}};
    engine.input->init(*engine.events, core::input_settings{});
    engine.scripts->init(engine.services());
    engine.scenes->init();
    {
        const std::string document = directory
                                         .write_file("menu.ui.json", R"({ "format": "alphaengine.ui", "version": 2,
            "widgets": [ { "name": "play", "type": "button", "text": "Play", "size": [100, 40] },
                         { "name": "volume", "type": "slider", "accessible_name": "Volume", "value": 0.5,
                           "position": [0, 60], "size": [200, 20] } ] })")
                                         .string();
        const std::string script = directory
                                       .write_file("reader.lua", R"(
local reader = { properties = { path = "", report = "" } }

function reader:on_start()
    self.document = self.node:load_ui(self.path)
end

function reader:on_update()
    local tree = ui.accessibility_tree()
    local play = tree.by_widget.play
    local volume = tree.by_widget.volume
    local again = ui.accessibility_tree()
    self.report = string.format("%d %s %s %s %s %g %d %s %s", #tree.nodes, play.role, play.name, volume.role,
        volume.name, volume.number, #tree.focus_order, tostring(tree.by_id[play.id] ~= nil),
        tostring(again.revision == tree.revision))
end

return reader
)")
                                       .string();
        runtime::node& owner = engine.scenes->persistent_scene().create_node(core::string_id{"menu"});
        auto* behavior = runtime::add_behavior<runtime::lua_behavior>(owner, *engine.scripts, script);
        REQUIRE(behavior != nullptr);
        REQUIRE(behavior->set_property("path", runtime::field_value{document}));
        engine.scenes->update();
        engine.scenes->apply_deferred();
        engine.scenes->update();
        const std::optional<runtime::field_value> report = behavior->property("report");
        REQUIRE(report.has_value());
        const std::string* text = std::get_if<std::string>(&*report);
        REQUIRE(text != nullptr);
        CHECK(*text == "2 button Play slider Volume 0.5 2 true true");
    }
    engine.scenes->quit();
    engine.scripts->quit();
    engine.input->quit();
}

TEST_CASE("ui accessibility: Lua announces through the screen reader's bridges, polite unless asked otherwise")
{
    // A bridge that keeps the announcements it is told.
    class listening_bridge final : public runtime::accessibility_bridge
    {
    public:
        void update(const runtime::accessibility_update& /*update*/) override {}

        void announce(std::string_view text, runtime::accessibility_politeness politeness) override
        {
            heard += std::string{runtime::accessibility_politeness_name(politeness)} + ": " + std::string{text} + ";";
        }

        std::string heard;
    };

    tests::temporary_directory directory;
    runtime::engine engine{runtime::engine_settings{}};
    engine.input->init(*engine.events, core::input_settings{});
    engine.scripts->init(engine.services());
    engine.scenes->init();
    {
        auto bridge = std::make_shared<listening_bridge>();
        engine.accessibility->add_bridge(bridge);
        const std::string script = directory
                                       .write_file("announcer.lua", R"(
local announcer = { properties = { refused = "" } }

function announcer:on_start()
    accessibility.announce("Sound on")
    accessibility.announce("Connection lost", "assertive")
    local ok, message = pcall(accessibility.announce, "Shouted", "loud")
    self.refused = message
end

return announcer
)")
                                       .string();
        runtime::node& owner = engine.scenes->persistent_scene().create_node(core::string_id{"announcer"});
        auto* behavior = runtime::add_behavior<runtime::lua_behavior>(owner, *engine.scripts, script);
        REQUIRE(behavior != nullptr);
        engine.scenes->update();
        engine.accessibility->update(*engine.scenes, nullptr, nullptr, nullptr);
        CHECK(bridge->heard == "polite: Sound on;assertive: Connection lost;");
        const std::optional<runtime::field_value> refused = behavior->property("refused");
        REQUIRE(refused.has_value());
        const std::string* text = std::get_if<std::string>(&*refused);
        REQUIRE(text != nullptr);
        CHECK(text->find("\"polite\" or \"assertive\"") != std::string::npos);
    }
    engine.scenes->quit();
    engine.scripts->quit();
    engine.input->quit();
}
