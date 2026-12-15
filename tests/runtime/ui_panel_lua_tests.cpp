// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <variant>

#include <core/input.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/ui_panel_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#include <tests/support/test_support.hpp>

// Lua's activation of a world panel: the engine constructed without init, with its input and its script host up, and
// a scene of its services but its device, renderer and asset cache, so the panel builds its widgets alone; a script
// activates the panel, which the test then hides.

TEST_CASE("ui panel: Lua's activate answers whether the panel took the navigation, and active reads a hidden one")
{
    tests::temporary_directory directory;
    runtime::engine engine{runtime::engine_settings{}};
    engine.input->init(*engine.events, core::input_settings{});
    engine.scripts->init(engine.services());
    runtime::engine_services services = engine.services();
    services.gpu = nullptr;
    services.renderer = nullptr;
    services.assets = nullptr;
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world, &services};
    scenes.init();
    {
        const std::string document = directory
                                         .write_file("terminal.ui.json", R"({ "format": "alphaengine.ui",
            "version": 2, "widgets": [ { "name": "open", "type": "button", "text": "Open", "size": [100, 40] } ] })")
                                         .string();
        const std::string script = directory
                                       .write_file("probe.lua", R"(
local probe = { properties = { report = "" } }

function probe:on_update()
    local panel = self.node:find("terminal"):ui_panel()
    self.step = (self.step or 0) + 1
    if self.step == 1 then
        self.report = tostring(panel:activate()) .. " " .. tostring(panel.active)
    else
        self.report = self.report .. " " .. tostring(panel.active) .. " " .. tostring(panel:activate())
    end
end

return probe
)")
                                       .string();
        runtime::scene& scene = scenes.persistent_scene();
        runtime::node& owner = scene.create_node(core::string_id{"driver"});
        runtime::node& terminal = scene.create_node(core::string_id{"terminal"}, &owner);
        runtime::ui_panel_component made;
        made.document = document;
        made.width = 400;
        made.height = 200;
        REQUIRE(terminal.add_component(std::move(made)) != nullptr);
        auto* behavior = runtime::add_behavior<runtime::lua_behavior>(owner, *engine.scripts, script);
        REQUIRE(behavior != nullptr);

        scenes.update();
        scenes.apply_deferred();
        terminal.set_active(false);
        scenes.update();
        const std::optional<runtime::field_value> report = behavior->property("report");
        REQUIRE(report.has_value());
        const std::string* text = std::get_if<std::string>(&*report);
        REQUIRE(text != nullptr);
        // Shown, the panel takes the navigation; hidden, it reads inactive and is not activated again.
        CHECK(*text == "true true false false");
    }
    scenes.quit();
    engine.scripts->quit();
    engine.input->quit();
}
