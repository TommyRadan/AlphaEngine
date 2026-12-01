// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <variant>

#include <runtime/components/behavior_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#include <tests/support/test_support.hpp>

// The Lua API scripts see. Each case writes its scripts to a temporary directory and runs them on a
// runtime::engine constructed without initialising it — no window, GPU device or audio device comes up — with only
// its script host and its scenes brought up; its clock is never ticked, so every delta is zero. A script reports
// what it saw through its declared properties, which the case reads back.

namespace
{
    struct engine_fixture
    {
        explicit engine_fixture(runtime::scripting_settings limits = {}) : engine{settings_with(limits)}
        {
            engine.scripts->init(engine.services());
            engine.scenes->init();
        }

        ~engine_fixture()
        {
            engine.scenes->quit();
            engine.scripts->quit();
        }

        engine_fixture(const engine_fixture&) = delete;
        engine_fixture& operator=(const engine_fixture&) = delete;

        runtime::scene& scene()
        {
            return engine.scenes->persistent_scene();
        }

        // One frame of the scene work, as the scheduler runs it.
        void frame()
        {
            engine.scenes->update();
            engine.scenes->apply_deferred();
            engine.scenes->propagate_transforms();
            runtime::extract_render_proxies(*engine.scenes);
        }

        // A node named @p name running the script @p text, written to the fixture's directory as @p file.
        runtime::lua_behavior* attach(const std::string& name, const std::string& file, const std::string& text)
        {
            const std::string path = directory.write_file(file, text).string();
            runtime::node& owner = scene().create_node(core::string_id{name});
            return runtime::add_behavior<runtime::lua_behavior>(owner, *engine.scripts, path);
        }

        static runtime::engine_settings settings_with(const runtime::scripting_settings& limits)
        {
            runtime::engine_settings settings;
            settings.scripting = limits;
            return settings;
        }

        runtime::engine engine;
        tests::temporary_directory directory;
    };

    // The number property @p name of @p behavior.
    float number(const runtime::lua_behavior& behavior, const char* name)
    {
        const std::optional<runtime::field_value> value = behavior.property(name);
        REQUIRE(value.has_value());
        const float* number = std::get_if<float>(&*value);
        REQUIRE(number != nullptr);
        return *number;
    }
    // The boolean property @p name of @p behavior.
    bool flag(const runtime::lua_behavior& behavior, const char* name)
    {
        const std::optional<runtime::field_value> value = behavior.property(name);
        REQUIRE(value.has_value());
        const bool* held = std::get_if<bool>(&*value);
        REQUIRE(held != nullptr);
        return *held;
    }

    // The string property @p name of @p behavior.
    std::string text(const runtime::lua_behavior& behavior, const char* name)
    {
        const std::optional<runtime::field_value> value = behavior.property(name);
        REQUIRE(value.has_value());
        const std::string* held = std::get_if<std::string>(&*value);
        REQUIRE(held != nullptr);
        return *held;
    }
} // namespace

TEST_CASE("lua: a script runs the hooks it defines and is not stopped by the ones it leaves out")
{
    engine_fixture fixture;
    runtime::lua_behavior* counting = fixture.attach("counting", "counting.lua", R"(
local counting = { properties = { updates = 0 } }
function counting:on_update(dt)
    self.updates = self.updates + 1
end
return counting
)");
    runtime::lua_behavior* idle = fixture.attach("idle", "idle.lua", "return { properties = { value = 1 } }");
    REQUIRE(counting != nullptr);
    REQUIRE(idle != nullptr);

    fixture.frame();
    fixture.frame();
    fixture.frame();

    CHECK(number(*counting, "updates") == doctest::Approx(3.0f));
    CHECK_FALSE(counting->has_failed());
    CHECK(idle->is_loaded());
    CHECK_FALSE(idle->has_failed());
}

TEST_CASE("lua: a hook a class inherits through its metatable runs")
{
    engine_fixture fixture;
    runtime::lua_behavior* derived = fixture.attach("derived", "derived.lua", R"(
local base = {}
function base:on_update(dt)
    self.updates = self.updates + 1
end
local derived = setmetatable({ properties = { updates = 0 } }, { __index = base })
return derived
)");
    REQUIRE(derived != nullptr);

    fixture.frame();

    CHECK(number(*derived, "updates") == doctest::Approx(1.0f));
}

TEST_CASE("lua: a script that runs past its instruction budget is stopped, and the others keep running")
{
    engine_fixture fixture{runtime::scripting_settings{.instruction_budget = 100'000}};
    runtime::lua_behavior* runaway = fixture.attach("runaway", "runaway.lua", R"(
local runaway = {}
function runaway:on_update(dt)
    while true do end
end
return runaway
)");
    runtime::lua_behavior* counting = fixture.attach("counting", "counting.lua", R"(
local counting = { properties = { updates = 0 } }
function counting:on_update(dt)
    for i = 1, 1000 do end
    self.updates = self.updates + 1
end
return counting
)");
    REQUIRE(runaway != nullptr);
    REQUIRE(counting != nullptr);

    fixture.frame();
    fixture.frame();

    CHECK(runaway->has_failed());
    CHECK_FALSE(counting->has_failed());
    CHECK(number(*counting, "updates") == doctest::Approx(2.0f));
}

TEST_CASE("lua: a script whose top-level code never returns does not load")
{
    engine_fixture fixture{runtime::scripting_settings{.instruction_budget = 100'000}};
    runtime::lua_behavior* stuck = fixture.attach("stuck", "stuck.lua", "while true do end\nreturn {}");
    REQUIRE(stuck != nullptr);
    CHECK_FALSE(stuck->is_loaded());
}

TEST_CASE("lua: a script that allocates past the memory limit is stopped, and the others keep running")
{
    engine_fixture fixture{runtime::scripting_settings{.memory_limit_mb = 16}};
    runtime::lua_behavior* hoarder = fixture.attach("hoarder", "hoarder.lua", R"(
local hoarder = {}
function hoarder:on_update(dt)
    local hoard = {}
    for i = 1, 64 do
        hoard[i] = string.rep("x", 1024 * 1024, tostring(i))
    end
    self.hoard = hoard
end
return hoarder
)");
    runtime::lua_behavior* counting = fixture.attach("counting", "counting.lua", R"(
local counting = { properties = { updates = 0 } }
function counting:on_update(dt)
    self.scratch = { 1, 2, 3 }
    self.updates = self.updates + 1
end
return counting
)");
    REQUIRE(hoarder != nullptr);
    REQUIRE(counting != nullptr);

    fixture.frame();
    fixture.frame();

    CHECK(hoarder->has_failed());
    CHECK_FALSE(counting->has_failed());
    CHECK(number(*counting, "updates") == doctest::Approx(2.0f));
}

TEST_CASE("lua: a script reaches neither the file system, the process nor the globals other scripts see")
{
    engine_fixture fixture;
    runtime::lua_behavior* probe = fixture.attach("probe", "probe.lua", R"(
local probe = { properties = { reached = 0, refused = 0 } }
function probe:on_start()
    local reached = 0
    for _, name in ipairs({ "io", "os", "package", "debug", "require", "load", "loadfile", "dofile" }) do
        if _ENV[name] ~= nil then
            reached = reached + 1
        end
    end
    -- _G is the script's own environment, and the environment's metatable is hidden.
    _G.vec3 = nil
    if getmetatable(_ENV) ~= false or getmetatable("") ~= false then
        reached = reached + 1
    end
    self.reached = reached
    if not pcall(collectgarbage, "stop") then
        self.refused = self.refused + 1
    end
    collectgarbage()
end
return probe
)");
    runtime::lua_behavior* other = fixture.attach("other", "other.lua", R"(
local other = { properties = { length = 0 } }
function other:on_update(dt)
    self.length = vec3(3, 4, 0):length()
end
return other
)");
    REQUIRE(probe != nullptr);
    REQUIRE(other != nullptr);

    fixture.frame();

    CHECK_FALSE(probe->has_failed());
    CHECK(number(*probe, "reached") == doctest::Approx(0.0f));
    CHECK(number(*probe, "refused") == doctest::Approx(1.0f));
    CHECK_FALSE(other->has_failed());
    CHECK(number(*other, "length") == doctest::Approx(5.0f));
}

TEST_CASE("lua: a script adds a component with fields, reads and writes them, and removes it")
{
    engine_fixture fixture;
    runtime::lua_behavior* builder = fixture.attach("builder", "builder.lua", R"(
local builder = { properties = { kind = "", range = 0, listed = 0, unknown_field = false, wrong_kind = false,
                                 unknown_type = false, duplicate = false, construct_only = false } }
function builder:on_start()
    local lamp = self.node:scene():create_node("lamp")
    local light = lamp:add_component("light", { kind = "point", color = vec3(1, 0, 0), intensity = 3, range = 7 })
    self.kind = light.kind
    self.range = light.range
    light.intensity = light.intensity + 2
    self.listed = #lamp:components()
    self.unknown_field = not pcall(function() self.node:add_component("light", { brightness = 1 }) end)
    self.wrong_kind = not pcall(function() light.intensity = "bright" end)
    self.unknown_type = not pcall(function() lamp:add_component("no_such_component") end)
    self.duplicate = not pcall(function() lamp:add_component("light") end)
    self.construct_only = not pcall(function() light.kind = "spot" end)
    local spare = self.node:scene():create_node("spare")
    spare:add_component("light", { kind = "ambient" })
    spare:remove_component("light")
end
return builder
)");
    REQUIRE(builder != nullptr);

    fixture.frame();

    CHECK_FALSE(builder->has_failed());
    CHECK(text(*builder, "kind") == "point");
    CHECK(number(*builder, "range") == doctest::Approx(7.0f));
    CHECK(number(*builder, "listed") == doctest::Approx(1.0f));
    for (const char* refused : {"unknown_field", "wrong_kind", "unknown_type", "duplicate", "construct_only"})
    {
        CAPTURE(refused);
        CHECK(flag(*builder, refused));
    }

    runtime::node* lamp = fixture.scene().find(core::string_id{"lamp"});
    REQUIRE(lamp != nullptr);
    const auto* light = lamp->get_component<runtime::light_component>();
    REQUIRE(light != nullptr);
    REQUIRE(light->get() != nullptr);
    CHECK(light->get()->intensity == doctest::Approx(5.0f));

    // Removed from inside the walk, so it went once the walk finished.
    runtime::node* spare = fixture.scene().find(core::string_id{"spare"});
    REQUIRE(spare != nullptr);
    CHECK_FALSE(spare->has_component<runtime::light_component>());
}

TEST_CASE("lua: a component handle reports the end of its component, and using it then is an error")
{
    engine_fixture fixture;
    runtime::lua_behavior* holder = fixture.attach("holder", "holder.lua", R"(
local holder = { properties = { valid_before = false, valid_after = true, refused = false } }
function holder:on_start()
    self.lamp = self.node:scene():create_node("lamp")
    self.light = self.lamp:add_component("light", { kind = "ambient" })
    self.valid_before = self.light:valid()
    self.lamp:remove_component("light")
end
function holder:on_update(dt)
    if self.lamp:get_component("light") == nil then
        self.valid_after = self.light:valid()
        self.refused = not pcall(function() return self.light.intensity end)
    end
end
return holder
)");
    REQUIRE(holder != nullptr);

    fixture.frame();
    fixture.frame();

    CHECK_FALSE(holder->has_failed());
    CHECK(flag(*holder, "valid_before"));
    CHECK_FALSE(flag(*holder, "valid_after"));
    CHECK(flag(*holder, "refused"));
}

TEST_CASE("lua: a script attaches scripts with properties, several to one node, and reaches each one")
{
    engine_fixture fixture;
    fixture.directory.write_file("namer.lua", R"(
local namer = { properties = { label = "unnamed", updates = 0 } }
function namer:on_start()
    self.node.name = self.label
end
function namer:on_update(dt)
    self.updates = self.updates + 1
end
return namer
)");
    fixture.directory.write_file("counter.lua", R"(
local counter = { properties = { updates = 0 } }
function counter:on_update(dt)
    self.updates = self.updates + 1
end
return counter
)");
    const std::string root = fixture.directory.path().generic_string();
    runtime::lua_behavior* spawner = fixture.attach("spawner", "spawner.lua", R"(
local spawner = { properties = { root = "", count = 0, label = "", missing = false, undeclared = false,
                                 wrong_kind = false, namer_updates = 0, counter_updates = 0 } }
function spawner:on_start()
    self.child = self.node:scene():create_node("child")
    self.child:add_script(self.root .. "/namer.lua", { label = "named" })
    self.child:add_script(self.root .. "/counter.lua")
    self.missing = not pcall(function() self.child:add_script(self.root .. "/missing.lua") end)
    self.undeclared = not pcall(function() self.child:add_script(self.root .. "/counter.lua", { speed = 1 }) end)
    self.wrong_kind = not pcall(function() self.child:add_script(self.root .. "/namer.lua", { label = 3 }) end)
end
function spawner:on_update(dt)
    self.count = #self.child:scripts()
    self.label = self.child:script().label
    self.namer_updates = self.child:script(self.root .. "/namer.lua").updates
    self.counter_updates = self.child:script(self.root .. "/counter.lua").updates
end
return spawner
)");
    REQUIRE(spawner != nullptr);
    REQUIRE(spawner->set_property("root", runtime::field_value{root}));

    fixture.frame();
    fixture.frame();
    fixture.frame();

    CHECK_FALSE(spawner->has_failed());
    CHECK(number(*spawner, "count") == doctest::Approx(2.0f));
    CHECK(text(*spawner, "label") == "named");
    CHECK(flag(*spawner, "missing"));
    CHECK(flag(*spawner, "undeclared"));
    CHECK(flag(*spawner, "wrong_kind"));
    // Added during the first frame's walk, the child's scripts first run on the second.
    CHECK(number(*spawner, "namer_updates") >= 1.0f);
    CHECK(number(*spawner, "counter_updates") >= 1.0f);
    CHECK(fixture.scene().find(core::string_id{"named"}) != nullptr);
}
