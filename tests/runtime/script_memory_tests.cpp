// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>

#include <runtime/behavior.hpp>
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

namespace
{
    // An engine constructed but not initialised, with its script host and scenes up: enough to run scripted
    // behaviours' hooks, one scene update a frame, followed by the script host's own systems.
    struct engine_fixture
    {
        engine_fixture()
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

        // A node running the script @p source, written to a file of its own.
        runtime::lua_behavior& attach(const std::string& source)
        {
            const std::string path =
                directory.write_file("script" + std::to_string(++scripts) + ".lua", source).string();
            runtime::node& holder = engine.scenes->persistent_scene().create_node("holder");
            return *runtime::add_behavior<runtime::lua_behavior>(holder, *engine.scripts, path);
        }

        void frame()
        {
            engine.scenes->update();
            engine.scenes->apply_deferred();
            engine.systems->run_frame();
        }

        runtime::script_host& host()
        {
            return *engine.scripts;
        }

        runtime::engine engine{runtime::engine_settings{}};
        tests::temporary_directory directory;
        int scripts{0};
    };

    // The blocks the Lua state allocates over @p frames frames, after one frame to let every behaviour start.
    std::uint64_t allocations_over(engine_fixture& fixture, int frames)
    {
        fixture.frame();
        const std::uint64_t before = fixture.host().memory().allocations;
        for (int i = 0; i < frames; ++i)
        {
            fixture.frame();
        }
        return fixture.host().memory().allocations - before;
    }

    // A few blocks a run of frames allocates whatever its scripts do: each collection shrinks the state's call
    // frames, which the next call grows again.
    constexpr std::uint64_t k_bookkeeping = 50;
} // namespace

TEST_CASE("scripting: looking up a function of a usertype, on the type or on a value, allocates nothing")
{
    engine_fixture fixture;
    // Every call is a lookup and a call that returns a number or nothing, so any block it allocates is the
    // lookup's: a function made for the occasion.
    fixture.attach(R"(
local a = vec3(1, 2, 3)
local b = vec2(1, 2)
local m = mat4()
local s = {}
function s:on_update(dt)
    for i = 1, 100 do
        local l = vec3.length(a) + a:length() + a:dot(a) + vec3.distance(a, a) + b:length()
        local f = vec3.cross
        local g = mat4.rotate
        local h = m.inverse
        local node = self.node
        local look = node.look_at
        local add = node.add_component
    end
end
return s
)");
    // Fifty thousand lookups: one block each would be fifty thousand.
    CHECK(allocations_over(fixture, 50) < k_bookkeeping);
}

TEST_CASE("scripting: a vector made in a hook costs its one block, and nothing for the functions it is made with")
{
    engine_fixture fixture;
    fixture.attach(R"(
local a = vec3(1, 0, 0)
local b = vec3(0, 1, 0)
local s = {}
function s:on_update(dt)
    for i = 1, 100 do
        local c = vec3.cross(a, b)
    end
end
return s
)");
    const std::uint64_t allocations = allocations_over(fixture, 50);
    CHECK(allocations >= 50 * 100);
    CHECK(allocations < 50 * 100 + k_bookkeeping);
}

TEST_CASE("scripting: functions of a usertype with the same signature each call their own")
{
    engine_fixture fixture;
    runtime::lua_behavior& behavior = fixture.attach(R"(
local s = { properties = { normalized = 0.0, length = 0.0, distance = 0.0, dot = 0.0 } }
function s:on_start()
    local v = vec3(3, 0, 0)
    self.normalized = vec3.normalize(v).x
    self.length = v:length()
    self.distance = vec3.distance(v, vec3(0, 4, 0))
    self.dot = v:dot(v)
end
return s
)");
    fixture.frame();
    const auto number = [&behavior](const char* name)
    {
        const std::optional<runtime::field_value> value = behavior.property(name);
        REQUIRE(value.has_value());
        REQUIRE(std::holds_alternative<float>(*value));
        return std::get<float>(*value);
    };
    CHECK_FALSE(behavior.has_failed());
    CHECK(number("normalized") == doctest::Approx(1.0f));
    CHECK(number("length") == doctest::Approx(3.0f));
    CHECK(number("distance") == doctest::Approx(5.0f));
    CHECK(number("dot") == doctest::Approx(9.0f));
}

TEST_CASE("scripting: a function of a usertype cannot be replaced through one of its values")
{
    engine_fixture fixture;
    runtime::lua_behavior& behavior = fixture.attach(R"(
local s = { properties = { assigned = true, length = 0.0 } }
function s:on_start()
    local v = vec3(3, 4, 0)
    self.assigned = pcall(function() v.length = 1 end)
    self.length = vec3(0, 0, 2):length()
end
return s
)");
    fixture.frame();
    const std::optional<runtime::field_value> assigned = behavior.property("assigned");
    const std::optional<runtime::field_value> length = behavior.property("length");
    REQUIRE(assigned.has_value());
    REQUIRE(length.has_value());
    REQUIRE(std::holds_alternative<bool>(*assigned));
    REQUIRE(std::holds_alternative<float>(*length));
    CHECK_FALSE(std::get<bool>(*assigned));
    CHECK(std::get<float>(*length) == doctest::Approx(2.0f));
}
