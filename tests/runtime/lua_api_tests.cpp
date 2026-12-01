// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <variant>

#include <runtime/components/behavior_component.hpp>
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
