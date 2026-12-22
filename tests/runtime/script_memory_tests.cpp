// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include <core/string_id.hpp>
#include <core/time.hpp>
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
    // behaviours' hooks, one scene update a frame, followed by the script host's own systems (the collector's step).
    struct engine_fixture
    {
        explicit engine_fixture(const runtime::engine_settings& settings = {}) : engine{settings}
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

        // A node of @p scene (the persistent scene by default) running the script @p source, written to a file of
        // its own.
        runtime::lua_behavior& attach(const std::string& source, runtime::scene* scene = nullptr)
        {
            const std::string path =
                directory.write_file("script" + std::to_string(++scripts) + ".lua", source).string();
            runtime::scene& owner = scene != nullptr ? *scene : engine.scenes->persistent_scene();
            runtime::node& holder = owner.create_node("holder");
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

        runtime::engine engine;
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

    // The bytes the Lua state holds once every collectable object is gone: two full collections, since a value
    // with a finalizer is freed only by the collection after the one that runs it.
    std::size_t collected_bytes(runtime::script_host& host)
    {
        host.collect_garbage();
        host.collect_garbage();
        return host.memory().bytes;
    }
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

TEST_CASE("scripting: a script that makes garbage every frame leaks nothing, and the state stays small between "
          "collections")
{
    engine_fixture fixture;
    // A camera-like script: a vector or two read and made every frame, all of it dropped by the frame's end.
    const runtime::lua_behavior& behavior = fixture.attach(R"(
local up = vec3(0, 0, 1)
local s = {}
function s:on_update(dt)
    local node = self.node
    local forward = node.forward
    local right = vec3.normalize(vec3.cross(forward, up))
    node.position = node.position + right * dt
end
return s
)");
    runtime::script_host& host = fixture.host();
    for (int i = 0; i < 100; ++i)
    {
        fixture.frame();
    }
    const std::size_t floor = collected_bytes(host);
    std::size_t peak = 0;
    for (int i = 0; i < 5000; ++i)
    {
        fixture.frame();
        peak = std::max(peak, host.memory().bytes);
    }
    REQUIRE_FALSE(behavior.has_failed());
    // The collector keeps up with the frames' garbage. A cycle starts once the frames' garbage and steps add up to
    // about what is live, so the headroom is a share of what is live: between 0.57 and 1.26 of it, as a few bytes
    // more or less of live state move the point in the frame where a cycle starts. One that starts in the
    // allocation of a value with a finalizer sweeps the dead values behind it outside Lua's estimate of what is
    // live, which puts the next cycle off. Paced by the allocations alone, the headroom is three times what is live.
    CHECK(peak < floor + floor * 3 / 2);
    // And none of it stays: what is live after the run is what was live before it.
    CHECK(collected_bytes(host) <= floor + 4 * 1024);
}

TEST_CASE("scripting: a large state that gains a little every frame stays close to what it holds")
{
    engine_fixture fixture;
    // Like the stress demo: a burst at start that keeps a few MiB, then a few vectors a frame. Paced by the
    // allocations alone, the collector would take minutes of frames to finish a cycle over a state this large.
    const runtime::lua_behavior& builder = fixture.attach(R"(
local s = {}
function s:on_start()
    self.kept = {}
    for i = 1, 16384 do
        local made = mat4.translate(vec3(i, i, i)) * mat4.scale(vec3(1, 1, 1))
        self.kept[i] = { a = vec3(i, 0, 0), b = vec3(0, i, 0), name = "cell" .. i }
    end
end
return s
)");
    const runtime::lua_behavior& camera = fixture.attach(R"(
local up = vec3(0, 0, 1)
local s = {}
function s:on_update(dt)
    local node = self.node
    local right = vec3.cross(node.forward, up)
    node.position = node.position + right * dt
end
return s
)");
    runtime::script_host& host = fixture.host();
    constexpr int k_settle = 10000;
    constexpr int k_frames = 10000;
    for (int i = 0; i < k_settle; ++i)
    {
        fixture.frame();
    }
    std::size_t peak = 0;
    for (int i = 0; i < k_frames; ++i)
    {
        fixture.frame();
        peak = std::max(peak, host.memory().bytes);
    }
    REQUIRE_FALSE(builder.has_failed());
    REQUIRE_FALSE(camera.has_failed());
    const std::size_t floor = collected_bytes(host);
    // The start's garbage long gone, and the frames' kept to a cycle's worth: about a quarter of what the
    // scripts hold here (8 MiB on 6), where a collector paced by the allocations alone stands at 17 MiB.
    CHECK(peak < floor + floor / 2);
}

namespace
{
    // Like the stress demo's field: an on_start that keeps a little and drops several MiB, most of it the
    // engine's values (userdata with a finalizer) and the rest tables and strings.
    constexpr const char* k_burst_script = R"(
local s = {}
function s:on_start()
    self.kept = {}
    local dropped = {}
    for i = 1, 40000 do
        local made = mat4.translate(vec3(i, i, i)) * mat4.scale(vec3(1, 1, 1))
        dropped[i] = { a = vec3(i, 0, 0), b = made, name = "cell" .. i }
        if i % 100 == 0 then
            self.kept[#self.kept + 1] = vec3(i, 0, 0)
        end
    end
end
function s:on_update(dt)
    local v = vec3(1, 2, 3) * dt
end
return s
)";

    // The bytes the Lua state holds over the first @p frames frames after loading a scene whose script makes the
    // burst above, then what it holds live.
    struct load_run
    {
        std::vector<std::size_t> bytes;
        std::size_t floor{0};
    };

    load_run run_load(bool collect_after_load, int frames)
    {
        runtime::engine_settings settings;
        settings.scripting.collect_after_load = collect_after_load;
        engine_fixture fixture{settings};
        runtime::scene& level = fixture.engine.scenes->load(core::string_id{"level"});
        const runtime::lua_behavior& behavior = fixture.attach(k_burst_script, &level);
        load_run run;
        for (int i = 0; i < frames; ++i)
        {
            fixture.frame();
            run.bytes.push_back(fixture.host().memory().bytes);
        }
        REQUIRE_FALSE(behavior.has_failed());
        run.floor = collected_bytes(fixture.host());
        return run;
    }
} // namespace

TEST_CASE("scripting: the garbage a loaded scene's on_start makes is collected on the frame after it")
{
    const load_run run = run_load(true, 3);
    // The first frame starts the script, whose burst stays until the frame's end; the next is back at the floor,
    // but for the bookkeeping the floor's further collections shrink (the string table halves once a collection).
    constexpr std::size_t k_margin = 128 * 1024;
    CHECK(run.bytes[0] > run.floor + 8 * 1024 * 1024);
    CHECK(run.bytes[1] <= run.floor + k_margin);
    CHECK(run.bytes[2] <= run.floor + k_margin);
}

TEST_CASE("scripting: with collect_after_load off, a load's garbage is left to the collector's step")
{
    const load_run run = run_load(false, 3);
    CHECK(run.bytes[2] > run.floor + 4 * 1024 * 1024);
}

TEST_CASE("scripting: the collection after a load waits while the game is paused")
{
    engine_fixture fixture;
    runtime::scene& level = fixture.engine.scenes->load(core::string_id{"level"});
    fixture.engine.time->set_paused(true);
    for (int i = 0; i < 3; ++i)
    {
        fixture.frame();
    }
    // The load's collection is still pending after the paused frames: the script attached now starts on the first
    // running frame, which collects what it leaves.
    const runtime::lua_behavior& behavior = fixture.attach(k_burst_script, &level);
    fixture.engine.time->set_paused(false);
    fixture.frame();
    REQUIRE_FALSE(behavior.has_failed());
    const std::size_t after_load = fixture.host().memory().bytes;
    CHECK(after_load <= collected_bytes(fixture.host()) + 128 * 1024);
}
