// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include <alpha/config.hpp>
#include <nlohmann/json.hpp>

#include <assets/behavior_tree.hpp>
#include <assets/content_chunks.hpp>
#include <assets/dialogue.hpp>
#include <assets/state_tree.hpp>
#include <assets/string_table.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_attenuation.hpp>
#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/os/os.hpp>
#include <core/settings_registry.hpp>
#include <core/vfs/async_io.hpp>
#include <rendering_engine/camera/lens_settings.hpp>
#include <rendering_engine/lighting/disc_light.hpp>
#include <rendering_engine/lighting/rect_light.hpp>
#include <rendering_engine/lighting/tube_light.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/instanced_mesh.hpp>
#include <rendering_engine/ui/label.hpp>
#include <runtime/ai/perception.hpp>
#include <runtime/ai/smart_objects.hpp>
#include <runtime/ai/utility.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/ik.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/crowd_lane_component.hpp>
#include <runtime/components/decal_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/components/navmesh_component.hpp>
#include <runtime/components/particle_component.hpp>
#include <runtime/components/ragdoll_component.hpp>
#include <runtime/components/reflection_probe_component.hpp>
#include <runtime/components/renderable_component.hpp>
#include <runtime/components/smart_object_component.hpp>
#include <runtime/components/state_tree_component.hpp>
#include <runtime/components/time_of_day_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/content_chunks.hpp>
#include <runtime/crowd/crowd_world.hpp>
#include <runtime/dialogue.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/gameplay/game_framework.hpp>
#include <runtime/localization.hpp>
#include <runtime/navigation/navigation_settings.hpp>
#include <runtime/navigation/navigation_world.hpp>
#if ALPHA_WITH_NETWORKING
#include <runtime/networking.hpp>
#endif
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/physics/ragdoll.hpp>
#include <runtime/reflection.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#include <runtime/scripting/settings_bindings.hpp>
#include <runtime/wind.hpp>
#include <tests/support/test_support.hpp>

// The Lua API scripts see. Each case writes its scripts to a temporary directory and runs them on a
// runtime::engine constructed without initialising it — no window, GPU device or audio device comes up — with only
// its script host and its scenes brought up; its clock is never ticked, so every delta is zero. A script reports
// what it saw through its declared properties, which the case reads back.

namespace
{
    struct engine_fixture
    {
        explicit engine_fixture(runtime::scripting_settings limits = {}, bool with_physics = false)
            : engine{settings_with(limits)}
        {
            if (with_physics)
            {
                engine.physics->init(engine.events.get(), *engine.jobs);
            }
            engine.scripts->init(engine.services());
            engine.scenes->init();
            engine.gameplay->init(engine.services(), {});
        }

        ~engine_fixture()
        {
            engine.gameplay->quit();
            engine.scenes->quit();
            engine.scripts->quit();
            engine.physics->quit();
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

        // @p count fixed steps of the physics world, which hands its contacts to the scripts.
        void step(int count)
        {
            for (int index = 0; index < count; ++index)
            {
                engine.physics->step(1.0 / 64.0);
            }
        }

        // @p count whole fixed steps, as the scheduler's fixed stage runs them (the scripts' fixed hooks, the
        // physics step, the deferred commands), then the simulated nodes moved to where the last one left them.
        void fixed_steps(int count)
        {
            for (int index = 0; index < count; ++index)
            {
                engine.scenes->fixed_update();
                engine.physics->step(1.0 / 64.0);
                engine.scenes->apply_deferred();
            }
            engine.physics->interpolate(1.0f);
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

    // Gives @p owner @p count instances with no material or geometry, as node:add_instances would without a GPU.
    void give_instances(runtime::node& owner, std::uint32_t count)
    {
        owner.add_component(
            runtime::renderable_component{std::make_unique<rendering_engine::instanced_mesh>(nullptr, count)});
    }

    // The instance snapshot of @p owner's instances, as the render extraction last captured it.
    rendering_engine::mesh_instances& captured(runtime::node& owner)
    {
        const auto* drawn = owner.get_component<runtime::renderable_component>();
        REQUIRE(drawn != nullptr);
        rendering_engine::mesh_proxy* proxy = owner.scene()->world()->mesh(drawn->proxy());
        REQUIRE(proxy != nullptr);
        return proxy->instances;
    }

    // Whether @p record holds the identity transform and an opaque white tint, as an instance nothing wrote.
    bool untouched(const rendering_engine::mesh_instance& record)
    {
        const rendering_engine::mesh_instance fresh{};
        for (int element = 0; element < 16; ++element)
        {
            if (record.model.m[element] != fresh.model.m[element])
            {
                return false;
            }
        }
        return record.color.x == 1.0f && record.color.y == 1.0f && record.color.z == 1.0f && record.color.w == 1.0f;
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

TEST_CASE("lua: a script adds each area light and sets its fields")
{
    engine_fixture fixture;
    runtime::lua_behavior* builder = fixture.attach("areas", "areas.lua", R"(
local areas = { properties = { kinds = "", rect_height = 0, disc_radius = 0, tube_length = 0,
                               no_width = false, no_length = false, no_radius = false, no_two_sided = false } }
function areas:on_start()
    local scene = self.node:scene()
    local panel = scene:create_node("panel")
    panel:add_component("light", { kind = "rect", width = 2, height = 0.5, two_sided = true, range = 6 })
    local lamp = scene:create_node("lamp")
    lamp:add_component("light", { kind = "disc", radius = 0.3, range = 5 })
    local neon = scene:create_node("neon")
    neon:add_component("light", { kind = "tube", length = 1.5, radius = 0.02, range = 4 })

    local rect, disc, tube = panel:light(), lamp:light(), neon:light()
    self.kinds = rect.kind .. "," .. disc.kind .. "," .. tube.kind
    rect.height = rect.height * 2
    disc.radius = disc.radius + 0.2
    disc.two_sided = true
    tube.length = tube.length + 0.5
    tube.radius = 0.05
    tube.range = 9
    self.rect_height = rect.height
    self.disc_radius = disc.radius
    self.tube_length = tube.length
    self.no_width = not pcall(function() return disc.width end)
    self.no_length = not pcall(function() rect.length = 1 end)
    self.no_radius = not pcall(function() return rect.radius end)
    self.no_two_sided = not pcall(function() tube.two_sided = true end)
end
return areas
)");
    REQUIRE(builder != nullptr);

    fixture.frame();

    CHECK_FALSE(builder->has_failed());
    CHECK(text(*builder, "kinds") == "rect,disc,tube");
    CHECK(number(*builder, "rect_height") == doctest::Approx(1.0f));
    CHECK(number(*builder, "disc_radius") == doctest::Approx(0.5f));
    CHECK(number(*builder, "tube_length") == doctest::Approx(2.0f));
    for (const char* refused : {"no_width", "no_length", "no_radius", "no_two_sided"})
    {
        CAPTURE(refused);
        CHECK(flag(*builder, refused));
    }

    const auto light_of = [&](const char* name) -> const rendering_engine::light*
    {
        runtime::node* owner = fixture.scene().find(core::string_id{name});
        REQUIRE(owner != nullptr);
        const auto* component = owner->get_component<runtime::light_component>();
        REQUIRE(component != nullptr);
        return component->get();
    };
    const auto* rect = dynamic_cast<const rendering_engine::rect_light*>(light_of("panel"));
    REQUIRE(rect != nullptr);
    CHECK(rect->width == doctest::Approx(2.0f));
    CHECK(rect->two_sided);
    CHECK(rect->range == doctest::Approx(6.0f));
    const auto* disc = dynamic_cast<const rendering_engine::disc_light*>(light_of("lamp"));
    REQUIRE(disc != nullptr);
    CHECK(disc->two_sided);
    const auto* tube = dynamic_cast<const rendering_engine::tube_light*>(light_of("neon"));
    REQUIRE(tube != nullptr);
    CHECK(tube->radius == doctest::Approx(0.05f));
    CHECK(tube->range == doctest::Approx(9.0f));
}

TEST_CASE("lua: a script adds a decal and drives it through its handle")
{
    engine_fixture fixture;
    runtime::lua_behavior* painter = fixture.attach("painter", "painter.lua", R"(
local painter = { properties = { order = 0, depth = 0, none = false, bad_map = false, map = "x" } }
function painter:on_start()
    local mark = self.node:scene():create_node("mark")
    self.none = mark:decal() == nil
    mark:add_component("decal", { size = vec3(0.25, 2, 1), sort_order = 4, roughness = 0.2 })
    local decal = mark:decal()
    self.order = decal.sort_order
    self.depth = decal.size.x
    decal.color = vec4(1, 0, 0, 0.5)
    decal.metalness = 1
    decal.angle_fade_end = 85
    decal.fade_distance_end = 30
    decal.sort_order = decal.sort_order + 1
    self.bad_map = not pcall(function() decal.albedo_map = "no/such/texture.png" end)
    self.map = decal.albedo_map
end
return painter
)");
    REQUIRE(painter != nullptr);

    fixture.frame();

    CHECK_FALSE(painter->has_failed());
    CHECK(flag(*painter, "none"));
    CHECK(number(*painter, "order") == doctest::Approx(4.0f));
    CHECK(number(*painter, "depth") == doctest::Approx(0.25f));
    CHECK(flag(*painter, "bad_map"));
    CHECK(text(*painter, "map").empty());

    runtime::node* mark = fixture.scene().find(core::string_id{"mark"});
    REQUIRE(mark != nullptr);
    const auto* decal = mark->get_component<runtime::decal_component>();
    REQUIRE(decal != nullptr);
    const rendering_engine::decal_settings& settings = decal->settings();
    CHECK(settings.sort_order == 5);
    CHECK(settings.roughness == doctest::Approx(0.2f));
    CHECK(settings.metalness == doctest::Approx(1.0f));
    CHECK(settings.color.w == doctest::Approx(0.5f));
    CHECK(settings.angle_fade_end == doctest::Approx(85.0f));
    CHECK(settings.fade_distance_end == doctest::Approx(30.0f));
}

TEST_CASE("lua: a script plays, stops and steers a particle effect through its handle")
{
    engine_fixture fixture;
    fixture.directory.write_file("fire.particles.json", R"({
    "parameters": { "intensity": 1.0, "tint": [1, 1, 1, 1], "target": [0, 0, 2] },
    "emitters": [ { "rate": 100, "bindings": { "rate": "intensity", "color": "tint", "attractor_position": "target" } } ]
})");
    const std::string root = fixture.directory.path().generic_string();
    runtime::lua_behavior* director = fixture.attach("director", "director.lua", R"(
local director = { properties = { root = "", none = false, waiting = false, playing = false, stopped = false,
                                  intensity = 0, target = 0, tint = 0, missing = false, bad_name = false,
                                  bad_kind = false, effect = "" } }
function director:on_start()
    local fire = self.node:scene():create_node("fire")
    self.none = fire:particles() == nil
    fire:add_component("particles", { effect = self.root .. "/fire.particles.json", auto_play = false, seed = 3 })
    local particles = fire:particles()
    self.waiting = not particles:is_playing()
    particles:play()
    self.playing = particles:is_playing()
    particles:set_parameter("intensity", 2.5)
    particles:set_parameter("target", vec3(1, 2, 3))
    particles:set_parameter("tint", vec4(1, 0.5, 0.25, 1))
    self.intensity = particles:parameter("intensity")
    self.target = particles:parameter("target").y
    self.tint = particles:parameter("tint").z
    self.missing = particles:parameter("missing") == nil
    self.bad_name = not pcall(function() particles:set_parameter("missing", 1) end)
    self.bad_kind = not pcall(function() particles:set_parameter("intensity", vec3(1, 1, 1)) end)
    particles:stop()
    self.stopped = not particles:is_playing()
    particles:clear()
    self.effect = particles.effect
end
return director
)");
    REQUIRE(director != nullptr);
    REQUIRE(director->set_property("root", runtime::field_value{root}));

    fixture.frame();

    CHECK_FALSE(director->has_failed());
    CHECK(flag(*director, "none"));
    CHECK(flag(*director, "waiting"));
    CHECK(flag(*director, "playing"));
    CHECK(flag(*director, "stopped"));
    CHECK(number(*director, "intensity") == doctest::Approx(2.5f));
    CHECK(number(*director, "target") == doctest::Approx(2.0f));
    CHECK(number(*director, "tint") == doctest::Approx(0.25f));
    CHECK(flag(*director, "missing"));
    CHECK(flag(*director, "bad_name"));
    CHECK(flag(*director, "bad_kind"));
    CHECK(text(*director, "effect").ends_with("fire.particles.json"));

    runtime::node* fire = fixture.scene().find(core::string_id{"fire"});
    REQUIRE(fire != nullptr);
    const auto* particles = fire->get_component<runtime::particle_component>();
    REQUIRE(particles != nullptr);
    CHECK(particles->seed() == 3);
    CHECK(particles->parameter("target")->z == doctest::Approx(3.0f));
}

TEST_CASE("lua: a script adds a reflection probe and drives it through its handle")
{
    engine_fixture fixture;
    runtime::lua_behavior* builder = fixture.attach("builder", "builder.lua", R"(
local builder = { properties = { none = false, width = 0, bad_capture = false, saved = true, reason = "",
                                 baked = "x" } }
function builder:on_start()
    local room = self.node:scene():create_node("room")
    self.none = room:reflection_probe() == nil
    room:add_component("reflection_probe", { size = vec3(6, 4, 3), priority = 2 })
    local probe = room:reflection_probe()
    self.width = probe.size.x
    probe.blend_distance = 0.75
    probe.intensity = 2
    probe:capture()
    self.bad_capture = not pcall(function() probe.baked_capture = "no/such/room.probe.ktx2" end)
    self.baked = probe.baked_capture
    -- No renderer here, so there is no capture to save.
    self.saved, self.reason = probe:save_capture("room.probe.ktx2")
end
return builder
)");
    REQUIRE(builder != nullptr);

    fixture.frame();

    CHECK_FALSE(builder->has_failed());
    CHECK(flag(*builder, "none"));
    CHECK(number(*builder, "width") == doctest::Approx(6.0f));
    CHECK(flag(*builder, "bad_capture"));
    CHECK(text(*builder, "baked").empty());
    CHECK_FALSE(flag(*builder, "saved"));
    CHECK_FALSE(text(*builder, "reason").empty());

    runtime::node* room = fixture.scene().find(core::string_id{"room"});
    REQUIRE(room != nullptr);
    const auto* probe = room->get_component<runtime::reflection_probe_component>();
    REQUIRE(probe != nullptr);
    CHECK(probe->priority() == 2);
    CHECK(probe->blend_distance() == doctest::Approx(0.75f));
    CHECK(probe->intensity() == doctest::Approx(2.0f));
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

TEST_CASE("lua: a script raycasts and queries overlaps, filtered by layer")
{
    engine_fixture fixture{{}, true};
    runtime::lua_behavior* prober = fixture.attach("prober", "prober.lua", R"(
local prober = { properties = { hit = "", distance = 0, masked = "", missed = false, sphere = 0, box = 0 } }
function prober:on_start()
    local scene = self.node:scene()
    for i, layer in ipairs({ 0, 1 }) do
        local wall = scene:create_node("wall" .. layer)
        wall.position = vec3(3 * i, 0, 0)
        wall:add_component("collider", { shape = "box", fit_to_mesh = false, half_extents = vec3(0.5, 0.5, 0.5),
                                         layer = layer })
    end
end
function prober:on_update(dt)
    local hit = physics.raycast(vec3(0, 0, 0), vec3(1, 0, 0), 20)
    if hit == nil then
        return
    end
    self.hit = hit.node.name
    self.distance = hit.distance
    self.masked = physics.raycast(vec3(0, 0, 0), vec3(1, 0, 0), 20, 1 << 1).node.name
    self.missed = physics.raycast(vec3(0, 0, 0), vec3(0, 1, 0), 20) == nil
    self.sphere = #physics.overlap_sphere(vec3(3, 0, 0), 1)
    self.box = #physics.overlap_box(vec3(4.5, 0, 0), vec3(4, 1, 1))
end
return prober
)");
    REQUIRE(prober != nullptr);

    fixture.frame();
    fixture.step(1);
    fixture.frame();

    CHECK_FALSE(prober->has_failed());
    CHECK(text(*prober, "hit") == "wall0");
    CHECK(number(*prober, "distance") == doctest::Approx(2.5f));
    CHECK(text(*prober, "masked") == "wall1");
    CHECK(flag(*prober, "missed"));
    CHECK(number(*prober, "sphere") == doctest::Approx(1.0f));
    CHECK(number(*prober, "box") == doctest::Approx(2.0f));
}

TEST_CASE("lua: a script casts spheres, boxes and capsules and names layers, filtered by layer")
{
    engine_fixture fixture{{}, true};
    runtime::physics::collision_layers layers;
    layers.set_name(0, "default");
    layers.set_name(1, "debris");
    layers.set_collides(1, 1, false);
    fixture.engine.physics->set_layers(layers);
    runtime::lua_behavior* caster = fixture.attach("caster", "caster.lua", R"(
local caster = { properties = { sphere = "", distance = 0, masked = "", box = "", capsule = "", missed = false,
                                overlap = 0, overlap_masked = 0, debris = -1, unknown = false, mask = 0,
                                debris_meets_debris = true, bad_layer = false } }
function caster:on_start()
    local scene = self.node:scene()
    for i, layer in ipairs({ "default", "debris" }) do
        local wall = scene:create_node(layer)
        wall.position = vec3(3 * i, 0, 0)
        wall:add_component("collider", { shape = "box", fit_to_mesh = false, half_extents = vec3(0.5, 0.5, 0.5),
                                         layer = physics.layer(layer) })
    end
end
function caster:on_update(dt)
    local hit = physics.sphere_cast(vec3(0, 0, 0), 0.25, vec3(1, 0, 0), 20)
    if hit == nil then
        return
    end
    self.sphere = hit.node.name
    self.distance = hit.distance
    self.masked = physics.sphere_cast(vec3(0, 0, 0), 0.25, vec3(1, 0, 0), 20, physics.mask("debris")).node.name
    self.box = physics.box_cast(vec3(0, 0, 0), vec3(0.25, 0.25, 0.25), nil, vec3(1, 0, 0), 20).node.name
    self.capsule = physics.capsule_cast(vec3(0, 0, 2.5), 0.25, 2, quat(), vec3(1, 0, 0), 20).node.name
    self.missed = physics.capsule_cast(vec3(0, 0, 2.5), 0.25, 1, nil, vec3(1, 0, 0), 20) == nil
    self.overlap = #physics.overlap_capsule(vec3(4.5, 0, 0), 0.25, 1.5, quat.from_euler(vec3(0, math.pi / 2, 0)))
    self.overlap_masked = #physics.overlap_capsule(vec3(4.5, 0, 0), 0.25, 1.5,
                                                   quat.from_euler(vec3(0, math.pi / 2, 0)), physics.mask(1))
    self.debris = physics.layer("debris")
    self.unknown = physics.layer("rubble") == nil
    self.mask = physics.mask("default", 1)
    self.debris_meets_debris = physics.layers_collide("debris", "debris")
    self.bad_layer = not pcall(function() physics.mask("rubble") end)
end
return caster
)");
    REQUIRE(caster != nullptr);

    fixture.frame();
    fixture.step(1);
    fixture.frame();

    CHECK_FALSE(caster->has_failed());
    CHECK(text(*caster, "sphere") == "default");
    CHECK(number(*caster, "distance") == doctest::Approx(2.25f).epsilon(0.01));
    CHECK(text(*caster, "masked") == "debris");
    CHECK(text(*caster, "box") == "default");
    CHECK(text(*caster, "capsule") == "default");
    CHECK(flag(*caster, "missed"));
    CHECK(number(*caster, "overlap") == doctest::Approx(2.0f));
    CHECK(number(*caster, "overlap_masked") == doctest::Approx(1.0f));
    CHECK(number(*caster, "debris") == doctest::Approx(1.0f));
    CHECK(flag(*caster, "unknown"));
    CHECK(number(*caster, "mask") == doctest::Approx(3.0f));
    CHECK_FALSE(flag(*caster, "debris_meets_debris"));
    CHECK(flag(*caster, "bad_layer"));
}

TEST_CASE("lua: a script gives a collider a physics material by its path")
{
    engine_fixture fixture{{}, true};
    fixture.directory.write_file("ice.physmat.json", R"({"friction": 0.02, "friction_combine": "minimum"})");
    const std::string root = fixture.directory.path().generic_string();
    runtime::lua_behavior* builder = fixture.attach("builder", "builder.lua", R"(
local builder = { properties = { root = "", material = "", cleared = "" } }
function builder:on_start()
    local floor = self.node:scene():create_node("floor")
    local collider = floor:add_component("collider", { shape = "box", fit_to_mesh = false })
    collider.material = self.root .. "/ice.physmat.json"
    self.material = collider.material
    collider.material = ""
    self.cleared = collider.material
end
return builder
)");
    REQUIRE(builder != nullptr);
    REQUIRE(builder->set_property("root", runtime::field_value{root}));
    fixture.frame();

    CHECK_FALSE(builder->has_failed());
    CHECK(text(*builder, "material").ends_with("ice.physmat.json"));
    CHECK(text(*builder, "cleared").empty());
}

TEST_CASE("lua: scripts hear the collisions and trigger overlaps of their nodes")
{
    engine_fixture fixture{{}, true};
    fixture.directory.write_file("listener.lua", R"(
local listener = { properties = { collisions = 0, triggers = 0, other = "", up = 0 } }
function listener:on_collision_enter(other, point, normal)
    self.collisions = self.collisions + 1
    self.other = other.name
    self.up = normal.z
end
function listener:on_trigger_enter(other)
    self.triggers = self.triggers + 1
    self.other = other.name
end
return listener
)");
    const std::string root = fixture.directory.path().generic_string();
    runtime::lua_behavior* builder = fixture.attach("builder", "builder.lua", R"(
local builder = { properties = { root = "" } }
function builder:on_start()
    local scene = self.node:scene()
    local ground = scene:create_node("ground")
    ground.position = vec3(0, 0, -0.5)
    ground:add_component("collider", { fit_to_mesh = false, half_extents = vec3(10, 10, 0.5) })
    ground:add_script(self.root .. "/listener.lua")

    local box = scene:create_node("box")
    box.position = vec3(0, 0, 1)
    box:add_component("rigidbody", { type = "dynamic" })
    box:add_component("collider", { fit_to_mesh = false, half_extents = vec3(0.25, 0.25, 0.25) })
    box:add_script(self.root .. "/listener.lua")

    local zone = scene:create_node("zone")
    zone.position = vec3(0, 0, 1)
    zone:add_component("collider", { fit_to_mesh = false, half_extents = vec3(1, 1, 1), trigger = true })
    zone:add_script(self.root .. "/listener.lua")
end
return builder
)");
    REQUIRE(builder != nullptr);
    REQUIRE(builder->set_property("root", runtime::field_value{root}));

    fixture.frame();
    fixture.step(120);
    fixture.frame();

    const auto script_on = [&](const char* name) -> runtime::lua_behavior*
    {
        runtime::node* found = fixture.scene().find(core::string_id{name});
        REQUIRE(found != nullptr);
        auto* holder = found->get_component<runtime::behavior_component>();
        REQUIRE(holder != nullptr);
        return holder->get_as<runtime::lua_behavior>();
    };
    runtime::lua_behavior* ground = script_on("ground");
    runtime::lua_behavior* box = script_on("box");
    runtime::lua_behavior* zone = script_on("zone");
    REQUIRE(ground != nullptr);
    REQUIRE(box != nullptr);
    REQUIRE(zone != nullptr);

    CHECK(number(*ground, "collisions") >= 1.0f);
    CHECK(text(*ground, "other") == "box");
    CHECK(number(*ground, "up") > 0.5f);
    CHECK(number(*box, "collisions") >= 1.0f);
    CHECK(number(*box, "up") < -0.5f);
    CHECK(number(*box, "triggers") == doctest::Approx(1.0f));
    CHECK(number(*zone, "triggers") == doctest::Approx(1.0f));
    CHECK(text(*zone, "other") == "box");
}

TEST_CASE("lua: a visual switch's plate opens a visual door, and each graph records the nodes it ran")
{
    engine_fixture fixture{{}, true};
    // The plate: a node entering its trigger whose name is the box's counts a press and emits the event.
    fixture.directory.write_file("plate.vscript.json", R"({
        "format": "alphaengine.visual_script",
        "version": 1,
        "variables": [ { "name": "presses", "type": "number", "default": 0 } ],
        "nodes": [
            { "id": "enter", "type": "on_trigger_enter", "next": { "out": "is_box" } },
            { "id": "box", "type": "constant", "value": "box" },
            { "id": "other_name", "type": "node_name", "inputs": { "node": "enter.other" } },
            { "id": "named", "type": "equal", "inputs": { "a": "other_name", "b": "box" } },
            { "id": "is_box", "type": "branch", "inputs": { "condition": "named" }, "next": { "true": "count" } },
            { "id": "presses", "type": "get_variable", "variable": "presses" },
            { "id": "one_more", "type": "add", "inputs": { "a": "presses", "b": 1 } },
            { "id": "count", "type": "set_variable", "variable": "presses", "inputs": { "value": "one_more" },
              "next": { "out": "toggle" } },
            { "id": "toggle", "type": "emit_event", "event": "door_toggle" }
        ]
    })");
    // The door: the event flips it open, sliding it up by its offset, or shut.
    fixture.directory.write_file("door.vscript.json", R"({
        "format": "alphaengine.visual_script",
        "version": 1,
        "variables": [
            { "name": "open", "type": "bool", "default": false },
            { "name": "offset", "type": "vec3", "default": [0, 0, 3] },
            { "name": "arrived", "type": "bool", "default": false }
        ],
        "nodes": [
            { "id": "listen", "type": "on_event", "event": "door_toggle", "next": { "out": "flip" } },
            { "id": "flip", "type": "flip_flop", "next": { "a": "open_it", "b": "shut_it" } },
            { "id": "open_it", "type": "set_variable", "variable": "open", "inputs": { "value": true },
              "next": { "out": "slide" } },
            { "id": "here", "type": "node_position", "inputs": {} },
            { "id": "offset", "type": "get_variable", "variable": "offset" },
            { "id": "up", "type": "add", "inputs": { "a": "here", "b": "offset" } },
            { "id": "slide", "type": "move_to", "inputs": { "position": "up", "seconds": 0 },
              "next": { "completed": "done" } },
            { "id": "done", "type": "set_variable", "variable": "arrived", "inputs": { "value": true } },
            { "id": "shut_it", "type": "set_variable", "variable": "open", "inputs": { "value": false } }
        ]
    })");
    const std::string root = fixture.directory.path().generic_string();
    runtime::lua_behavior* builder = fixture.attach("builder", "builder.lua", R"(
local builder = { properties = { root = "" } }
function builder:on_start()
    local scene = self.node:scene()
    local ground = scene:create_node("ground")
    ground.position = vec3(0, 0, -0.5)
    ground:add_component("collider", { fit_to_mesh = false, half_extents = vec3(10, 10, 0.5) })

    local plate = scene:create_node("plate")
    plate.position = vec3(0, 0, 0.5)
    plate:add_component("collider", { fit_to_mesh = false, half_extents = vec3(1, 1, 0.5), trigger = true })
    plate:add_script(self.root .. "/plate.vscript.json")

    local box = scene:create_node("box")
    box.position = vec3(0, 0, 2)
    box:add_component("rigidbody", { type = "dynamic" })
    box:add_component("collider", { fit_to_mesh = false, half_extents = vec3(0.25, 0.25, 0.25) })

    local door = scene:create_node("door")
    door.position = vec3(5, 0, 1)
    door:add_script(self.root .. "/door.vscript.json")
end
return builder
)");
    REQUIRE(builder != nullptr);
    REQUIRE(builder->set_property("root", runtime::field_value{root}));

    // The builder's frame makes the nodes, the next starts their scripts (the door listens from its on_start), then
    // the box falls onto the plate, and a last frame carries the door's slide to its end.
    fixture.frame();
    fixture.frame();
    fixture.step(120);
    fixture.frame();

    const auto script_on = [&](const char* name) -> runtime::lua_behavior*
    {
        runtime::node* found = fixture.scene().find(core::string_id{name});
        REQUIRE(found != nullptr);
        auto* holder = found->get_component<runtime::behavior_component>();
        REQUIRE(holder != nullptr);
        return holder->get_as<runtime::lua_behavior>();
    };
    runtime::lua_behavior* plate = script_on("plate");
    runtime::lua_behavior* door = script_on("door");
    REQUIRE(plate != nullptr);
    REQUIRE(door != nullptr);
    CHECK_FALSE(plate->has_failed());
    CHECK_FALSE(door->has_failed());

    CHECK(number(*plate, "presses") == doctest::Approx(1.0f));
    const std::optional<runtime::field_value> open = door->property("open");
    REQUIRE(open.has_value());
    CHECK(std::get<bool>(*open));
    const std::optional<runtime::field_value> arrived = door->property("arrived");
    REQUIRE(arrived.has_value());
    CHECK(std::get<bool>(*arrived));
    runtime::node* door_node = fixture.scene().find(core::string_id{"door"});
    REQUIRE(door_node != nullptr);
    CHECK(door_node->transform.get_position().z == doctest::Approx(4.0f));

    // Each graph's record: the nodes it ran, in order, and none it did not.
    const std::optional<runtime::visual_script_trace> door_trace = door->read_visual_script_trace();
    REQUIRE(door_trace.has_value());
    const auto step_of = [](const runtime::visual_script_trace& trace, const char* id) -> std::uint64_t
    {
        for (const auto& [node, step] : trace.nodes)
        {
            if (node == id)
            {
                return step;
            }
        }
        return 0;
    };
    CHECK(step_of(*door_trace, "listen") > 0);
    CHECK(step_of(*door_trace, "flip") > step_of(*door_trace, "listen"));
    CHECK(step_of(*door_trace, "slide") > step_of(*door_trace, "open_it"));
    CHECK(step_of(*door_trace, "done") > step_of(*door_trace, "slide"));
    CHECK(step_of(*door_trace, "shut_it") == 0);
    CHECK(door_trace->step == step_of(*door_trace, "done"));
    const std::optional<runtime::visual_script_trace> plate_trace = plate->read_visual_script_trace();
    REQUIRE(plate_trace.has_value());
    CHECK(step_of(*plate_trace, "toggle") > step_of(*plate_trace, "enter"));
    // A Lua script has no such record.
    CHECK_FALSE(builder->read_visual_script_trace().has_value());
}

TEST_CASE("lua: a visual script that does not generate is logged with the node at fault and leaves its behaviour idle")
{
    engine_fixture fixture;
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    runtime::lua_behavior* broken = fixture.attach("broken", "broken.vscript.json", R"({
        "format": "alphaengine.visual_script",
        "version": 1,
        "nodes": [ { "id": "start", "type": "on_start", "next": { "out": "missing" } } ]
    })");
    REQUIRE(broken != nullptr);
    fixture.frame();
    CHECK_FALSE(broken->is_loaded());
    CHECK_FALSE(broken->read_visual_script_trace().has_value());
}

TEST_CASE("lua: a script walks a character controller and reads the ground it stands on")
{
    engine_fixture fixture{{}, true};
    runtime::lua_behavior* walker = fixture.attach("walker", "walker.lua", R"(
local walker = { properties = { grounded = false, state = "", ground = "", x = 0, z = 0, speed = 0,
                                 handle_grounded = false } }
function walker:on_start()
    local ground = self.node:scene():create_node("ground")
    ground.position = vec3(0, 0, -0.5)
    ground:add_component("collider", { fit_to_mesh = false, half_extents = vec3(20, 20, 0.5) })
    self.node.position = vec3(0, 0, 0.5)
    self.node:add_component("character_controller", { radius = 0.25, height = 1.5, step_height = 0.3 })
end
function walker:on_fixed_update(dt)
    local character = self.node:character_controller()
    character:move(vec3(2, 0, 5))
    self.grounded = character.grounded
    self.state = character.ground_state
    self.ground = character.ground_node and character.ground_node.name or ""
    self.speed = character.velocity.x
    self.handle_grounded = self.node:get_component("character_controller"):is_grounded()
end
function walker:on_update(dt)
    self.x = self.node.world_position.x
    self.z = self.node.world_position.z
end
return walker
)");
    REQUIRE(walker != nullptr);

    fixture.frame();
    fixture.fixed_steps(120);
    fixture.frame();

    CHECK_FALSE(walker->has_failed());
    CHECK(flag(*walker, "grounded"));
    CHECK(flag(*walker, "handle_grounded"));
    CHECK(text(*walker, "state") == "on_ground");
    CHECK(text(*walker, "ground") == "ground");
    CHECK(number(*walker, "speed") == doctest::Approx(2.0f).epsilon(0.05));
    CHECK(number(*walker, "x") > 2.0f);
    CHECK(number(*walker, "z") == doctest::Approx(0.0f).epsilon(0.05));
}

TEST_CASE("lua: a script hinges a door, drives a platform on a slider and reads where they are")
{
    engine_fixture fixture{{}, true};
    runtime::lua_behavior* builder = fixture.attach("builder", "builder.lua", R"(
local builder = { properties = { door_angle = 0, simulated = false, platform = 0, kind = "", motor = "",
                                 handle_position = 0, connected = "", bad_motor = false } }
function builder:on_start()
    local scene = self.node:scene()
    local post = scene:create_node("post")
    post.position = vec3(0, 0, 1)
    post:add_component("collider", { fit_to_mesh = false, half_extents = vec3(0.05, 0.05, 1) })
    local door = scene:create_node("door")
    door.position = vec3(0.6, 0, 1)
    door:add_component("collider", { fit_to_mesh = false, half_extents = vec3(0.5, 0.05, 0.9) })
    door:add_component("rigidbody", { mass = 20 })
    door:add_component("joint", { type = "hinge", connected = "post", anchor = vec3(-0.55, 0, 0),
                                  limits_enabled = true, limit_min = -90, limit_max = 0,
                                  motor = "velocity", motor_target = -45 })
    local platform = scene:create_node("platform")
    platform.position = vec3(5, 0, 2)
    platform:add_component("collider", { fit_to_mesh = false, half_extents = vec3(1, 1, 0.1) })
    platform:add_component("rigidbody", { mass = 100 })
    platform:add_component("joint", {})
    local slider = platform:joint()
    slider.type = "slider"
    slider.axis = vec3(1, 0, 0)
    slider.normal = vec3(0, 1, 0)
    slider.motor_max_force = 5000
    slider:set_limits(0, 2)
    slider:set_motor("position", 1.5)
    self.bad_motor = not pcall(function() slider.motor = "sideways" end)
end
function builder:on_fixed_update(dt)
    local scene = self.node:scene()
    local hinge = scene:find("door"):joint()
    self.door_angle = hinge.position
    self.simulated = hinge.simulated
    self.kind = hinge.type
    self.motor = hinge.motor
    self.connected = hinge.connected_name
    self.platform = scene:find("platform"):joint().position
    self.handle_position = scene:find("platform"):get_component("joint"):position()
end
return builder
)");
    REQUIRE(builder != nullptr);

    fixture.frame();
    fixture.fixed_steps(180);
    fixture.frame();

    CHECK_FALSE(builder->has_failed());
    CHECK(flag(*builder, "simulated"));
    CHECK(flag(*builder, "bad_motor"));
    CHECK(text(*builder, "kind") == "hinge");
    CHECK(text(*builder, "motor") == "velocity");
    CHECK(text(*builder, "connected") == "post");
    // Turning at 45 degrees a second, it reaches its limit within the three seconds.
    CHECK(number(*builder, "door_angle") == doctest::Approx(-90.0f).epsilon(0.05));
    CHECK(number(*builder, "platform") == doctest::Approx(1.5f).epsilon(0.05));
    CHECK(number(*builder, "handle_position") == doctest::Approx(number(*builder, "platform")));
}

TEST_CASE("lua: a script knocks a ragdoll down, reads where its parts lie and stands it up again")
{
    engine_fixture fixture{{}, true};
    namespace math = core::math;

    runtime::node& floor = fixture.scene().create_node(core::string_id{"floor"});
    floor.transform.set_position(math::vec3{0.0f, 0.0f, -0.5f});
    floor.add_component(runtime::collider_component::box(math::vec3{20.0f, 20.0f, 0.5f}));

    // A figure of hips and a head, standing on +Z, with a ragdoll asset of a part on each.
    std::vector<runtime::animation::skeleton_joint> joints(2);
    joints[0].name = "hips";
    joints[0].bind_pose.translation = math::vec3{0.0f, 0.0f, 1.0f};
    joints[1].name = "head";
    joints[1].parent = 0;
    joints[1].bind_pose.translation = math::vec3{0.0f, 0.0f, 0.6f};
    auto skeleton = std::make_shared<const runtime::animation::skeleton>(std::move(joints));
    runtime::node& figure = fixture.scene().create_node(core::string_id{"figure"});
    runtime::node& hips = fixture.scene().create_node(core::string_id{"hips"}, &figure);
    hips.transform.set_position(math::vec3{0.0f, 0.0f, 1.0f});
    runtime::node& head = fixture.scene().create_node(core::string_id{"head"}, &hips);
    head.transform.set_position(math::vec3{0.0f, 0.0f, 0.6f});
    runtime::animator_component animator{skeleton, {}};
    animator.bind_node(0, hips);
    animator.bind_node(1, head);
    hips.add_component(std::move(animator));
    const std::filesystem::path asset = fixture.directory.write_file("figure.ragdoll.json", R"({
        "forward": [1, 0, 0], "up": [0, 0, 1],
        "parts": [ { "joint": "hips", "shape": "box", "half_extents": [0.15, 0.15, 0.1], "mass": 20 },
                   { "joint": "head", "radius": 0.1, "mass": 10 } ] })");
    hips.add_component(runtime::ragdoll_component{runtime::physics::load_ragdoll(asset)});

    const std::string path = fixture.directory
                                 .write_file("knock.lua", R"(
local knock = { properties = { layer = -1, pinned = false, refused = false, was_simulated = false, mode = "",
                               blend = -1, lying = -1, no_hand = false, recovered = false, after = "",
                               blending = -1, standing = -1, done = -1 } }
function knock:on_start()
    local ragdoll = self.node:find("hips"):ragdoll()
    ragdoll.layer = 2
    self.layer = ragdoll.layer
    ragdoll.pinned = true
    self.pinned = ragdoll.pinned
    ragdoll.pinned = false
    self.refused = not pcall(function() ragdoll.mode = "floppy" end)
    self.steps = 0
end
function knock:on_fixed_update(dt)
    local ragdoll = self.node:find("hips"):ragdoll()
    self.steps = self.steps + 1
    if self.steps == 10 then
        self.was_simulated = ragdoll.simulated
        ragdoll:set_mode("simulated")
        ragdoll:add_impulse(vec3(-12, 0, 0), ragdoll:part_position("head"))
    elseif self.steps == 200 then
        self.mode = ragdoll.mode
        self.blend = ragdoll.blend
        self.lying = ragdoll:part_position("head").z
        self.no_hand = ragdoll:part_position("hand") == nil
        self.recovered = ragdoll:recover(0.5)
        self.after = ragdoll.mode
    elseif self.steps == 216 then
        self.blending = ragdoll.blend
    elseif self.steps == 260 then
        self.done = ragdoll.blend
        self.standing = ragdoll:part_position("head").z
    end
end
return knock
)")
                                 .string();
    runtime::lua_behavior* script = runtime::add_behavior<runtime::lua_behavior>(figure, *fixture.engine.scripts, path);
    REQUIRE(script != nullptr);

    // The engine's fixed stage with the ragdolls' targets and the animators, then a frame posing the model.
    fixture.frame();
    for (int step = 0; step < 270; ++step)
    {
        fixture.engine.scenes->fixed_update();
        runtime::drive_ragdolls(*fixture.engine.scenes, 1.0 / 64.0);
        fixture.engine.physics->step(1.0 / 64.0);
        runtime::advance_animators(*fixture.engine.scenes, nullptr, nullptr, 1.0 / 64.0);
        fixture.engine.scenes->apply_deferred();
        runtime::pose_ragdolls(*fixture.engine.scenes, 1.0);
        hips.get_component<runtime::animator_component>()->apply(1.0);
        fixture.frame();
    }

    CHECK_FALSE(script->has_failed());
    CHECK(number(*script, "layer") == 2.0);
    CHECK(flag(*script, "pinned"));
    CHECK(flag(*script, "refused"));
    CHECK(flag(*script, "was_simulated"));
    CHECK(text(*script, "mode") == "simulated");
    CHECK(number(*script, "blend") == 1.0);
    CHECK(number(*script, "lying") < 0.6);
    CHECK(flag(*script, "no_hand"));
    CHECK(flag(*script, "recovered"));
    CHECK(text(*script, "after") == "kinematic");
    CHECK(number(*script, "blending") == doctest::Approx(0.5).epsilon(0.1));
    CHECK(number(*script, "done") == 0.0);
    CHECK(number(*script, "standing") == doctest::Approx(1.6).epsilon(0.02));
}

TEST_CASE("lua: a script drives a car, steering it, and reads its speed, gear and wheels")
{
    engine_fixture fixture{{}, true};
    runtime::lua_behavior* driver = fixture.attach("driver", "driver.lua", R"(
local driver = { properties = { simulated = false, speed = 0, rpm = 0, gear = 0, wheels = 0, touching = 0,
                                contact = false, steer = 0, ground = "", throttle = 0, steering = 0,
                                bad_wheel = false, axles = 0, torque = 0 } }
function driver:on_start()
    local scene = self.node:scene()
    local ground = scene:create_node("ground")
    ground.position = vec3(0, 0, -0.5)
    ground:add_component("collider", { fit_to_mesh = false, half_extents = vec3(100, 100, 0.5) })
    local car = scene:create_node("car")
    car.position = vec3(-40, 0, 0.9)
    car:add_component("collider", { fit_to_mesh = false, half_extents = vec3(2, 0.9, 0.3) })
    car:add_component("rigidbody", { mass = 1500 })
    local vehicle = car:add_component("vehicle", { max_engine_torque = 600 })
    vehicle:set_input(1, 0.5)
end
function driver:on_fixed_update(dt)
    local vehicle = self.node:scene():find("car"):get_component("vehicle")
    self.simulated = vehicle:is_simulated()
    self.speed = vehicle:forward_speed()
    self.rpm = vehicle:engine_rpm()
    self.gear = vehicle:gear()
    self.wheels = vehicle:wheel_count()
    self.touching = vehicle:wheels_in_contact()
    local wheel = vehicle:wheel(1)
    self.contact = wheel.contact
    self.steer = wheel.steer_angle
    self.ground = wheel.contact_node and wheel.contact_node.name or ""
    local input = vehicle:input()
    self.throttle = input.throttle
    self.steering = input.steering
    self.bad_wheel = not pcall(function() return vehicle:wheel(5) end)
    self.axles = vehicle.axle_count
    self.torque = vehicle.max_engine_torque
end
return driver
)");
    REQUIRE(driver != nullptr);

    fixture.frame();
    fixture.fixed_steps(150);
    fixture.frame();

    CHECK_FALSE(driver->has_failed());
    CHECK(flag(*driver, "simulated"));
    CHECK(number(*driver, "speed") > 3.0f);
    CHECK(number(*driver, "rpm") > 1000.0f);
    CHECK(number(*driver, "gear") >= 1.0f);
    CHECK(number(*driver, "wheels") == 4.0f);
    CHECK(number(*driver, "touching") >= 3.0f);
    CHECK(flag(*driver, "contact"));
    // Steering right turns the front wheels by half their 30 degrees, to the right.
    CHECK(number(*driver, "steer") == doctest::Approx(-15.0f).epsilon(0.01));
    CHECK(text(*driver, "ground") == "ground");
    CHECK(number(*driver, "throttle") == 1.0f);
    CHECK(number(*driver, "steering") == 0.5f);
    CHECK(flag(*driver, "bad_wheel"));
    CHECK(number(*driver, "axles") == 2.0f);
    CHECK(number(*driver, "torque") == 600.0f);
}

TEST_CASE("lua: scripts emit and hear custom events, and a script's subscriptions go with it")
{
    engine_fixture fixture;
    runtime::lua_behavior* listener = fixture.attach("listener", "listener.lua", R"(
local listener = { properties = { heard = 0 } }
function listener:on_start()
    self.subscription = events.on("ping", function(payload)
        self.heard = self.heard + payload.value
        local emitter = self.node:scene():find("emitter")
        emitter:script().relayed = emitter:script().relayed + 1
    end)
end
return listener
)");
    runtime::lua_behavior* emitter = fixture.attach("emitter", "emitter.lua", R"(
local emitter = { properties = { relayed = 0, refused = false } }
function emitter:on_update(dt)
    events.emit("ping", { value = 2 })
    self.refused = not pcall(events.emit, "quit")
end
return emitter
)");
    REQUIRE(listener != nullptr);
    REQUIRE(emitter != nullptr);

    fixture.frame();
    fixture.frame();

    CHECK_FALSE(listener->has_failed());
    CHECK_FALSE(emitter->has_failed());
    CHECK(number(*listener, "heard") == doctest::Approx(4.0f));
    CHECK(number(*emitter, "relayed") == doctest::Approx(2.0f));
    CHECK(flag(*emitter, "refused"));

    // Once the listener's node is gone, so is its subscription.
    fixture.scene().destroy_node(listener->owner());
    fixture.engine.scenes->apply_deferred();
    fixture.frame();
    fixture.frame();
    CHECK_FALSE(emitter->has_failed());
    CHECK(number(*emitter, "relayed") == doctest::Approx(2.0f));
}

TEST_CASE("lua: scripts hear the game suspended and resumed")
{
    engine_fixture fixture;
    runtime::lua_behavior* listener = fixture.attach("listener", "suspension.lua", R"(
local listener = { properties = { heard = "" } }
function listener:on_start()
    events.on("app_suspended", function() self.heard = self.heard .. "suspended," end)
    events.on("app_resumed", function() self.heard = self.heard .. "resumed," end)
end
return listener
)");
    REQUIRE(listener != nullptr);
    fixture.frame();

    fixture.engine.events->emit<core::app_suspended>();
    fixture.engine.events->emit<core::app_resumed>();
    CHECK_FALSE(listener->has_failed());
    CHECK(text(*listener, "heard") == "suspended,resumed,");
}

TEST_CASE("lua: scripts hear the engine's input events")
{
    engine_fixture fixture;
    runtime::lua_behavior* listener = fixture.attach("listener", "listener.lua", R"(
local listener = { properties = { key = "", button = "", quits = 0 } }
function listener:on_start()
    events.on("key_down", function(event) self.key = event.key end)
    events.on("mouse_down", function(event) self.button = event.button end)
    events.on("quit", function() self.quits = self.quits + 1 end)
end
return listener
)");
    REQUIRE(listener != nullptr);
    fixture.frame();

    fixture.engine.events->emit<core::key_down>(core::key_down{core::key_code::space});
    fixture.engine.events->emit<core::mouse_key_down>(core::mouse_key_down{core::mouse_key_code::left, 1.0f, 2.0f});
    fixture.engine.events->emit<core::quit_requested>();

    CHECK_FALSE(listener->has_failed());
    CHECK(text(*listener, "key") == "space");
    CHECK(text(*listener, "button") == "left");
    CHECK(number(*listener, "quits") == doctest::Approx(1.0f));
}

TEST_CASE("lua: a script binds actions and axes from binding strings, and reads the mouse settings")
{
    engine_fixture fixture;
    fixture.engine.input->init(*fixture.engine.events, core::input_settings{});
    runtime::lua_behavior* controls = fixture.attach("controls", "controls.lua", R"(
local controls = { properties = { forward = false, strafe = 0, sensitivity = 0, reversed = true, refused = "" } }
function controls:on_start()
    input.bind_action("forward", { "key:w", "gamepad_axis:left_y-" })
    input.bind_axis("strafe", { "key_pair:a,d", { "gamepad_axis:left_x", dead_zone = 0.2, scale = 2 } })
    self.sensitivity = input.mouse_sensitivity()
    self.reversed = input.mouse_reversed()
    local ok, problem = pcall(input.bind_action, "broken", { "key:no_such_key" })
    self.refused = ok and "" or tostring(problem)
end
function controls:on_update(dt)
    self.forward = input.is_action_down("forward")
    self.strafe = input.get_axis("strafe")
end
return controls
)");
    REQUIRE(controls != nullptr);
    fixture.frame();
    CHECK_FALSE(controls->has_failed());
    CHECK(number(*controls, "sensitivity") == doctest::Approx(core::input_settings{}.mouse_sensitivity));
    CHECK_FALSE(flag(*controls, "reversed"));
    CHECK(text(*controls, "refused").find("key:no_such_key") != std::string::npos);
    CHECK_FALSE(flag(*controls, "forward"));

    fixture.engine.events->emit<core::key_down>(core::key_down{core::key_code::w});
    fixture.engine.events->emit<core::key_down>(core::key_down{core::key_code::a});
    fixture.frame();
    CHECK(flag(*controls, "forward"));
    CHECK(number(*controls, "strafe") == doctest::Approx(-1.0f));
    fixture.engine.input->quit();
}

TEST_CASE("lua: a script presses keys and a virtual gamepad's buttons, taken at the bus's next flush")
{
    engine_fixture fixture;
    fixture.engine.input->init(*fixture.engine.events, core::input_settings{});
    runtime::lua_behavior* player = fixture.attach("player", "player.lua", R"(
local player = { properties = { step = 0, jump = false, device = "", prompt = "", refused = "", missing = true } }
function player:on_start()
    input.bind_action("jump", { "key:space", "gamepad_button:south" })
    local ok, problem = pcall(input.simulate.press, "key:no_such_key")
    self.refused = ok and "" or tostring(problem)
    self.missing = input.simulate.press("gamepad_button:south")
    input.simulate.press("key:space")
end
function player:on_update(dt)
    self.step = self.step + 1
    self.jump = input.is_action_down("jump")
    self.device = input.last_device()
    self.prompt = input.prompt("jump")
    if self.step == 2 then
        input.simulate.release("key:space")
        self.pad = input.simulate.connect_gamepad("playstation")
    elseif self.step == 3 then
        input.simulate.press("gamepad_button:south", self.pad)
    elseif self.step == 4 then
        input.simulate.release("gamepad_button:south", self.pad)
        input.simulate.disconnect_gamepad(self.pad)
    end
end
return player
)");
    REQUIRE(player != nullptr);
    // The engine flushes the bus in the input stage, before the update.
    const auto frame = [&fixture]
    {
        fixture.engine.events->flush();
        fixture.frame();
    };
    frame();
    CHECK_FALSE(player->has_failed());
    CHECK(text(*player, "refused").find("key:no_such_key") != std::string::npos);
    CHECK_FALSE(flag(*player, "missing"));
    CHECK_FALSE(flag(*player, "jump"));
    frame();
    CHECK(flag(*player, "jump"));
    CHECK(text(*player, "prompt") == "key_space");
    frame();
    CHECK_FALSE(flag(*player, "jump"));
    frame();
    CHECK(flag(*player, "jump"));
    CHECK(text(*player, "device") == "gamepad");
    CHECK(text(*player, "prompt") == "playstation_south");
    frame();
    CHECK_FALSE(flag(*player, "jump"));
    fixture.engine.input->quit();
}

TEST_CASE("lua: a script reads, sets and saves the engine's settings, and resets a player's rebinds")
{
    tests::temporary_directory directory;
    engine_fixture fixture;
    fixture.engine.settings->settings_file = directory.path() / "settings.json";
    fixture.engine.input->init(*fixture.engine.events, core::input_settings{});
    runtime::lua_behavior* options = fixture.attach("options", "options.lua", R"(
local options = { properties = { scale = 0, detail = 0, refused = false, unknown = "", hidden = "", saved = false,
                                 untouched = false, rebound = "", reset = "", listening = false } }
local function problem_of(fn, ...)
    local ok, problem = pcall(fn, ...)
    return ok and "" or tostring(problem)
end
function options:on_start()
    assert(settings.set("graphics.render_scale", 0.75))
    assert(settings.set("graphics.lod_error_pixels", 2))
    self.scale = settings.get("graphics.render_scale")
    self.detail = settings.get("graphics.lod_error_pixels")
    self.refused = settings.set("graphics.render_scale", "large")
    self.unknown = problem_of(settings.get, "graphics.no_such_field")
    -- What an options screen does not offer is out of reach, read or written.
    self.hidden = problem_of(settings.get, "networking.key") .. "|"
        .. problem_of(settings.set, "diagnostics.frame_limit", 1) .. "|"
        .. problem_of(settings.set, "graphics.backend", "null") .. "|"
        .. problem_of(settings.set, "scripting.instruction_budget", 1000000000) .. "|"
        .. problem_of(settings.save, "diagnostics") .. "|"
        .. problem_of(settings.save, "no_such_section")
    self.untouched = settings.save("window")
    self.saved = settings.save("graphics")
    input.bind_action("jump", { "key:space" })
    input.player(0):listen("jump", false)
    self.listening = input.player(0):listening()
end
function options:on_update(dt)
    if self.rebound == "" and not input.player(0):listening() then
        self.rebound = input.prompt("jump")
        input.player(0):reset_bindings()
        self.reset = input.prompt("jump")
    end
end
return options
)");
    REQUIRE(options != nullptr);
    fixture.frame();
    CHECK_FALSE(options->has_failed());
    CHECK(flag(*options, "listening"));
    // The next key the player presses rebinds jump; the script then resets it.
    fixture.engine.events->emit<core::key_down>(core::key_down{core::key_code::j});
    fixture.engine.events->emit<core::key_up>(core::key_up{core::key_code::j});
    fixture.frame();
    CHECK_FALSE(options->has_failed());
    CHECK(text(*options, "rebound") == "key_j");
    CHECK(text(*options, "reset") == "key_space");

    CHECK(number(*options, "scale") == doctest::Approx(0.75));
    CHECK(number(*options, "detail") == doctest::Approx(2.0));
    CHECK(fixture.engine.settings->graphics.render_scale == doctest::Approx(0.75f));
    CHECK(fixture.engine.settings->graphics.lod_error_pixels == doctest::Approx(2.0f));
    CHECK_FALSE(flag(*options, "refused"));
    CHECK(text(*options, "unknown").find("graphics.no_such_field") != std::string::npos);
    const std::string hidden = text(*options, "hidden");
    for (const char* refused : {"networking.key",
                                "diagnostics.frame_limit",
                                "graphics.backend",
                                "scripting.instruction_budget",
                                "'diagnostics' is no section",
                                "'no_such_section' is no section"})
    {
        CHECK_MESSAGE(hidden.find(refused) != std::string::npos, refused);
    }
    CHECK(fixture.engine.settings->diagnostics.frame_limit == 0);
    CHECK(flag(*options, "untouched"));
    CHECK(flag(*options, "saved"));
    // Only what the script set is written.
    const nlohmann::json saved = nlohmann::json::parse(tests::read_file(directory.path() / "settings.json"));
    CHECK(saved.size() == 1);
    CHECK(saved["graphics"].size() == 2);
    CHECK(saved["graphics"]["render_scale"].get<double>() == doctest::Approx(0.75));
    CHECK(saved["graphics"]["lod_error_pixels"].get<double>() == doctest::Approx(2.0));
    fixture.engine.input->quit();
}

TEST_CASE("lua: what a script presses is let go of when it goes, and a value that is not finite is refused")
{
    engine_fixture fixture;
    fixture.engine.input->init(*fixture.engine.events, core::input_settings{});
    fixture.engine.input->bind_action("jump",
                                      {core::action_binding::from_key(core::key_code::space),
                                       core::action_binding::from_gamepad_button(core::gamepad_button_code::south)});
    runtime::lua_behavior* director = fixture.attach("director", "director.lua", R"(
local director = { properties = { nan = "" } }
function director:on_start()
    local pad = input.simulate.connect_gamepad("xbox")
    input.simulate.press("gamepad_button:south", pad)
    input.simulate.press("key:space")
    local ok, problem = pcall(input.simulate.mouse_move, 0 / 0, 10)
    self.nan = ok and "" or tostring(problem)
end
return director
)");
    REQUIRE(director != nullptr);
    fixture.frame();
    fixture.engine.events->flush();
    CHECK_FALSE(director->has_failed());
    CHECK(text(*director, "nan").find("not a finite number") != std::string::npos);
    CHECK(fixture.engine.input->is_action_down("jump"));
    CHECK(fixture.engine.input->player_gamepad(0).has_value());

    // The director goes mid-press, as a scene load takes it: the key and the button are let go of, and its pad
    // leaves player 0 for a real one.
    fixture.scene().destroy_node(director->owner());
    fixture.engine.scenes->apply_deferred();
    fixture.engine.events->flush();
    CHECK_FALSE(fixture.engine.input->is_action_down("jump"));
    CHECK_FALSE(fixture.engine.input->player_gamepad(0).has_value());
    fixture.engine.input->quit();
}

TEST_CASE("lua: each setting kept from scripts is one the engine registers")
{
    runtime::engine_settings settings;
    core::settings_registry registry;
    runtime::register_engine_settings(registry, settings);
    for (const std::string_view key : runtime::scripting::script_hidden_settings())
    {
        CHECK_MESSAGE(registry.value(key).has_value(), std::string{key});
    }
}

TEST_CASE("lua: what a script presses is let go of when an error stops it")
{
    engine_fixture fixture;
    fixture.engine.input->init(*fixture.engine.events, core::input_settings{});
    fixture.engine.input->bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    runtime::lua_behavior* faulty = fixture.attach("faulty", "faulty.lua", R"(
local faulty = {}
function faulty:on_start()
    input.simulate.press("key:space")
end
function faulty:on_update(dt)
    error("broken")
end
return faulty
)");
    REQUIRE(faulty != nullptr);
    fixture.frame();
    fixture.engine.events->flush();
    CHECK(faulty->has_failed());
    CHECK_FALSE(fixture.engine.input->is_action_down("jump"));
    fixture.engine.input->quit();
}

TEST_CASE("lua: input.touches lists the fingers of the last frame, and touch can stop driving the mouse")
{
    engine_fixture fixture;
    fixture.engine.input->init(*fixture.engine.events, core::input_settings{});
    runtime::lua_behavior* reader = fixture.attach("reader", "touch_reader.lua", R"(
local reader = { properties = { count = -1, id = 0, x = 0, dy = 0, pressed = false, drives = false } }
function reader:on_update(dt)
    local touches = input.touches()
    self.count = #touches
    if #touches > 0 then
        self.id = touches[1].id
        self.x = touches[1].position.x
        self.dy = touches[1].delta.y
        self.pressed = touches[1].pressed
    end
    input.set_touch_drives_mouse(false)
    self.drives = input.touch_drives_mouse()
end
return reader
)");
    REQUIRE(reader != nullptr);
    fixture.frame();
    CHECK(number(*reader, "count") == doctest::Approx(0.0f));

    fixture.engine.events->emit<core::finger_down>(core::finger_down{4, 30.0f, 40.0f});
    fixture.engine.events->emit<core::finger_motion>(core::finger_motion{4, 30.0f, 45.0f, 0.0f, 5.0f});
    fixture.engine.input->end_frame();
    fixture.frame();
    CHECK_FALSE(reader->has_failed());
    CHECK(number(*reader, "count") == doctest::Approx(1.0f));
    CHECK(number(*reader, "id") == doctest::Approx(4.0f));
    CHECK(number(*reader, "x") == doctest::Approx(30.0f));
    CHECK(number(*reader, "dy") == doctest::Approx(5.0f));
    CHECK(flag(*reader, "pressed"));
    CHECK_FALSE(flag(*reader, "drives"));
    CHECK_FALSE(fixture.engine.input->touch_drives_mouse());
    fixture.engine.input->quit();
}

TEST_CASE("lua: the window table reads off without a window, and scripts hear fullscreen and the pointer lock")
{
    engine_fixture fixture;
    runtime::lua_behavior* listener = fixture.attach("listener", "window_events.lua", R"(
local listener = { properties = { heard = "", fullscreen = true, relative = true } }
function listener:on_start()
    window.set_fullscreen(true)
    window.set_relative_mouse(true)
    self.fullscreen = window.fullscreen()
    self.relative = window.relative_mouse()
    events.on("fullscreen_changed", function(event) self.heard = self.heard .. tostring(event.fullscreen) .. "," end)
    events.on("pointer_lock_lost", function() self.heard = self.heard .. "lost," end)
end
return listener
)");
    REQUIRE(listener != nullptr);
    fixture.frame();
    CHECK_FALSE(listener->has_failed());
    CHECK_FALSE(flag(*listener, "fullscreen"));
    CHECK_FALSE(flag(*listener, "relative"));

    fixture.engine.events->emit<core::window_fullscreen>(core::window_fullscreen{true});
    fixture.engine.events->emit<core::pointer_lock_lost>();
    fixture.engine.events->emit<core::window_fullscreen>(core::window_fullscreen{false});
    CHECK(text(*listener, "heard") == "true,lost,false,");
}

TEST_CASE("lua: engine.quit asks the engine to quit")
{
    engine_fixture fixture;
    int quits = 0;
    core::subscription heard =
        fixture.engine.events->subscribe<core::quit_requested>([&quits](const core::quit_requested&) { ++quits; });
    runtime::lua_behavior* quitter = fixture.attach("quitter", "quitter.lua", R"(
local quitter = {}
function quitter:on_start()
    engine.quit()
end
return quitter
)");
    REQUIRE(quitter != nullptr);
    fixture.frame();
    fixture.engine.events->flush();
    CHECK_FALSE(quitter->has_failed());
    CHECK(quits == 1);
}

TEST_CASE("lua: audio.unlocked reads the output plays, and scripts hear audio_unlocked")
{
    engine_fixture fixture;
    runtime::lua_behavior* listener = fixture.attach("listener", "audio_unlock.lua", R"(
local listener = { properties = { unlocked = false, heard = 0 } }
function listener:on_start()
    self.unlocked = audio.unlocked()
    events.on("audio_unlocked", function() self.heard = self.heard + 1 end)
end
return listener
)");
    REQUIRE(listener != nullptr);
    fixture.frame();
    CHECK_FALSE(listener->has_failed());
    // Outside a browser the output is never held back.
    CHECK(flag(*listener, "unlocked"));

    fixture.engine.events->emit<core::audio_unlocked>();
    CHECK(number(*listener, "heard") == doctest::Approx(1.0f));
}

TEST_CASE("lua: engine.quit asks the engine to quit")
{
    engine_fixture fixture;
    int quits = 0;
    core::subscription heard =
        fixture.engine.events->subscribe<core::quit_requested>([&quits](const core::quit_requested&) { ++quits; });
    runtime::lua_behavior* quitter = fixture.attach("quitter", "quitter.lua", R"(
local quitter = {}
function quitter:on_start()
    engine.quit()
end
return quitter
)");
    REQUIRE(quitter != nullptr);
    fixture.frame();
    fixture.engine.events->flush();
    CHECK_FALSE(quitter->has_failed());
    CHECK(quits == 1);
}

TEST_CASE("lua: engine.environment reads the engine's own variables and nothing else")
{
    const tests::scoped_environment_variable model{"ALPHAENGINE_TEST_MODEL", std::string{"models/x.glb"}};
    const tests::scoped_environment_variable empty{"ALPHAENGINE_TEST_EMPTY", std::string{}};
    engine_fixture fixture;
    runtime::lua_behavior* reader = fixture.attach("reader", "reader.lua", R"(
local reader = { properties = { model = "", empty = "", other = "" } }
function reader:on_start()
    self.model = engine.environment("ALPHAENGINE_TEST_MODEL") or "nil"
    self.empty = engine.environment("ALPHAENGINE_TEST_EMPTY") or "nil"
    local ok, problem = pcall(engine.environment, "HOME")
    self.other = ok and "read" or tostring(problem)
end
return reader
)");
    REQUIRE(reader != nullptr);
    fixture.frame();
    CHECK_FALSE(reader->has_failed());
    CHECK(text(*reader, "model") == "models/x.glb");
    CHECK(text(*reader, "empty") == "nil");
    CHECK(text(*reader, "other").find("start with ALPHAENGINE_") != std::string::npos);
}

TEST_CASE("lua: a model must exist, and spawns only from a hook of a running engine")
{
    engine_fixture fixture;
    const std::string model = fixture.directory.write_file("box.gltf", "{}").string();
    runtime::lua_behavior* spawner = fixture.attach("spawner", "spawner.lua", R"(
local spawner = { properties = { model = "", missing = "", kind = "", spawn = "" } }
local function problem(f, ...)
    local ok, message = pcall(f, ...)
    return ok and "" or tostring(message)
end
function spawner:on_start()
    self.missing = problem(assets.model, "no/such/model.glb")
    local handle = assets.model(self.model)
    self.kind = handle.kind
    self.spawn = problem(self.node.add_model, self.node, handle)
end
return spawner
)");
    REQUIRE(spawner != nullptr);
    REQUIRE(spawner->set_property("model", runtime::field_value{model}));
    fixture.frame();
    CHECK_FALSE(spawner->has_failed());
    CHECK(text(*spawner, "missing").find("there is no model file") != std::string::npos);
    CHECK(text(*spawner, "kind") == "model");
    CHECK(text(*spawner, "spawn").find("models need a running renderer") != std::string::npos);
}

TEST_CASE("lua: a subscription made outside a hook is an error")
{
    engine_fixture fixture;
    runtime::lua_behavior* early = fixture.attach("early", "early.lua", R"(
events.on("ping", function() end)
return {}
)");
    REQUIRE(early != nullptr);
    CHECK_FALSE(early->is_loaded());
}

TEST_CASE("lua: a node without a widget has no ui, and a widget needs a running renderer")
{
    engine_fixture fixture;
    runtime::lua_behavior* builder = fixture.attach("builder", "builder.lua", R"(
local builder = { properties = { none = false, refused = "" } }
function builder:on_start()
    self.none = self.node:ui() == nil
    local ok, message = pcall(function() self.node:add_panel({ size = vec2(10, 10) }) end)
    if not ok then
        self.refused = message
    end
end
return builder
)");
    REQUIRE(builder != nullptr);

    fixture.frame();

    CHECK_FALSE(builder->has_failed());
    CHECK(flag(*builder, "none"));
    // The engine was never brought up, so there is no renderer to draw a widget through.
    CHECK(text(*builder, "refused").find("cannot draw UI") != std::string::npos);
}

namespace
{
    // A tenth of a second of 16-bit mono silence as a WAV file's bytes.
    std::string silent_wav()
    {
        constexpr std::uint32_t k_rate = 8000;
        constexpr std::uint32_t k_samples = k_rate / 10;
        constexpr std::uint32_t k_data = k_samples * 2;
        std::string bytes;
        const auto put = [&bytes](std::uint32_t value, int size)
        {
            for (int index = 0; index < size; ++index)
            {
                bytes.push_back(static_cast<char>((value >> (8 * index)) & 0xffu));
            }
        };
        bytes += "RIFF";
        put(36 + k_data, 4);
        bytes += "WAVEfmt ";
        put(16, 4);
        put(1, 2);
        put(1, 2);
        put(k_rate, 4);
        put(k_rate * 2, 4);
        put(2, 2);
        put(16, 2);
        bytes += "data";
        put(k_data, 4);
        bytes.append(k_data, '\0');
        return bytes;
    }

    // Runs one frame of the scheduler, which holds only the script host's systems: the scene loads scripts asked for.
    void run_update_systems(engine_fixture& fixture)
    {
        fixture.engine.systems->run_frame();
    }
} // namespace

TEST_CASE("lua: a scene load waits for the end of the update, then reports the scene it loaded")
{
    engine_fixture fixture;
    const std::string level = fixture.directory
                                  .write_file("level.scene.json", R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [{"id": 1, "name": "door", "parent": null, "components": []}]
})")
                                  .string();
    runtime::lua_behavior* loader = fixture.attach("loader", "loader.lua", R"(
local loader = { properties = { level = "", asked = false, loaded = "", door = false, scenes = 0, missing = "" } }
function loader:on_start()
    events.on("scene_loaded", function(event)
        self.loaded = event.name
        self.door = event.scene:find("door") ~= nil and event.additive and event.scene.source == self.level
        self.scenes = #scenes.loaded()
    end)
end
function loader:on_update(dt)
    if not self.asked then
        self.asked = true
        scenes.load(self.level, { additive = true })
        local ok, message = pcall(scenes.load, "no/such.scene.json")
        self.missing = ok and "" or message
    end
end
return loader
)");
    REQUIRE(loader != nullptr);
    REQUIRE(loader->set_property("level", runtime::field_value{level}));

    fixture.frame();
    CHECK_FALSE(loader->has_failed());
    CHECK(flag(*loader, "asked"));
    CHECK(fixture.engine.scenes->find(core::string_id{"level"}) == nullptr);
    CHECK(text(*loader, "missing").find("no scene file 'no/such.scene.json'") != std::string::npos);

    run_update_systems(fixture);
    runtime::scene* loaded = fixture.engine.scenes->find(core::string_id{"level"});
    REQUIRE(loaded != nullptr);
    CHECK(loaded->find(core::string_id{"door"}) != nullptr);
    CHECK(text(*loader, "loaded") == "level");
    CHECK(flag(*loader, "door"));
    CHECK(number(*loader, "scenes") == doctest::Approx(2.0f));
}

TEST_CASE("lua: an asynchronous scene load reports its progress and then the scene it loaded")
{
    engine_fixture fixture;
    const std::string level = fixture.directory
                                  .write_file("cave.scene.json", R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [{"id": 1, "name": "torch", "parent": null, "components": []}]
})")
                                  .string();
    runtime::lua_behavior* loader = fixture.attach("loader", "async_loader.lua", R"(
local loader = { properties = { level = "", name = "", progress = -1, done = false, torch = false, missing = "" } }
function loader:on_update(dt)
    if self.loading == nil then
        self.loading = scenes.load_async(self.level, { additive = true })
        self.name = self.loading.name
        self.progress = self.loading.progress
        local ok, message = pcall(scenes.load_async, "no/such.scene.json")
        self.missing = ok and "" or message
    elseif self.loading.done and not self.done then
        self.done = true
        self.progress = self.loading.progress
        self.torch = not self.loading.failed and self.loading.error == nil and self.loading.scene:find("torch") ~= nil
    end
end
return loader
)");
    REQUIRE(loader != nullptr);
    REQUIRE(loader->set_property("level", runtime::field_value{level}));

    fixture.frame();
    CHECK_FALSE(loader->has_failed());
    CHECK(text(*loader, "name") == "cave");
    CHECK(number(*loader, "progress") == doctest::Approx(0.0f));
    CHECK(text(*loader, "missing").find("no scene file 'no/such.scene.json'") != std::string::npos);

    for (int attempt = 0; attempt < 5000 && fixture.engine.scenes->loads_pending() > 0; ++attempt)
    {
        // Without an I/O thread the reads are served here, as the engine does between two frames.
        fixture.engine.io->serve_pending();
        fixture.engine.scenes->pump_loads();
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    REQUIRE(fixture.engine.scenes->loads_pending() == 0);
    REQUIRE(fixture.engine.scenes->find(core::string_id{"cave"}) != nullptr);
    fixture.frame();
    CHECK_FALSE(loader->has_failed());
    CHECK(flag(*loader, "done"));
    CHECK(flag(*loader, "torch"));
    CHECK(number(*loader, "progress") == doctest::Approx(1.0f));
}

TEST_CASE("lua: a prefab instantiated from a hook is returned at once and linked under its parent at the drain")
{
    engine_fixture fixture;
    const std::string prefab = (fixture.directory.path() / "lamp.prefab.json").string();
    {
        runtime::node& root = fixture.scene().create_node(core::string_id{"lamp"});
        fixture.scene().create_node(core::string_id{"bulb"}, &root);
        REQUIRE(runtime::save_subtree(root).write(prefab));
        fixture.scene().destroy_node(root);
        fixture.engine.scenes->apply_deferred();
    }
    runtime::lua_behavior* spawner = fixture.attach("spawner", "spawner.lua", R"(
local spawner = { properties = { prefab = "", name = "", bulb = false, refused = "" } }
function spawner:on_update(dt)
    if self.name == "" then
        local lamp = prefab.instantiate(self.prefab, self.node)
        self.name = lamp.name
        self.lamp = lamp
        local ok, message = pcall(prefab.instantiate, "missing.prefab.json")
        self.refused = ok and "" or message
    elseif not self.bulb then
        self.bulb = self.lamp.parent == self.node and self.lamp:find("bulb") ~= nil
    end
end
return spawner
)");
    REQUIRE(spawner != nullptr);
    REQUIRE(spawner->set_property("prefab", runtime::field_value{prefab}));

    fixture.frame();
    fixture.frame();
    CHECK_FALSE(spawner->has_failed());
    CHECK(text(*spawner, "name") == "lamp");
    CHECK(flag(*spawner, "bulb"));
    CHECK(text(*spawner, "refused").find("no prefab file 'missing.prefab.json'") != std::string::npos);
}

TEST_CASE("lua: an asset handle names and holds its asset, and a field takes it only for its kind")
{
    engine_fixture fixture;
    const std::string clip = fixture.directory.write_file("beep.wav", silent_wav()).string();
    runtime::lua_behavior* user = fixture.attach("user", "user.lua", R"(
local user = { properties = { clip = "", kind = "", loaded = false, path = "", wrong = "", missing = "",
                              unknown = "", unloaded_mesh = false } }
function user:on_start()
    local beep = assets.audio(self.clip)
    self.kind = beep.kind
    self.loaded = beep.loaded
    local source = self.node:add_component("audio_source", { clip = beep })
    self.path = source.clip
    local ok, message = pcall(function()
        self.node:scene():create_node("box"):add_component("mesh", { mesh = beep })
    end)
    self.wrong = ok and "" or message
    ok, message = pcall(assets.texture, "no/such.png")
    self.missing = ok and "" or message
    ok, message = pcall(assets.font, "0123456789abcdef0123456789abcdef")
    self.unknown = ok and "" or message
    -- A procedural mesh needs no file; with no renderer it is named but not loaded.
    self.unloaded_mesh = not assets.mesh("box:1x1x1:1x1x1:position_uv_normal_tangent").loaded
end
return user
)");
    REQUIRE(user != nullptr);
    REQUIRE(user->set_property("clip", runtime::field_value{clip}));

    fixture.frame();
    CHECK_FALSE(user->has_failed());
    CHECK(text(*user, "kind") == "audio");
    CHECK(flag(*user, "loaded"));
    CHECK(text(*user, "path").find("beep.wav") != std::string::npos);
    CHECK(text(*user, "wrong").find("names a mesh asset, not the audio asset") != std::string::npos);
    CHECK(text(*user, "missing").find("no texture file 'no/such.png'") != std::string::npos);
    CHECK(text(*user, "unknown").find("no font asset with the GUID") != std::string::npos);
    CHECK(flag(*user, "unloaded_mesh"));
}

namespace
{
    // The names runtime/scripting/api.lua declares: each "function t.f(" or "t.f =" as {t, f}, each
    // "function c:m(" as a method {c, m}.
    struct declared_api
    {
        std::vector<std::pair<std::string, std::string>> functions;
        std::vector<std::pair<std::string, std::string>> methods;
    };

    declared_api read_api_stub()
    {
        const std::string text =
            tests::read_file(std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "runtime" / "scripting" / "api.lua");
        declared_api api;
        // A table's dotted path (input.simulate) is its owner: function input.simulate.press( declares press of it.
        const std::regex function_line{R"(^function ((?:\w+\.)*\w+)([.:])(\w+)\()"};
        const std::regex field_line{R"(^((?:\w+\.)*\w+)\.(\w+) =)"};
        std::istringstream lines{text};
        std::string line;
        std::smatch match;
        while (std::getline(lines, line))
        {
            if (std::regex_search(line, match, function_line))
            {
                (match[2] == "." ? api.functions : api.methods).emplace_back(match[1], match[3]);
            }
            else if (std::regex_search(line, match, field_line))
            {
                api.functions.emplace_back(match[1], match[2]);
            }
        }
        return api;
    }

    // @p pairs as a Lua list of {"a", "b"} pairs.
    std::string lua_pairs(const std::vector<std::pair<std::string, std::string>>& pairs)
    {
        std::string list = "{";
        for (const auto& [first, second] : pairs)
        {
            list.append("{\"").append(first).append("\", \"").append(second).append("\"},");
        }
        list += "}";
        return list;
    }
} // namespace

TEST_CASE("lua: the api.lua stub declares what the host binds, and the host binds what it declares")
{
    const declared_api api = read_api_stub();
    REQUIRE(api.functions.size() > 50);
    REQUIRE(api.methods.size() > 30);

    engine_fixture fixture;
    const std::string script = "local declared_functions = " + lua_pairs(api.functions) +
                               "\nlocal declared_methods = " + lua_pairs(api.methods) + R"(
local checker = { properties = { problems = "" } }

-- The global tables whose every entry the stub must declare.
local plain_tables = { "input", "physics", "audio", "events", "engine", "render", "scenes", "saves", "navigation", "prefab",
                       "assets", "materials", "log", "localization", "content", "world", "perception", "gameplay", "net",
                       "ai", "smart_objects", "ui", "music", "crowd",
                       "dialogue", "window", "wind", "settings", "input.simulate", "accessibility",
                       "time_of_day" }

function checker:on_start()
    local problems = {}
    local globals = { vec2 = vec2, vec3 = vec3, vec4 = vec4, quat = quat, mat4 = mat4, input = input,
                      physics = physics, audio = audio, events = events, scenes = scenes, saves = saves,
                      navigation = navigation, prefab = prefab, assets = assets, materials = materials, engine = engine,
                      render = render, log = log,
                      localization = localization, content = content, world = world, perception = perception,
                      gameplay = gameplay,
                      net = net, ai = ai, smart_objects = smart_objects, ui = ui, music = music, crowd = crowd,
                      dialogue = dialogue, window = window, wind = wind, settings = settings,
                      accessibility = accessibility, time_of_day = time_of_day }
    -- A dotted owner names a table inside a global one.
    local function resolve(owner)
        local table = nil
        for part in owner:gmatch("[^.]+") do
            if table == nil then
                table = globals[part]
            else
                table = table[part]
            end
            if table == nil then
                return nil
            end
        end
        return table
    end
    local known = {}
    -- The net table exists with the engine's networking alone.
    local optional = { net = true }
    for _, entry in ipairs(declared_functions) do
        local owner, name = entry[1], entry[2]
        known[owner .. "." .. name] = true
        local table = resolve(owner)
        if (table == nil and not optional[owner]) or (table ~= nil and table[name] == nil) then
            problems[#problems + 1] = "declared but not bound: " .. owner .. "." .. name
        end
    end
    for _, owner in ipairs(plain_tables) do
        for name in pairs(resolve(owner) or {}) do
            if not known[owner .. "." .. name] then
                problems[#problems + 1] = "bound but not declared: " .. owner .. "." .. name
            end
        end
    end

    -- A method is checked on a handle of its class, where one can be made without a renderer.
    local holder = self.node:scene():create_node("holder")
    holder:add_component("rigidbody", { type = "dynamic" })
    holder:add_component("audio_source", {})
    holder:add_component("foliage", {})
    local walker = self.node:scene():create_node("walker")
    walker:add_component("character_controller", {})
    walker:add_component("pawn", {})
    local instances = { node = self.node, scene = self.node:scene(),
                        component = holder:get_component("rigidbody"), rigidbody = holder:rigidbody(),
                        character_controller = walker:character_controller(),
                        audio_source = holder:audio_source(), foliage = holder:foliage(),
                        audio_bus = audio.bus("master"),
                        pawn = walker:pawn(), player = gameplay.add_player(),
                        audio_effect = audio.bus("master"):add_effect({ type = "eq" }) }
    if net ~= nil then
        instances.net_server = net.host({})
        instances.net_client = net.join("127.0.0.1:" .. instances.net_server:port())
        instances.net_replicator = net.replicate(instances.net_server, self.node:scene())
    end
    for _, entry in ipairs(declared_methods) do
        local class, name = entry[1], entry[2]
        local instance = instances[class]
        if instance ~= nil and type(instance[name]) ~= "function" then
            problems[#problems + 1] = "declared but not bound: " .. class .. ":" .. name
        end
    end
    self.problems = table.concat(problems, "; ")
end
return checker
)";
    runtime::lua_behavior* checker = fixture.attach("checker", "checker.lua", script);
    REQUIRE(checker != nullptr);
    fixture.frame();
    CHECK_FALSE(checker->has_failed());
    CHECK(text(*checker, "problems") == "");
}

TEST_CASE("lua: a script reads the wind, sets it and gives it back")
{
    engine_fixture fixture;
    runtime::lua_behavior* vane = fixture.attach("vane", "vane.lua", R"(
local vane = { properties = { calm = false, component = vec3(), zone = vec3(), turned = vec3(), kept = 0, level = 0,
                              cleared = vec3(), none = false, no_direction = false, wrong_kind = false, later = false } }
function vane:on_start()
    self.calm = not wind.active() and wind.settings() == nil and wind.at(vec3(1, 2, 3)) == vec3(0, 0, 0)
    local breeze = self.node:scene():create_node("breeze")
    breeze:add_component("wind", { direction = vec2(1, 0), speed = 5, gust_strength = 0, gust_turn = 0,
                                   height_exponent = 0 })
    local lee = self.node:scene():create_node("lee")
    lee.position = vec3(50, 0, 0)
    lee:add_component("wind_zone", { shape = "sphere", radius = 5, scale = 0.5 })
end
function vane:on_update()
    if not wind.active() then
        return
    end
    self.component = wind.at(vec3(0, 0, 0))
    self.zone = wind.at(vec3(50, 0, 0))
    wind.set({ direction = vec2(0, 2) })
    self.turned = wind.at(vec3(0, 0, 0))
    self.kept = wind.settings().speed
    wind.set({ speed = 10 })
    self.level = wind.level(vec3(0, 0, 0))
    self.later = wind.at(vec3(0, 0, 0), wind.time() + 5) == wind.at(vec3(0, 0, 0))
    self.no_direction = not pcall(wind.set, { direction = vec2(0, 0) })
    self.wrong_kind = not pcall(wind.set, { speed = "fast" })
    wind.clear()
    self.cleared = wind.at(vec3(0, 0, 0))
end
return vane
)");
    REQUIRE(vane != nullptr);
    fixture.frame();
    fixture.engine.wind->update(*fixture.engine.scenes, 1.0);
    fixture.frame();

    CHECK_FALSE(vane->has_failed());
    CHECK(flag(*vane, "calm"));
    const auto vector = [vane](const char* name)
    {
        const std::optional<runtime::field_value> value = vane->property(name);
        REQUIRE(value.has_value());
        const auto* held = std::get_if<core::math::vec3>(&*value);
        REQUIRE(held != nullptr);
        return *held;
    };
    CHECK(vector("component").x == doctest::Approx(5.0f));
    CHECK(vector("zone").x == doctest::Approx(2.5f));
    CHECK(vector("turned").x == doctest::Approx(0.0f));
    CHECK(vector("turned").y == doctest::Approx(5.0f));
    CHECK(number(*vane, "kept") == doctest::Approx(5.0f));
    CHECK(number(*vane, "level") == doctest::Approx(0.5f));
    CHECK(vector("cleared").x == doctest::Approx(5.0f));
    CHECK(flag(*vane, "later"));
    CHECK(flag(*vane, "no_direction"));
    CHECK(flag(*vane, "wrong_kind"));
}

TEST_CASE("lua: a script reads and sets the time of day, and asks where the sun and the moon stand")
{
    engine_fixture fixture;
    runtime::lua_behavior* keeper = fixture.attach("keeper", "keeper.lua", R"(
local keeper = { properties = { phase = "none", date = "", hours = 0, scale = -1, latitude = 0, longitude = 0,
                                sun_altitude = 0, sun_azimuth = 0, sun_direction = vec3(), moon_altitude = 0,
                                moon_phase = 0, moon_lit = 0, moon_distance = 0, problems = "" } }
local function problem_of(fn, ...)
    local ok, problem = pcall(fn, ...)
    return ok and "none" or tostring(problem)
end
function keeper:on_update(dt)
    if self.phase == "none" then
        -- No scene has a time of day yet.
        assert(time_of_day.date() == nil and time_of_day.hours() == nil and time_of_day.scale() == nil)
        local latitude, longitude = time_of_day.place()
        assert(latitude == nil and longitude == nil)
        assert(time_of_day.sun() == nil and time_of_day.moon() == nil)
        assert(not time_of_day.set_hours(3) and not time_of_day.set_date("2024-06-21"))
        assert(not time_of_day.set_scale(1) and not time_of_day.set_place(0, 0))
        self.node:add_component("time_of_day", {})
        self.phase = "added"
    elseif self.phase == "added" then
        assert(time_of_day.set_date("2024-06-21"))
        assert(time_of_day.set_hours(17.95))
        assert(time_of_day.set_scale(1440))
        assert(time_of_day.set_place(27.9881, 86.925))
        self.problems = problem_of(time_of_day.set_date, "2024-02-30") .. "|"
            .. problem_of(time_of_day.set_hours, 25) .. "|"
            .. problem_of(time_of_day.set_scale, -1) .. "|"
            .. problem_of(time_of_day.set_place, 91, 0)
        self.date = time_of_day.date()
        self.hours = time_of_day.hours()
        self.scale = time_of_day.scale()
        self.latitude, self.longitude = time_of_day.place()
        local sun, moon = time_of_day.sun(), time_of_day.moon()
        self.sun_altitude, self.sun_azimuth, self.sun_direction = sun.altitude, sun.azimuth, sun.direction
        self.moon_altitude, self.moon_phase, self.moon_lit = moon.altitude, moon.phase, moon.illuminated_fraction
        self.moon_distance = moon.distance
        assert(moon.direction.z > 0 and moon.azimuth > 170 and moon.azimuth < 190)
        self.phase = "read"
    end
end
return keeper
)");
    REQUIRE(keeper != nullptr);
    for (int frame = 0; frame < 3; ++frame)
    {
        fixture.frame();
    }
    CHECK_FALSE(keeper->has_failed());
    REQUIRE(text(*keeper, "phase") == "read");
    CHECK(text(*keeper, "date") == "2024-06-21");
    CHECK(number(*keeper, "hours") == doctest::Approx(17.95));
    CHECK(number(*keeper, "scale") == 1440.0f);
    CHECK(number(*keeper, "latitude") == doctest::Approx(27.9881));
    CHECK(number(*keeper, "longitude") == doctest::Approx(86.925));

    const runtime::time_of_day_component* component = runtime::find_time_of_day(*fixture.engine.scenes);
    REQUIRE(component != nullptr);
    CHECK(component->date() == core::calendar_date{2024, 6, 21});
    CHECK(component->time_scale() == 1440.0);
    const core::sky_position sun = component->sun_position();
    CHECK(number(*keeper, "sun_altitude") == doctest::Approx(sun.altitude));
    CHECK(number(*keeper, "sun_azimuth") == doctest::Approx(sun.azimuth));
    const std::optional<runtime::field_value> direction = keeper->property("sun_direction");
    REQUIRE(direction.has_value());
    REQUIRE(std::holds_alternative<core::math::vec3>(*direction));
    CHECK(core::math::length(std::get<core::math::vec3>(*direction) - sun.direction) < 1e-6f);
    const core::moon_position moon = component->moon_position();
    CHECK(number(*keeper, "moon_altitude") == doctest::Approx(moon.sky.altitude));
    CHECK(number(*keeper, "moon_phase") == doctest::Approx(moon.phase));
    CHECK(number(*keeper, "moon_lit") == doctest::Approx(moon.illuminated_fraction));
    CHECK(number(*keeper, "moon_distance") == doctest::Approx(moon.distance));

    const std::string problems = text(*keeper, "problems");
    for (const char* refused : {"'2024-02-30' is not a date", "set_hours", "set_scale", "set_place"})
    {
        CHECK_MESSAGE(problems.find(refused) != std::string::npos, refused);
    }
    CHECK(problems.find("none") == std::string::npos);
}

TEST_CASE("lua: the render settings check their arguments, then need a running renderer")
{
    engine_fixture fixture;
    runtime::lua_behavior* probe = fixture.attach("probe", "probe.lua", R"(
local probe = {
    properties = {
        mode = "", color = "", renderer = "", sky = "", environment = "",
        aerial = "", aerial_distance = "", atmosphere = "",
    },
}
local function problem(f, ...)
    local ok, message = pcall(f, ...)
    return ok and "" or tostring(message)
end
function probe:on_start()
    self.mode = problem(render.set_fog, { mode = "thick" })
    self.color = problem(render.set_fog, { color = 3 })
    self.renderer = problem(render.set_fog, { mode = "linear", color = vec3(0.5, 0.5, 0.5), near = 3, far = 18 })
    self.sky = problem(render.create_sky, { sun_direction = vec3(0, 0, 0) })
    self.environment = problem(render.set_environment, 42)
    self.aerial = problem(render.set_atmosphere, { aerial_perspective = 1 })
    self.aerial_distance = problem(render.set_atmosphere, { aerial_perspective_distance = 0 })
    self.atmosphere = problem(render.set_atmosphere, { aerial_perspective = false, aerial_perspective_distance = 32 })
end
return probe
)");
    REQUIRE(probe != nullptr);
    fixture.frame();
    CHECK_FALSE(probe->has_failed());
    CHECK(text(*probe, "mode").find("'thick'") != std::string::npos);
    CHECK(text(*probe, "color").find("'color' is a vec3") != std::string::npos);
    CHECK(text(*probe, "renderer").find("needs a running renderer") != std::string::npos);
    CHECK(text(*probe, "sky").find("'sun_direction' has no direction") != std::string::npos);
    CHECK(text(*probe, "environment").find("render.set_environment takes an environment") != std::string::npos);
    CHECK(text(*probe, "aerial").find("'aerial_perspective' is a boolean") != std::string::npos);
    CHECK(text(*probe, "aerial_distance").find("'aerial_perspective_distance' is above 0") != std::string::npos);
    CHECK(text(*probe, "atmosphere").find("needs a running renderer") != std::string::npos);
}

TEST_CASE("lua: render.device is nil while the engine does not render")
{
    engine_fixture fixture;
    runtime::lua_behavior* probe = fixture.attach("probe", "probe.lua", R"(
local probe = { properties = { device = "" } }
function probe:on_start()
    self.device = type(render.device())
end
return probe
)");
    REQUIRE(probe != nullptr);
    fixture.frame();
    CHECK_FALSE(probe->has_failed());
    CHECK(text(*probe, "device") == "nil");
}

TEST_CASE("lua: lines and points check their vertex lists and material, then need a running engine")
{
    engine_fixture fixture;
    runtime::lua_behavior* probe = fixture.attach("probe", "probe.lua", R"(
local probe = { properties = { short = "", colors = "", mode = "", material = "", engine = "" } }
local function problem(f, ...)
    local ok, message = pcall(f, ...)
    return ok and "" or tostring(message)
end
function probe:on_start()
    local node = self.node
    self.short = problem(node.add_lines, node, { positions = { vec3(0, 0, 0) } })
    self.colors = problem(node.add_points, node, { positions = { vec3(0, 0, 0) }, colors = { vec3(1, 1, 1), vec3(1, 1, 1) } })
    self.mode = problem(node.add_lines, node, { positions = { vec3(0, 0, 0), vec3(1, 0, 0) }, mode = "loop" })
    self.material = problem(node.add_points, node, { positions = { vec3(0, 0, 0) } })
    self.engine = problem(materials.create, "line")
end
return probe
)");
    REQUIRE(probe != nullptr);
    fixture.frame();
    CHECK_FALSE(probe->has_failed());
    CHECK(text(*probe, "short").find("two positions or more") != std::string::npos);
    CHECK(text(*probe, "colors").find("'colors' has 2 entries for 1 positions") != std::string::npos);
    CHECK(text(*probe, "mode").find("mode 'loop'") != std::string::npos);
    CHECK(text(*probe, "material").find("'material' is a material") != std::string::npos);
    CHECK(text(*probe, "engine").find("running renderer") != std::string::npos);
}

TEST_CASE("lua: a camera's viewport, enabled flag and target, and render textures needing a running renderer")
{
    engine_fixture fixture;
    runtime::lua_behavior* director = fixture.attach("director", "director.lua", R"(
local director = { properties = { viewport = vec4(), enabled = true, untargeted = false, target = "", texture = "" } }
function director:on_start()
    self.node:add_component("camera", { projection = "perspective" })
    local camera = self.node:camera()
    camera.viewport = vec4(0.5, 0, 0.5, 1)
    camera.enabled = false
    camera.target = nil
    self.viewport = camera.viewport
    self.enabled = camera.enabled
    self.untargeted = camera.target == nil
    local ok, problem = pcall(function() camera.target = 42 end)
    self.target = ok and "" or tostring(problem)
    ok, problem = pcall(render.create_texture, 256, 256)
    self.texture = ok and "" or tostring(problem)
end
return director
)");
    REQUIRE(director != nullptr);
    fixture.frame();
    CHECK_FALSE(director->has_failed());
    const std::optional<runtime::field_value> viewport = director->property("viewport");
    REQUIRE(viewport.has_value());
    const auto* rect = std::get_if<core::math::vec4>(&*viewport);
    REQUIRE(rect != nullptr);
    CHECK(rect->x == doctest::Approx(0.5f));
    CHECK(rect->z == doctest::Approx(0.5f));
    CHECK(rect->w == doctest::Approx(1.0f));
    CHECK_FALSE(flag(*director, "enabled"));
    CHECK(flag(*director, "untargeted"));
    CHECK(text(*director, "target").find("a camera's target is a render texture") != std::string::npos);
    CHECK(text(*director, "texture").find("needs a running renderer") != std::string::npos);
}

TEST_CASE("lua: a perspective camera's lens, from add_component and its properties, held to its range")
{
    engine_fixture fixture;
    runtime::lua_behavior* director = fixture.attach("director", "director.lua", R"(
local director = { properties = { added = 0, focus = 0, aperture = 0, focal_length = 0, blades = 0, rotation = 0,
                                  enabled = false, flat = "" } }
function director:on_start()
    self.node:add_component("camera", { projection = "perspective", depth_of_field = true, focus_distance = 7.5 })
    local camera = self.node:camera()
    self.added = camera.focus_distance
    self.enabled = camera.depth_of_field
    camera.focus_distance = 2.25
    camera.aperture = 0.1
    camera.focal_length = 85
    camera.blade_count = 40
    camera.blade_rotation = 0.5
    self.focus = camera.focus_distance
    self.aperture = camera.aperture
    self.focal_length = camera.focal_length
    self.blades = camera.blade_count
    self.rotation = camera.blade_rotation
    local flat = self.node:scene():create_node("flat")
    flat:add_component("camera", { projection = "orthographic" })
    local ok, problem = pcall(function() flat:camera().focus_distance = 1 end)
    self.flat = ok and "" or tostring(problem)
end
return director
)");
    REQUIRE(director != nullptr);
    fixture.frame();
    CHECK_FALSE(director->has_failed());
    CHECK(number(*director, "added") == doctest::Approx(7.5f));
    CHECK(flag(*director, "enabled"));
    CHECK(number(*director, "focus") == doctest::Approx(2.25f));
    CHECK(number(*director, "aperture") == doctest::Approx(rendering_engine::lens_settings::min_aperture));
    CHECK(number(*director, "focal_length") == doctest::Approx(85.0f));
    CHECK(number(*director, "blades") == doctest::Approx(rendering_engine::lens_settings::max_blade_count));
    CHECK(number(*director, "rotation") == doctest::Approx(0.5f));
    CHECK(text(*director, "flat").find("only a perspective camera has a focus_distance") != std::string::npos);
}

TEST_CASE("lua: a camera's lens and film effects, from add_component and its properties, held to their range")
{
    engine_fixture fixture;
    runtime::lua_behavior* director = fixture.attach("director", "director.lua", R"(
local director = { properties = { added = 0, flare = 0, aberration = 0, vignette = 0, grain = 0, sharpen = 0 } }
function director:on_start()
    self.node:add_component("camera", { projection = "orthographic", vignette = 0.25 })
    local camera = self.node:camera()
    self.added = camera.vignette
    camera.lens_flare = 100
    camera.chromatic_aberration = 0.5
    camera.vignette = 0.75
    camera.film_grain = -1
    camera.sharpen = 0.5
    self.flare = camera.lens_flare
    self.aberration = camera.chromatic_aberration
    self.vignette = camera.vignette
    self.grain = camera.film_grain
    self.sharpen = camera.sharpen
end
return director
)");
    REQUIRE(director != nullptr);
    fixture.frame();
    CHECK_FALSE(director->has_failed());
    CHECK(number(*director, "added") == doctest::Approx(0.25f));
    CHECK(number(*director, "flare") == doctest::Approx(rendering_engine::lens_settings::max_lens_flare));
    CHECK(number(*director, "aberration") ==
          doctest::Approx(rendering_engine::lens_settings::max_chromatic_aberration));
    CHECK(number(*director, "vignette") == doctest::Approx(0.75f));
    CHECK(number(*director, "grain") == doctest::Approx(0.0f));
    CHECK(number(*director, "sharpen") == doctest::Approx(0.5f));
}

TEST_CASE("lua: instances check their mesh, count and material")
{
    engine_fixture fixture;
    runtime::lua_behavior* probe = fixture.attach("probe", "probe.lua", R"(
local probe = { properties = { mesh = "", count = "", material = "" } }
local function problem(f, ...)
    local ok, message = pcall(f, ...)
    return ok and "" or tostring(message)
end
function probe:on_start()
    local node = self.node
    local cube = assets.mesh("box:1x1x1:1x1x1:position_uv_normal_tangent")
    self.mesh = problem(node.add_instances, node, { count = 4 })
    self.count = problem(node.add_instances, node, { mesh = cube, count = 0 })
    self.material = problem(node.add_instances, node, { mesh = cube, count = 4 })
end
return probe
)");
    REQUIRE(probe != nullptr);
    fixture.frame();
    CHECK_FALSE(probe->has_failed());
    CHECK(text(*probe, "mesh").find("'mesh' is a mesh asset") != std::string::npos);
    CHECK(text(*probe, "count").find("'count' is a number of instances") != std::string::npos);
    CHECK(text(*probe, "material").find("'material' is a material") != std::string::npos);
}

TEST_CASE("lua: instances take many transforms and colours in one call, from a first instance on")
{
    engine_fixture fixture;
    runtime::lua_behavior* writer = fixture.attach("writer", "writer.lua", R"(
local writer = { properties = { found = false, count = 0, none = false, batch = false } }
function writer:on_start()
    local instances = self.node:instances()
    self.found = instances ~= nil
    self.count = instances.count
    self.none = self.node:scene():create_node("bare"):instances() == nil
    -- Instances 3 and 4 from a flat list, column by column; instance 1 from a list of mat4s.
    local flat = {}
    for i = 1, 32 do
        flat[i] = i
    end
    instances:set_transforms(flat, 3)
    instances:set_transforms({ mat4.translate(vec3(1, 2, 3)) })
    -- Instances 5 and 6 from a vec3 and a vec4, instance 2 from four numbers; an empty list writes nothing.
    instances:set_colors({ vec3(1, 0, 0), vec4(0, 1, 0, 0.5) }, 5)
    instances:set_colors({ 0, 0, 1, 1 }, 2)
    instances:set_transforms({}, 6)
end
function writer:on_update()
    if self.batch then
        self.batch = false
        local transforms = {}
        for i = 1, 3 do
            transforms[i] = mat4.scale(vec3(i, i, i))
        end
        self.node:instances():set_transforms(transforms, 2)
    end
end
return writer
)");
    REQUIRE(writer != nullptr);
    runtime::node& owner = writer->owner();
    give_instances(owner, 6);
    fixture.frame();
    CHECK_FALSE(writer->has_failed());
    CHECK(flag(*writer, "found"));
    CHECK(number(*writer, "count") == 6.0f);
    CHECK(flag(*writer, "none"));

    const std::vector<rendering_engine::mesh_instance>& records = captured(owner).records;
    REQUIRE(records.size() == 6);
    CHECK(records[0].model.m[12] == 1.0f);
    CHECK(records[0].model.m[13] == 2.0f);
    CHECK(records[0].model.m[14] == 3.0f);
    for (int element = 0; element < 16; ++element)
    {
        CHECK(records[2].model.m[element] == static_cast<float>(element + 1));
        CHECK(records[3].model.m[element] == static_cast<float>(element + 17));
    }
    CHECK(records[1].color.z == 1.0f);
    CHECK(records[1].color.x == 0.0f);
    CHECK(records[4].color.x == 1.0f);
    CHECK(records[4].color.w == 1.0f);
    CHECK(records[5].color.y == 1.0f);
    CHECK(records[5].color.w == doctest::Approx(128.0f / 255.0f));
    CHECK(records[5].model.m[12] == 0.0f);

    // As the renderer does once it has uploaded them: the records are clean until the next write, whose
    // instances 2 to 4 are captured as one changed span.
    rendering_engine::mesh_instances& snapshot = captured(owner);
    snapshot.dirty_begin = 0;
    snapshot.dirty_end = 0;
    REQUIRE(writer->set_property("batch", runtime::field_value{true}));
    fixture.frame();
    CHECK_FALSE(writer->has_failed());
    CHECK(captured(owner).dirty_begin == 1);
    CHECK(captured(owner).dirty_end == 4);
    for (std::uint32_t slot = 1; slot < 4; ++slot)
    {
        CHECK(captured(owner).records[slot].model.m[0] == static_cast<float>(slot));
    }
    CHECK(captured(owner).records[0].model.m[12] == 1.0f);
}

TEST_CASE("lua: a batched instance write refuses a malformed list or one outside the instances with a script error")
{
    engine_fixture fixture;
    runtime::lua_behavior* writer = fixture.attach("writer", "writer.lua", R"(
local writer = { properties = {
    kind = "", length = "", entry = "", number = "", past = "", past_first = "", zero = "", fraction = "",
    text = "", color = "", color_length = "", missing = "" } }
local function problem(f, ...)
    local ok, message = pcall(f, ...)
    return ok and "" or tostring(message)
end
local function matrices(count)
    local list = {}
    for i = 1, count do
        list[i] = mat4.translate(vec3(i, 0, 0))
    end
    return list
end
function writer:on_start()
    local instances = self.node:instances()
    self.kind = problem(instances.set_transforms, instances, "a list")
    self.missing = problem(instances.set_transforms, instances)
    local fifteen = {}
    for i = 1, 15 do
        fifteen[i] = 0
    end
    self.length = problem(instances.set_transforms, instances, fifteen)
    self.entry = problem(instances.set_transforms, instances, { mat4.translate(vec3(9, 9, 9)), 5 })
    local flat = {}
    for i = 1, 16 do
        flat[i] = 0
    end
    flat[7] = "seven"
    self.number = problem(instances.set_transforms, instances, flat)
    self.past = problem(instances.set_transforms, instances, matrices(7))
    self.past_first = problem(instances.set_transforms, instances, matrices(2), 6)
    self.zero = problem(instances.set_transforms, instances, matrices(1), 0)
    self.fraction = problem(instances.set_transforms, instances, matrices(1), 1.5)
    self.text = problem(instances.set_transforms, instances, matrices(1), "2")
    self.color = problem(instances.set_colors, instances, { vec3(1, 0, 0), 3 })
    self.color_length = problem(instances.set_colors, instances, { 1, 0, 0, 1, 1 })
end
return writer
)");
    REQUIRE(writer != nullptr);
    runtime::node& owner = writer->owner();
    give_instances(owner, 6);
    fixture.frame();
    CHECK_FALSE(writer->has_failed());
    CHECK(text(*writer, "kind").find("instances:set_transforms: the list is a table") != std::string::npos);
    CHECK(text(*writer, "missing").find("instances:set_transforms: the list is a table") != std::string::npos);
    CHECK(text(*writer, "length").find("15 numbers are not 16 per instance") != std::string::npos);
    CHECK(text(*writer, "entry").find("entry 2 is not a mat4") != std::string::npos);
    CHECK(text(*writer, "number").find("entry 7 is not a number") != std::string::npos);
    CHECK(text(*writer, "past").find("7 instances from 1 run past instance 6") != std::string::npos);
    CHECK(text(*writer, "past_first").find("2 instances from 6 run past instance 6") != std::string::npos);
    CHECK(text(*writer, "zero").find("instance 0 is outside 1 to 6") != std::string::npos);
    CHECK(text(*writer, "fraction").find("'first' is an instance number") != std::string::npos);
    CHECK(text(*writer, "text").find("'first' is an instance number") != std::string::npos);
    CHECK(text(*writer, "color").find("instances:set_colors: entry 2 is not a vec3 or a vec4") != std::string::npos);
    CHECK(text(*writer, "color_length").find("5 numbers are not 4 per instance") != std::string::npos);

    // A refused list writes none of its entries, not even the ones before the one at fault.
    for (const rendering_engine::mesh_instance& record : captured(owner).records)
    {
        CHECK(untouched(record));
    }
}

TEST_CASE("lua: a material needs a running renderer, and a node without a mesh has no material")
{
    engine_fixture fixture;
    runtime::lua_behavior* painter = fixture.attach("painter", "painter.lua", R"(
local painter = { properties = { refused = "", none = false } }
function painter:on_start()
    local ok, message = pcall(materials.create, "standard")
    self.refused = ok and "" or message
    self.none = self.node:material() == nil
end
return painter
)");
    REQUIRE(painter != nullptr);
    fixture.frame();
    CHECK_FALSE(painter->has_failed());
    CHECK(text(*painter, "refused").find("materials need a running renderer") != std::string::npos);
    CHECK(flag(*painter, "none"));
}

TEST_CASE("lua: an animator handle plays an animation graph and sets its parameters")
{
    engine_fixture fixture;
    const std::string graph = fixture.directory
                                  .write_file("hero.graph.json", R"({
        "parameters": [ { "name": "speed" }, { "name": "armed", "type": "bool" }, { "name": "jump", "type": "trigger" } ],
        "layers": [ { "name": "base", "states": [ { "name": "idle", "motion": "hold" }, { "name": "air", "motion": "hold" } ] },
                    { "name": "upper", "weight": 0.5, "states": [ { "name": "aim", "motion": "hold" } ] } ]
    })")
                                  .generic_string();

    runtime::node& hero = fixture.scene().create_node(core::string_id{"hero"});
    auto skeleton = std::make_shared<const runtime::animation::skeleton>(
        std::vector<runtime::animation::skeleton_joint>{{.name = "bone"}});
    runtime::animation::joint_track track;
    track.joint = 0;
    track.translation.keys = {{.time = 0.0f, .value = core::math::vec3{1.0f, 0.0f, 0.0f}}};
    auto clip = std::make_shared<const runtime::animation::animation_clip>(
        "hold", std::vector<runtime::animation::joint_track>{track});
    hero.add_component(runtime::animator_component{std::move(skeleton), {std::move(clip)}});

    const std::string path = fixture.directory
                                 .write_file("hero.lua", R"(
local hero = { properties = { refused_before = false, has = false, speed = -1, armed = false, state = "",
                              upper = "", weight = -1, refused_parameter = false, refused_layer = false,
                              refused_file = false, cleared = true } }
function hero:on_start()
    local animator = self.node:get_component("animator")
    self.refused_before = not pcall(function() animator:set_float("speed", 1) end)
    animator:set_graph([[)" + graph + R"(]])
    self.has = animator:has_graph()
    animator:set_float("speed", 0.5)
    animator:set_bool("armed", true)
    animator:set_trigger("jump")
    self.speed = animator:parameter("speed")
    self.armed = animator:parameter("armed")
    animator:set_state("air")
    self.state = animator:state()
    self.upper = animator:state("upper")
    animator:set_layer_weight(2, 0.25)
    self.weight = animator:layer_weight("upper")
    self.refused_parameter = not pcall(function() animator:set_float("nope", 1) end)
    self.refused_layer = not pcall(function() return animator:state(3) end)
    self.refused_file = not pcall(function() animator:set_graph("missing.graph.json") end)
end
return hero
)")
                                 .string();
    runtime::lua_behavior* script = runtime::add_behavior<runtime::lua_behavior>(hero, *fixture.engine.scripts, path);
    REQUIRE(script != nullptr);

    fixture.frame();

    CHECK_FALSE(script->has_failed());
    CHECK(flag(*script, "refused_before"));
    CHECK(flag(*script, "has"));
    CHECK(number(*script, "speed") == doctest::Approx(0.5f));
    CHECK(flag(*script, "armed"));
    CHECK(text(*script, "state") == "air");
    CHECK(text(*script, "upper") == "aim");
    CHECK(number(*script, "weight") == doctest::Approx(0.25f));
    CHECK(flag(*script, "refused_parameter"));
    CHECK(flag(*script, "refused_layer"));
    CHECK(flag(*script, "refused_file"));

    const runtime::animator_component* animator = hero.get_component<runtime::animator_component>();
    REQUIRE(animator != nullptr);
    REQUIRE(animator->graph() != nullptr);
    CHECK(animator->graph()->parameter("jump") == 1.0f);
    CHECK(animator->graph()->state_name(0) == "air");
}

TEST_CASE("lua: a script hears its animator's graph transitions after the step's animators advance")
{
    engine_fixture fixture;
    const std::string graph = fixture.directory
                                  .write_file("dancer.animgraph.json", R"({
        "parameters": [ { "name": "jump", "type": "trigger" } ],
        "layers": [ { "name": "base",
            "states": [ { "name": "idle", "motion": "hold" }, { "name": "air", "motion": "hold" } ],
            "transitions": [ { "from": "idle", "to": "air", "duration": 0.25, "conditions": [ { "parameter": "jump" } ] } ] } ]
    })")
                                  .generic_string();

    runtime::node& dancer = fixture.scene().create_node(core::string_id{"dancer"});
    auto skeleton = std::make_shared<const runtime::animation::skeleton>(
        std::vector<runtime::animation::skeleton_joint>{{.name = "bone"}});
    runtime::animation::joint_track track;
    track.joint = 0;
    track.translation.keys = {{.time = 0.0f, .value = core::math::vec3{1.0f, 0.0f, 0.0f}},
                              {.time = 1.0f, .value = core::math::vec3{1.0f, 0.0f, 0.0f}}};
    auto clip = std::make_shared<const runtime::animation::animation_clip>(
        "hold", std::vector<runtime::animation::joint_track>{track});
    dancer.add_component(runtime::animator_component{std::move(skeleton), {std::move(clip)}});

    const std::string path = fixture.directory
                                 .write_file("dancer.lua", R"(
local dancer = { properties = { heard = 0, layer = "", state = "", previous = "", inside = "" } }
function dancer:on_start()
    local animator = self.node:get_component("animator")
    animator:set_graph([[)" + graph + R"(]])
    animator:set_trigger("jump")
end
function dancer:on_animation_state(layer, state, previous)
    self.heard = self.heard + 1
    self.layer = layer
    self.state = state
    self.previous = previous
    self.inside = self.node:get_component("animator"):state(layer)
end
return dancer
)")
                                 .string();
    runtime::lua_behavior* script = runtime::add_behavior<runtime::lua_behavior>(dancer, *fixture.engine.scripts, path);
    REQUIRE(script != nullptr);

    fixture.frame();
    CHECK(number(*script, "heard") == 0.0f);

    runtime::advance_animators(
        *fixture.engine.scenes, fixture.engine.jobs.get(), fixture.engine.events.get(), 1.0 / 64.0);
    CHECK_FALSE(script->has_failed());
    CHECK(number(*script, "heard") == 1.0f);
    CHECK(text(*script, "layer") == "base");
    CHECK(text(*script, "state") == "air");
    CHECK(text(*script, "previous") == "idle");
    CHECK(text(*script, "inside") == "air");

    runtime::advance_animators(
        *fixture.engine.scenes, fixture.engine.jobs.get(), fixture.engine.events.get(), 1.0 / 64.0);
    CHECK(number(*script, "heard") == 1.0f);
}

TEST_CASE("lua: a script hears the clip events its animator's clips cross, after the step's animators advance")
{
    engine_fixture fixture;
    runtime::node& walker = fixture.scene().create_node(core::string_id{"walker"});
    auto skeleton = std::make_shared<const runtime::animation::skeleton>(
        std::vector<runtime::animation::skeleton_joint>{{.name = "bone"}});
    runtime::animation::joint_track track;
    track.joint = 0;
    track.translation.keys = {{.time = 0.0f, .value = core::math::vec3{0.0f, 0.0f, 0.0f}},
                              {.time = 1.0f, .value = core::math::vec3{0.0f, 0.0f, 0.0f}}};
    auto clip = std::make_shared<const runtime::animation::animation_clip>(
        "walk",
        std::vector<runtime::animation::joint_track>{track},
        std::vector<runtime::animation::clip_event>{{0.0f, "footstep", "left"}, {0.5f, "wave", ""}});
    runtime::animator_component* animator =
        walker.add_component(runtime::animator_component{std::move(skeleton), {std::move(clip)}});
    REQUIRE(animator != nullptr);
    REQUIRE(animator->play("walk"));

    const std::string path = fixture.directory
                                 .write_file("walker.lua", R"(
local walker = { properties = { heard = 0, name = "", data = "", weight = 0, clip = "", nil_data = false } }
function walker:on_animation_event(name, data, weight, clip)
    self.heard = self.heard + 1
    self.name = name
    self.data = data or ""
    self.nil_data = data == nil
    self.weight = weight
    self.clip = clip
end
return walker
)")
                                 .string();
    runtime::lua_behavior* script = runtime::add_behavior<runtime::lua_behavior>(walker, *fixture.engine.scripts, path);
    REQUIRE(script != nullptr);
    fixture.frame();
    CHECK(number(*script, "heard") == 0.0f);

    runtime::advance_animators(*fixture.engine.scenes, fixture.engine.jobs.get(), fixture.engine.events.get(), 0.25);
    CHECK_FALSE(script->has_failed());
    CHECK(number(*script, "heard") == 1.0f);
    CHECK(text(*script, "name") == "footstep");
    CHECK(text(*script, "data") == "left");
    CHECK(number(*script, "weight") == 1.0f);
    CHECK(text(*script, "clip") == "walk");

    runtime::advance_animators(*fixture.engine.scenes, fixture.engine.jobs.get(), fixture.engine.events.get(), 0.25);
    CHECK(number(*script, "heard") == 1.0f);
    runtime::advance_animators(*fixture.engine.scenes, fixture.engine.jobs.get(), fixture.engine.events.get(), 0.25);
    CHECK(number(*script, "heard") == 2.0f);
    CHECK(text(*script, "name") == "wave");
    CHECK(flag(*script, "nil_data"));
}

TEST_CASE("lua: a script turns its animator's update LOD on and off and reads how often it advances")
{
    engine_fixture fixture;
    runtime::node& walker = fixture.scene().create_node(core::string_id{"walker"});
    auto skeleton = std::make_shared<const runtime::animation::skeleton>(
        std::vector<runtime::animation::skeleton_joint>{{.name = "bone"}});
    runtime::animator_component* animator = walker.add_component(runtime::animator_component{std::move(skeleton), {}});
    REQUIRE(animator != nullptr);

    const std::string path = fixture.directory
                                 .write_file("lod.lua", R"(
local lod = { properties = { before = "", after = "", interval = 0, count = -1, refused = false, clear = false } }
function lod:on_start()
    local animator = self.node:get_component("animator")
    self.before = tostring(animator:update_lod())
    animator:set_update_lod(true)
    self.after = tostring(animator:update_lod())
    self.interval = animator:update_interval()
    self.count = animator:update_count()
    self.refused = not pcall(function() animator:set_update_lod("often") end)
end
function lod:on_update()
    if self.clear then
        self.node:get_component("animator"):set_update_lod(nil)
    end
end
return lod
)")
                                 .string();
    runtime::lua_behavior* script = runtime::add_behavior<runtime::lua_behavior>(walker, *fixture.engine.scripts, path);
    REQUIRE(script != nullptr);
    fixture.frame();
    CHECK_FALSE(script->has_failed());
    CHECK(text(*script, "before") == "nil");
    CHECK(text(*script, "after") == "true");
    CHECK(number(*script, "interval") == 1.0f);
    CHECK(number(*script, "count") == 0.0f);
    CHECK(flag(*script, "refused"));
    CHECK(animator->update_lod() == std::optional<bool>{true});
    REQUIRE(script->set_property("clear", runtime::field_value{true}));
    fixture.frame();
    CHECK_FALSE(script->has_failed());
    CHECK_FALSE(animator->update_lod().has_value());
}

TEST_CASE("lua: a script lists its animator's clips, and retargeting takes a model, nothing else")
{
    engine_fixture fixture;
    runtime::node& walker = fixture.scene().create_node(core::string_id{"walker"});
    auto skeleton = std::make_shared<const runtime::animation::skeleton>(
        std::vector<runtime::animation::skeleton_joint>{{.name = "hips"}});
    std::vector<std::shared_ptr<const runtime::animation::animation_clip>> clips{
        std::make_shared<const runtime::animation::animation_clip>("walk",
                                                                   std::vector<runtime::animation::joint_track>{}),
        std::make_shared<const runtime::animation::animation_clip>("idle",
                                                                   std::vector<runtime::animation::joint_track>{})};
    REQUIRE(walker.add_component(runtime::animator_component{std::move(skeleton), std::move(clips)}) != nullptr);

    const std::string path = fixture.directory
                                 .write_file("library.lua", R"(
local library = { properties = { names = "", refused = false } }
function library:on_start()
    local animator = self.node:get_component("animator")
    self.names = table.concat(animator:clip_names(), ",")
    self.refused = not pcall(function() animator:retarget("models/robot.gltf") end)
end
return library
)")
                                 .string();
    runtime::lua_behavior* script = runtime::add_behavior<runtime::lua_behavior>(walker, *fixture.engine.scripts, path);
    REQUIRE(script != nullptr);
    fixture.frame();
    CHECK_FALSE(script->has_failed());
    CHECK(text(*script, "names") == "walk,idle");
    CHECK(flag(*script, "refused"));
}

TEST_CASE("lua: an animator hands its graph's root motion to a node a script names")
{
    engine_fixture fixture;
    const std::string graph = fixture.directory
                                  .write_file("walker.animgraph.json", R"({
        "root_motion": { "joint": "hips" },
        "layers": [ { "name": "base", "states": [ { "name": "walk", "motion": "walk" } ] } ]
    })")
                                  .generic_string();

    runtime::node& body = fixture.scene().create_node(core::string_id{"body"});
    runtime::node& hips = fixture.scene().create_node(core::string_id{"hips"}, &body);
    auto skeleton = std::make_shared<const runtime::animation::skeleton>(
        std::vector<runtime::animation::skeleton_joint>{{.name = "hips"}});
    runtime::animation::joint_track track;
    track.joint = 0;
    track.translation.keys = {{.time = 0.0f, .value = core::math::vec3{0.0f, 0.0f, 0.0f}},
                              {.time = 1.0f, .value = core::math::vec3{2.0f, 0.0f, 0.0f}}};
    auto clip = std::make_shared<const runtime::animation::animation_clip>(
        "walk", std::vector<runtime::animation::joint_track>{track});
    runtime::animator_component* animator =
        hips.add_component(runtime::animator_component{std::move(skeleton), {std::move(clip)}});
    REQUIRE(animator != nullptr);
    animator->bind_node(0, hips);

    const std::string path = fixture.directory
                                 .write_file("walker.lua", R"(
local walker = { properties = { refused_mode = false, refused_target = false, moved = -1 } }
function walker:on_start()
    local animator = self.node:get_component("animator")
    animator:set_graph([[)" + graph + R"(]])
    animator:set_root_motion(self.node.parent)
    self.refused_mode = not pcall(function() animator:set_root_motion(self.node.parent, "teleport") end)
    self.refused_target = not pcall(function() animator:set_root_motion(42) end)
end
function walker:on_update(dt)
    local moved, turned = self.node:get_component("animator"):root_motion()
    self.moved = moved.x
end
return walker
)")
                                 .string();
    runtime::lua_behavior* script = runtime::add_behavior<runtime::lua_behavior>(hips, *fixture.engine.scripts, path);
    REQUIRE(script != nullptr);

    fixture.frame();
    REQUIRE(animator->root_motion_target_mode() == runtime::root_motion_mode::transform);
    runtime::advance_animators(*fixture.engine.scenes, fixture.engine.jobs.get(), fixture.engine.events.get(), 0.25);
    fixture.frame();

    CHECK_FALSE(script->has_failed());
    CHECK(flag(*script, "refused_mode"));
    CHECK(flag(*script, "refused_target"));
    CHECK(number(*script, "moved") == doctest::Approx(0.5f));
    CHECK(body.transform.get_trs().translation.x == doctest::Approx(0.5f));
}

TEST_CASE("lua: an animator aims its graph's IK solver at a position or a node a script names")
{
    engine_fixture fixture;
    const std::string graph = fixture.directory
                                  .write_file("reacher.animgraph.json", R"({
        "layers": [ { "name": "base", "states": [ { "name": "stand", "motion": "stand" } ] } ],
        "ik": [ { "name": "hand", "type": "two_bone", "joint": "hand", "bend": [ 0, 0, 1 ] } ]
    })")
                                  .generic_string();

    runtime::node& body = fixture.scene().create_node(core::string_id{"body"});
    runtime::node& shoulder = fixture.scene().create_node(core::string_id{"shoulder"}, &body);
    std::vector<runtime::animation::skeleton_joint> joints{
        {.name = "shoulder"}, {.name = "elbow", .parent = 0}, {.name = "hand", .parent = 1}};
    joints[1].bind_pose.translation = core::math::vec3{0.5f, 0.0f, 0.0f};
    joints[2].bind_pose.translation = core::math::vec3{0.5f, 0.0f, 0.0f};
    auto skeleton = std::make_shared<const runtime::animation::skeleton>(std::move(joints));
    auto clip = std::make_shared<const runtime::animation::animation_clip>(
        "stand", std::vector<runtime::animation::joint_track>{});
    runtime::animator_component* animator =
        shoulder.add_component(runtime::animator_component{std::move(skeleton), {std::move(clip)}});
    REQUIRE(animator != nullptr);
    animator->bind_node(0, shoulder);

    const std::string path = fixture.directory
                                 .write_file("reacher.lua", R"(
local reacher = { properties = { refused_name = false, refused_kind = false } }
function reacher:on_start()
    local animator = self.node:get_component("animator")
    animator:set_graph([[)" + graph + R"(]])
    animator:set_ik_target("hand", vec3(0.6, 0.3, 0), 1)
    self.refused_name = not pcall(function() animator:set_ik_target("foot", vec3(0, 0, 0)) end)
    self.refused_kind = not pcall(function() animator:set_ik_target("hand", "there") end)
end
return reacher
)")
                                 .string();
    runtime::lua_behavior* script =
        runtime::add_behavior<runtime::lua_behavior>(shoulder, *fixture.engine.scripts, path);
    REQUIRE(script != nullptr);

    fixture.frame();
    runtime::advance_animators(
        *fixture.engine.scenes, fixture.engine.jobs.get(), fixture.engine.events.get(), 1.0 / 64.0);

    CHECK_FALSE(script->has_failed());
    CHECK(flag(*script, "refused_name"));
    CHECK(flag(*script, "refused_kind"));
    REQUIRE(animator->graph() != nullptr);
    std::vector<core::math::trs> pose;
    animator->graph()->evaluate(pose);
    std::vector<core::math::trs> model;
    runtime::animation::model_pose(*animator->skeleton(), pose, model);
    CHECK(model[2].translation.x == doctest::Approx(0.6f).epsilon(1e-3));
    CHECK(model[2].translation.y == doctest::Approx(0.3f).epsilon(1e-3));
}

TEST_CASE("lua: a mesh handle reports its morph targets and refuses a target the mesh lacks")
{
    engine_fixture fixture;
    runtime::lua_behavior* morpher = fixture.attach("morpher", "morpher.lua", R"(
local morpher = { properties = { count = -1, found = true, weight = -1, refused_index = false,
                                 refused_name = false, refused_kind = false } }
function morpher:on_start()
    local mesh = self.node:add_component("mesh")
    self.count = mesh:morph_target_count()
    self.found = mesh:morph_target("smile") ~= nil
    self.refused_index = not pcall(function() mesh:set_morph_weight(1, 0.5) end)
    self.refused_name = not pcall(function() return mesh:morph_weight("smile") end)
    self.refused_kind = not pcall(function() return mesh:morph_weight(true) end)
end
return morpher
)");
    REQUIRE(morpher != nullptr);

    fixture.frame();

    CHECK_FALSE(morpher->has_failed());
    CHECK(number(*morpher, "count") == 0.0f);
    CHECK_FALSE(flag(*morpher, "found"));
    CHECK(flag(*morpher, "refused_index"));
    CHECK(flag(*morpher, "refused_name"));
    CHECK(flag(*morpher, "refused_kind"));
}

TEST_CASE("lua: localization looks text up in the current locale, and a change of locale is an event")
{
    engine_fixture fixture;
    fixture.engine.localization->add_table(assets::string_table{"en", {{"greeting", "Hello"}, {"farewell", "Bye"}}});
    fixture.engine.localization->add_table(assets::string_table{"de", {{"greeting", "Hallo"}}});
    runtime::lua_behavior* probe = fixture.attach("probe", "probe.lua", R"(
local probe = { properties = { before = "", after = "", fallback = "", missing = "", locale = "", seen = "",
                               locales = "", known = false, refused = false } }

function probe:on_start()
    events.on("locale_changed", function(event) self.seen = event.previous .. ">" .. event.locale end)
    self.before = localization.text("greeting")
    localization.set_locale("DE")
    self.after = localization.text("greeting")
    self.fallback = localization.text("farewell")
    self.missing = localization.text("nowhere")
    self.locale = localization.locale()
    self.locales = table.concat(localization.locales(), ",")
    self.known = localization.has("greeting") and not localization.has("nowhere")
    self.refused = not pcall(localization.set_locale, "not a locale")
end

return probe
)");
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    fixture.frame();
    CHECK(text(*probe, "before") == "Hello");
    CHECK(text(*probe, "after") == "Hallo");
    CHECK(text(*probe, "fallback") == "Bye");
    CHECK(text(*probe, "missing") == "nowhere");
    CHECK(text(*probe, "locale") == "de");
    CHECK(text(*probe, "locales") == "de,en");
    CHECK(text(*probe, "seen") == "en>de");
    CHECK(flag(*probe, "known"));
    CHECK(flag(*probe, "refused"));
}

TEST_CASE("lua: a label's text_key shows the key's text and follows the locale until its text is set")
{
    engine_fixture fixture;
    fixture.engine.localization->add_table(assets::string_table{"en", {{"greeting", "Hello"}}});
    fixture.engine.localization->add_table(assets::string_table{"de", {{"greeting", "Hallo"}}});
    runtime::lua_behavior* probe = fixture.attach("probe", "probe.lua", R"(
local probe = { properties = { shown = "", followed = "", kept = "", key = "", cleared = "" } }

function probe:on_start()
    local widget = self.node:ui()
    widget.text_key = "greeting"
    self.key = widget.text_key
    self.shown = widget.text
    localization.set_locale("de")
    self.followed = widget.text
    widget.text = "Score: 42"
    self.cleared = widget.text_key
    localization.set_locale("en")
    self.kept = widget.text
end

return probe
)");
    // A label with no font, attached from C++ as a running engine's UI would be: it holds the text it is given.
    runtime::node& owner = *fixture.scene().find(core::string_id{"probe"});
    REQUIRE(owner.add_component(runtime::ui_element_component{
                std::make_unique<rendering_engine::ui::label>(nullptr, nullptr, 16.0f, "")}) != nullptr);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    fixture.frame();
    CHECK(text(*probe, "key") == "greeting");
    CHECK(text(*probe, "shown") == "Hello");
    CHECK(text(*probe, "followed") == "Hallo");
    CHECK(text(*probe, "cleared") == "");
    CHECK(text(*probe, "kept") == "Score: 42");
}

TEST_CASE("lua: a script builds a navigation mesh, finds a path over it and walks an agent along it")
{
    engine_fixture fixture{{}, true};
    runtime::lua_behavior* walker = fixture.attach("walker", "walker.lua", R"(
local walker = { properties = { stage = 0, path_points = 0, arrived = false, reached_x = 0 } }

function walker:on_start()
    local scene = self.node:scene()
    local ground = scene:create_node("ground")
    ground.position = vec3(0, 0, -0.5)
    ground:add_component("collider", { shape = "box", fit_to_mesh = false, half_extents = vec3(10, 10, 0.5) })
    scene:create_node("navmesh"):add_component("navmesh", { agent_radius = 0.4 })
    self.agent_node = scene:create_node("agent")
    self.agent_node.position = vec3(-5, 0, 0)
    self.agent = self.agent_node:add_component("nav_agent", { max_speed = 4 })
end

function walker:on_update(dt)
    if self.stage == 0 and navigation.ready() then
        local path = navigation.find_path(vec3(-5, 0, 0), vec3(5, 0, 0))
        self.path_points = path and #path or 0
        assert(navigation.nearest(vec3(0, 0, 0.5)) ~= nil)
        assert(navigation.raycast(vec3(-5, 0, 0), vec3(5, 0, 0)) == nil)
        assert(navigation.find_path(vec3(50, 50, 0), vec3(5, 0, 0)) == nil)
        self.agent:set_destination(vec3(5, 0, 0))
        assert(self.agent:destination() ~= nil)
        self.stage = 1
    elseif self.stage == 1 and self.agent:arrived() then
        self.arrived = true
        self.reached_x = self.agent_node.position.x
        self.stage = 2
    end
end

return walker
)");
    REQUIRE(walker != nullptr);
    for (int frame = 0; frame < 32 * 6; ++frame)
    {
        fixture.frame();
        fixture.engine.navigation->update(1.0f / 32.0f);
    }
    CHECK_FALSE(walker->has_failed());
    CHECK(number(*walker, "path_points") >= 2.0f);
    CHECK(flag(*walker, "arrived"));
    CHECK(number(*walker, "reached_x") > 4.0f);
}

TEST_CASE("lua: a navigation filter leaves out the polygons of a flag and puts its costs on areas")
{
    engine_fixture fixture{{}, true};
    runtime::navigation::navigation_settings settings;
    settings.flags = {"door"};
    settings.areas = {{.name = "door", .cost = 3.0f, .flags = {"walk", "door"}}};
    fixture.engine.navigation->set_areas(runtime::navigation::resolve_areas(settings));
    runtime::lua_behavior* probe = fixture.attach("probe", "probe.lua", R"(
local probe = { properties = { stage = 0, through = false, blocked = false, kept = "" } }

function probe:on_start()
    local scene = self.node:scene()
    local ground = scene:create_node("ground")
    ground.position = vec3(0, 0, -0.5)
    ground:add_component("collider", { shape = "box", fit_to_mesh = false, half_extents = vec3(10, 10, 0.5) })
    for _, y in ipairs({ 6, -6 }) do
        local wall = scene:create_node("wall")
        wall.position = vec3(0, y, 1)
        wall:add_component("collider", { shape = "box", fit_to_mesh = false, half_extents = vec3(0.25, 5, 1) })
    end
    scene:create_node("door"):add_component("nav_area", { area = "door", half_extents = vec3(0.8, 1, 1) })
    scene:create_node("navmesh"):add_component("navmesh", { agent_radius = 0.4 })
    self.agent = scene:create_node("agent"):add_component("nav_agent", {})
end

function probe:on_update(dt)
    if self.stage == 0 and navigation.ready() then
        local path = navigation.find_path(vec3(-5, 0, 0), vec3(5, 0, 0), { costs = { door = 2 } })
        self.through = path ~= nil and (path[#path] - vec3(5, 0, 0)):length() < 0.5
        local blocked = navigation.find_path(vec3(-5, 0, 0), vec3(5, 0, 0), { exclude = { "door" } })
        self.blocked = blocked == nil or (blocked[#blocked] - vec3(5, 0, 0)):length() > 2
        assert(navigation.raycast(vec3(-5, 0, 0), vec3(5, 0, 0), { exclude = { "door" } }) ~= nil)
        self.agent:set_filter({ exclude = { "door" }, costs = { door = 4 } })
        assert(not navigation.volume_ready())
        assert(navigation.find_flying_path(vec3(-5, 0, 1), vec3(5, 0, 1)) == nil)
        self.agent:set_flying(true)
        assert(self.agent:flying())
        self.agent:set_flying(false)
        local filter = self.agent:filter()
        self.kept = filter.exclude[1] .. ":" .. tostring(filter.costs.door)
        self.stage = 1
    end
end

return probe
)");
    REQUIRE(probe != nullptr);
    for (int frame = 0; frame < 4; ++frame)
    {
        fixture.frame();
        fixture.engine.navigation->update(1.0f / 32.0f);
    }
    CHECK_FALSE(probe->has_failed());
    CHECK(flag(*probe, "through"));
    CHECK(flag(*probe, "blocked"));
    CHECK(text(*probe, "kept") == "door:4.0");
}

TEST_CASE("lua: the audio table sets the mixer's buses, ducks, blends to a snapshot and saves the volumes")
{
    engine_fixture fixture;
    const std::filesystem::path settings_file = fixture.directory.path() / "prefs" / "settings.json";
    fixture.engine.settings->settings_file = settings_file;
    runtime::lua_behavior* user = fixture.attach("user", "mixer.lua", R"(
local mixer = { properties = { names = "", missing = false, added = "", bad_bus = "", duck = 0, bad_duck = "",
                               blended = false, saved = false } }
function mixer:on_start()
    local music = audio.bus("music")
    music.volume = 0.5
    audio.bus("ui").muted = true
    self.names = music.name .. "<" .. music.parent
    self.missing = audio.bus("nope") == nil
    self.added = audio.add_bus("footsteps", "effects").parent
    local ok, message = pcall(audio.add_bus, "footsteps")
    self.bad_bus = ok and "" or message
    self.duck = audio.duck({ target = "music", trigger = "voice", amount_db = -9 })
    ok, message = pcall(audio.duck, { target = "music", trigger = "nope" })
    self.bad_duck = ok and "" or message
    audio.define_snapshot("quiet", { effects = 0.25, voice = { volume = 0.5, muted = false } })
    self.blended = audio.apply_snapshot("quiet") and not audio.blending()
    self.saved = audio.save_settings()
end
return mixer
)");
    REQUIRE(user != nullptr);
    fixture.frame();
    CHECK_FALSE(user->has_failed());

    core::audio& mixer = *fixture.engine.audio;
    CHECK(mixer.bus_volume(core::audio_buses::music) == 0.5f);
    CHECK(mixer.bus_muted(core::audio_buses::ui));
    CHECK(text(*user, "names") == "music<master");
    CHECK(flag(*user, "missing"));
    CHECK(text(*user, "added") == "effects");
    CHECK(text(*user, "bad_bus").find("footsteps") != std::string::npos);
    CHECK(number(*user, "duck") == 1.0f);
    CHECK(text(*user, "bad_duck").find("nope") != std::string::npos);
    CHECK(flag(*user, "blended"));
    CHECK(mixer.bus_volume(core::audio_buses::effects) == 0.25f);
    CHECK(mixer.bus_volume(core::audio_buses::voice) == 0.5f);

    REQUIRE(flag(*user, "saved"));
    const nlohmann::json saved = nlohmann::json::parse(tests::read_file(settings_file));
    CHECK(saved["audio"]["music_volume"].get<float>() == 0.5f);
    CHECK(saved["audio"]["effects_volume"].get<float>() == 0.25f);
}

TEST_CASE("lua: a script reads and switches how the mixer places spatial voices, and saves it")
{
    engine_fixture fixture;
    const std::filesystem::path settings_file = fixture.directory.path() / "prefs" / "settings.json";
    fixture.engine.settings->settings_file = settings_file;
    runtime::lua_behavior* user = fixture.attach("user", "spatial.lua", R"(
local spatial = { properties = { before = "", after = "", bad = "", voices = -1, saved = false } }
function spatial:on_start()
    self.before = audio.spatialization()
    audio.set_spatialization("hrtf")
    self.after = audio.spatialization()
    local ok, message = pcall(audio.set_spatialization, "surround")
    self.bad = ok and "" or message
    self.voices = audio.binaural_voices()
    self.saved = audio.save_settings()
end
return spatial
)");
    REQUIRE(user != nullptr);
    fixture.frame();
    CHECK_FALSE(user->has_failed());
    CHECK(text(*user, "before") == "panning");
    CHECK(text(*user, "after") == "hrtf");
    CHECK(fixture.engine.audio->spatialization() == core::audio_spatialization::hrtf);
    CHECK(text(*user, "bad").find("surround") != std::string::npos);
    // Nothing plays, so the mix placed no voice through the head model.
    CHECK(number(*user, "voices") == 0.0f);

    REQUIRE(flag(*user, "saved"));
    const nlohmann::json saved = nlohmann::json::parse(tests::read_file(settings_file));
    CHECK(saved["audio"]["spatialization"].get<std::string>() == "hrtf");
}

TEST_CASE("lua: a script puts a reverb and a low-pass on a bus and animates them frame by frame")
{
    engine_fixture fixture;
    runtime::lua_behavior* user = fixture.attach("user", "effects.lua", R"(
local effects = { properties = { types = "", bus = "", clamped = 0, bad_type = "", bad_field = "", removed = "",
                                 frames = 0 } }
function effects:on_start()
    local music = audio.bus("music")
    self.reverb = music:add_effect({ type = "reverb", room_size = 0.8, mix = 0.25 })
    self.filter = music:add_effect({ type = "low_pass", frequency = 8000 })
    local names = {}
    for _, effect in ipairs(music:effects()) do
        names[#names + 1] = effect.type
    end
    self.types = table.concat(names, ",")
    self.bus = self.filter.bus
    self.filter.q = 100
    self.clamped = self.filter.q
    local ok, message = pcall(music.add_effect, music, { type = "chorus" })
    self.bad_type = ok and "" or message
    ok, message = pcall(music.add_effect, music, { type = "delay", speed = 2 })
    self.bad_field = ok and "" or message
    local doomed = audio.bus("ui"):add_effect({ type = "delay" })
    doomed:remove()
    ok, message = pcall(function() return doomed.time end)
    self.removed = (doomed.removed and "removed: " or "") .. (ok and "" or message)
end
function effects:on_update(dt)
    self.frames = self.frames + 1
    -- The filter closes and the room grows a step a frame.
    self.filter.frequency = 8000 - self.frames * 1000
    self.reverb.room_size = 0.8 + self.frames * 0.05
end
return effects
)");
    REQUIRE(user != nullptr);
    fixture.frame();
    fixture.frame();
    fixture.frame();
    CHECK_FALSE(user->has_failed());
    CHECK(text(*user, "types") == "reverb,low_pass");
    CHECK(text(*user, "bus") == "music");
    CHECK(number(*user, "clamped") == 20.0f);
    CHECK(text(*user, "bad_type").find("names its type") != std::string::npos);
    CHECK(text(*user, "bad_field").find("speed") != std::string::npos);
    CHECK(text(*user, "removed").find("removed: ") == 0);
    CHECK(text(*user, "removed").find("was removed") != std::string::npos);

    const core::audio& mixer = *fixture.engine.audio;
    const std::vector<core::audio_effect_id> chain = mixer.bus_effects(core::audio_buses::music);
    REQUIRE(chain.size() == 2);
    const float frames = number(*user, "frames");
    CHECK(frames >= 3.0f);
    CHECK(mixer.effect_params(chain[1])->frequency == doctest::Approx(8000.0f - frames * 1000.0f));
    // The room is clamped at its largest.
    CHECK(mixer.effect_params(chain[0])->room_size == doctest::Approx(std::min(0.8f + frames * 0.05f, 1.0f)));
    CHECK(mixer.bus_effects(core::audio_buses::ui).empty());
}

TEST_CASE("lua: a script puts a convolution reverb on a bus with an impulse response by path")
{
    engine_fixture fixture;
    const std::string path =
        (std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests/fixtures/audio/sine_441hz_mono_44k.ogg")
            .generic_string();
    runtime::lua_behavior* user = fixture.attach("user", "convolution.lua", "local path = '" + path + "'\n" + R"(
local convolution = { properties = { type = "", response = "", pre_delay = 0, cleared = "", bad = "" } }
function convolution:on_start()
    local room = audio.bus("effects"):add_effect({ type = "convolution", response = path, pre_delay = 0.05,
                                                  wet_gain = 0.5, dry_gain = 1 })
    self.type = room.type
    self.response = room.response
    self.pre_delay = room.pre_delay
    room.second_response = path
    room.second_wet_gain = 0.25
    room.response = ""
    self.cleared = room.response
    local ok, message = pcall(function() room.response = "audio/none.wav" end)
    self.bad = ok and "" or message
end
return convolution
)");
    REQUIRE(user != nullptr);
    fixture.frame();
    CHECK_FALSE(user->has_failed());
    CHECK(text(*user, "type") == "convolution");
    CHECK(text(*user, "response").find("sine_441hz_mono_44k.ogg") != std::string::npos);
    CHECK(number(*user, "pre_delay") == doctest::Approx(0.05f));
    CHECK(text(*user, "cleared").empty());
    CHECK(text(*user, "bad").find("no impulse response") != std::string::npos);

    const core::audio& mixer = *fixture.engine.audio;
    const std::vector<core::audio_effect_id> chain = mixer.bus_effects(core::audio_buses::effects);
    REQUIRE(chain.size() == 1);
    const core::audio_effect_params* params = mixer.effect_params(chain[0]);
    REQUIRE(params != nullptr);
    CHECK(params->response == nullptr);
    CHECK(params->second_response != nullptr);
    CHECK(params->second_wet_gain == doctest::Approx(0.25f));
    CHECK(params->wet_gain == doctest::Approx(0.5f));
}

TEST_CASE("lua: a script makes a noise a perception component hears, and reads what it sees and heard")
{
    engine_fixture fixture{{}, true};
    runtime::lua_behavior* probe = fixture.attach("probe", "probe.lua", R"(
local probe = { properties = { heard_x = 0, sees = false, visible = 0, target = "", forgot = false,
                               source = "", bad_source = "" } }
function probe:on_start()
    local scene = self.node:scene()
    self.guard = scene:create_node("guard")
    self.guard:add_component("perception", { update_interval = 0, hearing_range = 20 })
    self.thief = scene:create_node("thief")
    self.thief.position = vec3(6, 0, 0)
    self.thief:add_component("perceivable", { aim_height = 1 })
    perception.noise(vec3(3, 4, 0), 10, self.thief)
    local ok, message = pcall(perception.noise, vec3(0, 0, 0), 1, "thief")
    self.bad_source = ok and "" or message
    perception.set_debug_draw(true)
end
function probe:on_update(dt)
    local sense = self.guard:get_component("perception")
    local heard = sense:heard()
    if heard ~= nil then self.heard_x = heard.x end
    local source = sense:heard_source()
    if source ~= nil then self.source = source.name end
    self.sees = sense:sees(self.thief)
    self.visible = #sense:visible()
    local target = sense:target()
    self.target = target and target.name or ""
    if self.sees then
        sense:forget()
        self.forgot = sense:heard() == nil and sense:target() == nil
    end
end
return probe
)");
    REQUIRE(probe != nullptr);
    fixture.frame();
    fixture.engine.perception->update(*fixture.engine.scenes, fixture.engine.physics.get(), 0.1f);
    fixture.frame();
    CHECK_FALSE(probe->has_failed());
    CHECK(number(*probe, "heard_x") == doctest::Approx(3.0f));
    CHECK(text(*probe, "source") == "thief");
    CHECK(text(*probe, "bad_source").find("the source is a node") != std::string::npos);
    CHECK(flag(*probe, "sees"));
    CHECK(number(*probe, "visible") == 1.0f);
    CHECK(text(*probe, "target") == "thief");
    CHECK(flag(*probe, "forgot"));
    CHECK(fixture.engine.perception->debug_draw());
}

TEST_CASE("lua: behaviour tree leaves written in Lua run, read their arguments and share the blackboard")
{
    engine_fixture fixture;
    const std::string walk = core::os::generic_path_to_utf8(fixture.directory.write_file("walk.lua", R"(
local walk = {}
function walk:start(ctx)
    self.steps = 0
    ctx.blackboard:set("walking", true)
    return "running"
end
function walk:update(dt, ctx)
    self.steps = self.steps + 1
    ctx.blackboard:set("steps", self.steps)
    ctx.blackboard:set("dt", dt)
    if self.steps >= ctx.args.limit then
        return "success"
    end
    return "running"
end
function walk:stop(ctx)
    ctx.blackboard:set("stopped", ctx.node.name)
end
return walk
)"));
    const std::string alert = core::os::generic_path_to_utf8(fixture.directory.write_file("alert.lua", R"(
local alert = {}
function alert:check(ctx)
    return ctx.blackboard:has("alert") and ctx.blackboard:get("alert")
end
return alert
)"));
    const std::string broken = core::os::generic_path_to_utf8(fixture.directory.write_file(
        "broken.lua", "local broken = {}\nfunction broken:start(ctx) error('nope') end\nreturn broken\n"));
    std::string error;
    const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
        R"({"format": "alphaengine.behavior_tree", "version": 1, "root": {"type": "selector", "name": "root", "children": [
            {"type": "reactive_sequence", "name": "react", "children": [
                {"type": "condition", "script": ")" +
            alert + R"("},
                {"type": "task", "task": "set", "args": {"key": "mode", "value": "chase"}}
            ]},
            {"type": "task", "name": "walk", "script": ")" +
            walk + R"(", "args": {"limit": 10}}
        ]}})",
        "test",
        &error);
    REQUIRE_MESSAGE(tree.has_value(), error);

    runtime::lua_behavior* probe = fixture.attach("guard", "probe.lua", R"(
local probe = { properties = { status = "", path = "", steps = 0, raised = false } }
function probe:on_update(dt)
    local tree = self.node:get_component("behavior_tree")
    if tree == nil then return end
    local board = tree:blackboard()
    self.status = tree:status()
    self.steps = board:get("steps") or 0
    if self.steps == 1 then
        self.path = table.concat(tree:active_path(), "/")
    end
    if self.steps >= 2 and not self.raised then
        board:set("alert", true)
        board:set("who", self.node)
        self.raised = true
    end
end
return probe
)");
    REQUIRE(probe != nullptr);
    runtime::node& guard = *fixture.scene().find(core::string_id{"guard"});
    auto* component =
        guard.add_component(runtime::behavior_tree_component{std::make_shared<const assets::behavior_tree>(*tree)});
    REQUIRE(component != nullptr);
    for (int frame = 0; frame < 6; ++frame)
    {
        fixture.frame();
        runtime::tick_behavior_trees(*fixture.engine.scenes, 0.25f);
    }
    CHECK_FALSE(probe->has_failed());
    CHECK(text(*probe, "path") == "root/walk");
    CHECK(flag(*probe, "raised"));
    const runtime::ai::blackboard& board = *component->board();
    CHECK(board.get_bool("walking"));
    CHECK(board.get_number("steps") == doctest::Approx(2.0));
    CHECK(board.get_number("dt") == doctest::Approx(0.25));
    CHECK(board.get_string("mode") == "chase");
    CHECK(board.get_string("stopped") == "guard");
    CHECK(board.get_node("who") == &guard);
    CHECK(text(*probe, "status") == "success");

    // A leaf whose script raises an error fails, and goes on failing.
    const std::optional<assets::behavior_tree> failing = assets::parse_behavior_tree(
        R"({"format": "alphaengine.behavior_tree", "version": 1, "root": {"type": "task", "script": ")" + broken +
            R"("}})",
        "test",
        &error);
    REQUIRE(failing.has_value());
    component->set_tree(std::make_shared<const assets::behavior_tree>(*failing));
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    runtime::tick_behavior_trees(*fixture.engine.scenes, 0.25f);
    CHECK(component->instance()->last_status() == runtime::ai::status::failure);
    runtime::tick_behavior_trees(*fixture.engine.scenes, 0.25f);
    CHECK(component->instance()->last_status() == runtime::ai::status::failure);
}

TEST_CASE("lua: what a Lua leaf presses goes with its tree, or as an error stops the leaf")
{
    engine_fixture fixture;
    fixture.engine.input->init(*fixture.engine.events, core::input_settings{});
    fixture.engine.input->bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    const auto tree_of = [&fixture](const char* file, const char* text)
    {
        const std::string path = core::os::generic_path_to_utf8(fixture.directory.write_file(file, text));
        std::string error;
        const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
            R"({"format": "alphaengine.behavior_tree", "version": 1, "root": {"type": "task", "script": ")" + path +
                R"("}})",
            "test",
            &error);
        REQUIRE_MESSAGE(tree.has_value(), error);
        return std::make_shared<const assets::behavior_tree>(*tree);
    };
    const auto holding = tree_of("hold.lua", R"(
local hold = {}
function hold:start(ctx)
    input.simulate.press("key:space")
    return "running"
end
function hold:update(dt, ctx)
    return "running"
end
return hold
)");
    const auto idle =
        tree_of("idle.lua", "local idle = {}\nfunction idle:update(dt, ctx) return 'running' end\nreturn idle\n");
    const auto broken = tree_of("broken_press.lua", R"(
local broken = {}
function broken:start(ctx)
    input.simulate.press("key:space")
    error("stopped on purpose")
end
return broken
)");
    runtime::node& guard = fixture.scene().create_node(core::string_id{"guard"});
    auto* component = guard.add_component(runtime::behavior_tree_component{holding});
    REQUIRE(component != nullptr);
    runtime::tick_behavior_trees(*fixture.engine.scenes, 0.25f);
    fixture.engine.events->flush();
    CHECK(fixture.engine.input->is_action_down("jump"));

    // The tree is replaced, and the running leaf, and what it held, go with it.
    component->set_tree(idle);
    runtime::tick_behavior_trees(*fixture.engine.scenes, 0.25f);
    fixture.engine.events->flush();
    CHECK_FALSE(fixture.engine.input->is_action_down("jump"));

    // A leaf an error stops lets go at once, while its tree stays.
    component->set_tree(broken);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    runtime::tick_behavior_trees(*fixture.engine.scenes, 0.25f);
    fixture.engine.events->flush();
    CHECK(component->instance()->last_status() == runtime::ai::status::failure);
    CHECK_FALSE(fixture.engine.input->is_action_down("jump"));
    fixture.engine.input->quit();
}

TEST_CASE("lua: a Lua leaf fails rather than throws, follows its script's reloads and lets go as the host quits")
{
    engine_fixture fixture;
    const auto tree_of = [](const std::string& root)
    {
        std::string error;
        const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
            R"({"format": "alphaengine.behavior_tree", "version": 1, "root": )" + root + "}", "test", &error);
        REQUIRE_MESSAGE(tree.has_value(), error);
        return std::make_shared<const assets::behavior_tree>(*tree);
    };
    const auto leaf = [&fixture](const std::string& type, const std::string& file, const std::string& text)
    {
        const std::string path = core::os::generic_path_to_utf8(fixture.directory.write_file(file, text));
        return std::pair{path, R"({"type": ")" + type + R"(", "script": ")" + path + R"("})"};
    };
    runtime::node& guard = fixture.scene().create_node(core::string_id{"guard"});
    auto* component = guard.add_component(runtime::behavior_tree_component{});
    REQUIRE(component != nullptr);
    const auto tick = [&]()
    {
        runtime::tick_behavior_trees(*fixture.engine.scenes, 0.25f);
        return component->instance()->last_status();
    };
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};

    // A hook lookup that raises an error fails the leaf.
    const auto [trap_path, trap] =
        leaf("task", "trap.lua", "return setmetatable({}, { __index = function(t, key) error('no ' .. key) end })\n");
    component->set_tree(tree_of(trap));
    CHECK(tick() == runtime::ai::status::failure);

    // A condition answers by a boolean or "success" / "failure"; anything else fails it.
    const auto [answer_path, answer] =
        leaf("condition", "answer.lua", "local c = {}\nfunction c:check(ctx) return ctx.args.say end\nreturn c\n");
    const auto condition_saying = [&](const std::string& said)
    { return tree_of(R"({"type": "condition", "script": ")" + answer_path + R"(", "args": {"say": )" + said + "}}"); };
    component->set_tree(condition_saying(R"("failure")"));
    CHECK(tick() == runtime::ai::status::failure);
    component->set_tree(condition_saying(R"("success")"));
    CHECK(tick() == runtime::ai::status::success);
    component->set_tree(condition_saying("true"));
    CHECK(tick() == runtime::ai::status::success);
    component->set_tree(condition_saying("3"));
    CHECK(tick() == runtime::ai::status::failure);

    // A reload reaches a running leaf: its new code, and a property it adds.
    const auto [step_path, step] = leaf("task", "step.lua", R"(
local step = { properties = { speed = 2 } }
function step:start(ctx)
    ctx.blackboard:set("version", 1)
    ctx.blackboard:set("speed", self.speed)
    ctx.blackboard:set("no_global", blackboard == nil)
    return "success"
end
return step
)");
    component->set_tree(tree_of(step));
    CHECK(tick() == runtime::ai::status::success);
    CHECK(component->board()->get_number("version") == doctest::Approx(1.0));
    // The handle type is not a global.
    CHECK(component->board()->get_bool("no_global"));
    fixture.directory.write_file("step.lua", R"(
local step = { properties = { speed = 2, extra = 7 } }
function step:start(ctx)
    ctx.blackboard:set("version", 2)
    ctx.blackboard:set("extra", self.extra)
    return "success"
end
return step
)");
    REQUIRE(fixture.engine.scripts->reload(step_path));
    CHECK(tick() == runtime::ai::status::success);
    CHECK(component->board()->get_number("version") == doctest::Approx(2.0));
    CHECK(component->board()->get_number("extra") == doctest::Approx(7.0));

    // An error fails it until a reload fixes the script.
    fixture.directory.write_file("step.lua",
                                 "local step = {}\nfunction step:start(ctx) error('boom') end\nreturn step\n");
    REQUIRE(fixture.engine.scripts->reload(step_path));
    CHECK(tick() == runtime::ai::status::failure);
    CHECK(tick() == runtime::ai::status::failure);
    fixture.directory.write_file("step.lua",
                                 "local step = {}\nfunction step:start(ctx) return true end\nreturn step\n");
    REQUIRE(fixture.engine.scripts->reload(step_path));
    CHECK(tick() == runtime::ai::status::success);

    // A script that did not load at first use runs once it does.
    const auto [late_path, late] = leaf("task", "late.lua", "this is not Lua");
    component->set_tree(tree_of(late));
    CHECK(tick() == runtime::ai::status::failure);
    fixture.directory.write_file("late.lua",
                                 "local late = {}\nfunction late:start(ctx) return 'success' end\nreturn late\n");
    REQUIRE(fixture.engine.scripts->reload(late_path));
    CHECK(tick() == runtime::ai::status::success);

    // A leaf that halts or disables its own tree has it done as the tick ends.
    const auto [halt_path, halt] = leaf("task", "halt.lua", R"(
local leaf = {}
function leaf:start(ctx)
    local tree = ctx.node:get_component("behavior_tree")
    if ctx.args.disable then tree.enabled = false else tree:halt() end
    return "running"
end
function leaf:stop(ctx)
    ctx.blackboard:set("stopped", (ctx.blackboard:get("stopped") or 0) + 1)
end
return leaf
)");
    component->set_tree(tree_of(R"({"type": "task", "script": ")" + halt_path + R"("})"));
    CHECK(tick() == runtime::ai::status::running);
    CHECK(component->board()->get_number("stopped") == doctest::Approx(1.0));
    CHECK(component->instance()->active_path().empty());
    component->set_tree(tree_of(R"({"type": "task", "script": ")" + halt_path + R"(", "args": {"disable": true}})"));
    tick();
    CHECK(component->board()->get_number("stopped") == doctest::Approx(1.0));
    CHECK_FALSE(component->enabled());
    component->set_enabled(true);

    // The host's shutdown detaches the leaves: they fail from then on.
    component->set_tree(tree_of(step));
    CHECK(tick() == runtime::ai::status::success);
    fixture.engine.scripts->quit();
    CHECK(tick() == runtime::ai::status::failure);
}

TEST_CASE("lua: a script bakes the navigation mesh to a file a navmesh component reads, and is refused without one")
{
    tests::temporary_directory directory;
    const std::string file = core::os::generic_path_to_utf8(directory.path() / "arena.navmesh");
    engine_fixture fixture{{}, true};
    runtime::lua_behavior* baker = fixture.attach("baker", "baker.lua", R"(
local baker = { properties = { target = "", tiles = 0, refused = false, done = false } }

function baker:on_start()
    self.refused = not pcall(navigation.bake, self.target)
    local scene = self.node:scene()
    local ground = scene:create_node("ground")
    ground.position = vec3(0, 0, -0.5)
    ground:add_component("collider", { shape = "box", fit_to_mesh = false, half_extents = vec3(10, 10, 0.5) })
    scene:create_node("navmesh"):add_component("navmesh", {})
end

function baker:on_update(dt)
    if not self.done and navigation.ready() then
        self.tiles = navigation.bake(self.target)
        self.done = true
    end
end

return baker
)");
    REQUIRE(baker != nullptr);
    REQUIRE(baker->set_property("target", runtime::field_value{file}));
    for (int frame = 0; frame < 4; ++frame)
    {
        fixture.frame();
        fixture.engine.navigation->update(1.0f / 32.0f);
    }
    CHECK_FALSE(baker->has_failed());
    CHECK(flag(*baker, "refused"));
    REQUIRE(flag(*baker, "done"));
    std::string error;
    const std::shared_ptr<const runtime::baked_navmesh> baked = runtime::load_baked_navmesh(file, nullptr, &error);
    REQUIRE(baked != nullptr);
    CHECK(static_cast<float>(baked->mesh.tiles.size()) == number(*baker, "tiles"));
}

TEST_CASE("lua: a script gives an audio source a distance curve")
{
    engine_fixture fixture;
    runtime::lua_behavior* user = fixture.attach("user", "curve.lua", R"(
local curve = { properties = { read_back = "", points = 0, last_gain = 0, bad_curve = "", bad_point = "" } }
function curve:on_start()
    local holder = self.node:scene():create_node("speaker")
    local source = holder:add_component("audio_source", { spatial = true })
    source = holder:audio_source()
    source.min_distance = 2
    source.max_distance = 30
    source.rolloff = 0.5
    source.curve = "custom"
    source.curve_points = { vec2(2, 1), vec2(10, 0.5), vec2(30, 0) }
    self.read_back = source.curve .. " " .. source.min_distance .. " " .. source.max_distance .. " " .. source.rolloff
    self.points = #source.curve_points
    self.last_gain = source.curve_points[2].y
    local ok, message = pcall(function() source.curve = "logarithmic" end)
    self.bad_curve = ok and "" or message
    ok, message = pcall(function() source.curve_points = { 4 } end)
    self.bad_point = ok and "" or message
    self.holder = holder
end
return curve
)");
    REQUIRE(user != nullptr);
    fixture.frame();
    CHECK_FALSE(user->has_failed());
    CHECK(text(*user, "read_back") == "custom 2.0 30.0 0.5");
    CHECK(number(*user, "points") == 3.0f);
    CHECK(number(*user, "last_gain") == 0.5f);
    CHECK(text(*user, "bad_curve").find("logarithmic") != std::string::npos);
    CHECK(text(*user, "bad_point").find("vec2") != std::string::npos);

    runtime::node* speaker = fixture.scene().find(core::string_id{"speaker"});
    REQUIRE(speaker != nullptr);
    const auto* source = speaker->get_component<runtime::audio_source_component>();
    REQUIRE(source != nullptr);
    const core::audio_attenuation attenuation = source->attenuation();
    CHECK(attenuation.curve == core::audio_distance_curve::custom);
    CHECK(attenuation.point_count == 3);
    CHECK(core::attenuation_gain(attenuation, 6.0f) == doctest::Approx(0.75f));
}

TEST_CASE("lua: a script sets how an audio source is occluded and reads how occluded it is")
{
    engine_fixture fixture;
    runtime::lua_behavior* user = fixture.attach("user", "occlusion.lua", R"(
local occlusion = { properties = { read_back = "", amount = -1 } }
function occlusion:on_start()
    local holder = self.node:scene():create_node("speaker")
    holder:add_component("audio_source", { spatial = true })
    local source = holder:audio_source()
    source.occlusion_gain_db = -20
    source.occlusion_cutoff = 500
    source.occlusion_radius = 0.75
    source.occlusion_layers = 6
    source.occlusion_time = 0.5
    source.occlusion = false
    self.read_back = tostring(source.occlusion) .. " " .. source.occlusion_gain_db .. " " .. source.occlusion_cutoff
                     .. " " .. source.occlusion_radius .. " " .. source.occlusion_layers .. " " .. source.occlusion_time
    self.amount = source.occlusion_amount
end
return occlusion
)");
    REQUIRE(user != nullptr);
    fixture.frame();
    CHECK_FALSE(user->has_failed());
    CHECK(text(*user, "read_back") == "false -20.0 500.0 0.75 6 0.5");
    CHECK(number(*user, "amount") == 0.0f);

    runtime::node* speaker = fixture.scene().find(core::string_id{"speaker"});
    REQUIRE(speaker != nullptr);
    const auto& settings = speaker->get_component<runtime::audio_source_component>()->configuration();
    CHECK_FALSE(settings.occlusion);
    CHECK(settings.occlusion_layers == 6u);
    CHECK(settings.occlusion_time == 0.5f);
}

TEST_CASE("lua: a script makes a reverb zone and reads its fields back")
{
    engine_fixture fixture;
    runtime::lua_behavior* user = fixture.attach("user", "zone.lua", R"(
local zone = { properties = { read_back = "", bad_preset = "" } }
function zone:on_start()
    local cave = self.node:scene():create_node("cave")
    local component = cave:add_component("audio_reverb_zone", { shape = "sphere", radius = 6, preset = "cave",
                                                                blend_distance = 3 })
    self.read_back = component.shape .. " " .. component.radius .. " " .. component.preset .. " "
                     .. component.blend_distance .. " " .. component.bus
    local hall = self.node:scene():create_node("hall")
    local ok, message = pcall(function() hall:add_component("audio_reverb_zone", { preset = "cathedral" }) end)
    self.bad_preset = ok and "" or message
end
return zone
)");
    REQUIRE(user != nullptr);
    fixture.frame();
    CHECK_FALSE(user->has_failed());
    CHECK(text(*user, "read_back") == "sphere 6.0 cave 3.0 effects");
    const std::string message = text(*user, "bad_preset");
    CAPTURE(message);
    CHECK(message.find("preset") != std::string::npos);
}

#if ALPHA_WITH_NETWORKING
TEST_CASE("lua: a script hosts a server and joins it, and the two exchange reliable and unreliable messages")
{
    engine_fixture fixture;
    runtime::lua_behavior* game = fixture.attach("game", "game.lua", R"(
local game = { properties = { status = "", joined = "", at_server = "", at_client = "", unreliable = 0,
                              bad_port = "", bad_delivery = "", closed = "" } }
function game:on_start()
    self.server = net.host({ max_clients = 2 })
    self.client = net.join("127.0.0.1:" .. self.server:port(), { id = 77 })
    local ok, err = pcall(net.host, { port = 70000 })
    self.bad_port = ok and "" or tostring(err)
end
function game:on_update()
    self.status = self.client:status()
    local event = self.server:poll()
    if event then
        self.joined = event.event .. " " .. tostring(event.id)
        self.peer = event.peer
    end
    if self.status == "connected" and self.peer ~= nil and not self.sent then
        self.sent = true
        self.client:send("hello server")
        self.client:send("blip", "unreliable")
        self.server:send(self.peer, "hello client", "reliable")
        local ok, err = pcall(function() self.client:send("x", "sometimes") end)
        self.bad_delivery = ok and "" or tostring(err)
    end
    local message = self.server:receive()
    while message do
        if message.delivery == "reliable" then
            self.at_server = message.data .. " from " .. tostring(self.server:client_id(message.peer))
        else
            self.unreliable = self.unreliable + 1
        end
        message = self.server:receive()
    end
    local reply = self.client:receive()
    while reply do
        self.at_client = reply.data
        reply = self.client:receive()
    end
    if self.at_client ~= "" and self.at_server ~= "" and self.unreliable > 0 and self.closed == "" then
        self.client:close()
        local ok, err = pcall(function() self.client:send("late") end)
        self.closed = self.client:status() .. ", " .. (ok and "" or tostring(err))
    end
end
return game
)");
    REQUIRE(game != nullptr);
    // The hub's own clock, which it stamps the server and client with as they open.
    double time = fixture.engine.network->now();
    for (int frame = 0; frame < 600 && !game->has_failed(); ++frame)
    {
        fixture.frame();
        time += 1.0 / 60.0;
        fixture.engine.network->update(time);
        if (!text(*game, "closed").empty())
        {
            break;
        }
    }
    CHECK_FALSE(game->has_failed());
    CHECK(text(*game, "joined") == "connected 77");
    CHECK(text(*game, "at_server") == "hello server from 77");
    CHECK(text(*game, "at_client") == "hello client");
    CHECK(number(*game, "unreliable") == 1.0f);
    CHECK(text(*game, "bad_port").find("0 to 65535") != std::string::npos);
    CHECK(text(*game, "bad_delivery").find("not a delivery") != std::string::npos);
    CHECK(text(*game, "closed").find("disconnected, ") == 0);
    CHECK(text(*game, "closed").find("closed") != std::string::npos);
}

TEST_CASE("lua: a script replicates a scene over a server to a client's scene, and the two call each other")
{
    engine_fixture fixture;
    fixture.engine.scenes->load(core::string_id{"mirror"}, runtime::load_mode::additive);
    runtime::lua_behavior* game = fixture.attach("game", "game.lua", R"(
local game = { properties = { mirrored = "", at_server = "", at_client = "", ids = "", stats = "", bad_endpoint = "",
                              bad_argument = "", done = false } }
function game:on_start()
    self.server = net.host({})
    self.client = net.join("127.0.0.1:" .. self.server:port(), { id = 91 })
    local mirror = scenes.find("mirror")
    self.crate = self.node:scene():create_node("crate")
    self.crate:add_component("replicated", { properties = "position", interpolate = false })
    self.copy = mirror:create_node("crate")
    self.copy:add_component("replicated", { properties = "position", interpolate = false })
    self.at_host = net.replicate(self.server, self.node:scene(), { rate_hz = 30, bytes_per_second = 6000 })
    self.at_guest = net.replicate(self.client, mirror)
    local ok, err = pcall(net.replicate, self.node, mirror)
    self.bad_endpoint = ok and "" or tostring(err)
    ok, err = pcall(function() self.at_guest:call(nil, "x", { {} }) end)
    self.bad_argument = ok and "" or tostring(err)
    self.crate.position = vec3.new(1, 2, 3)
end
function game:on_update()
    if self.done or self.client:status() ~= "connected" then
        return
    end
    local id = self.at_host:id(self.crate)
    if id ~= 0 and self.at_guest:node(id) ~= nil and not self.called then
        self.called = true
        self.ids = tostring(id == self.at_guest:id(self.copy)) .. " " .. tostring(self.at_host:node(id) == self.crate)
        self.at_guest:call(self.copy, "push", { 5, 0.5, "hard", vec3.new(0, 1, 0), true })
        self.at_host:call(self.crate, "pushed", { "ok" }, { to = 91, delivery = "unreliable" })
    end
    local call = self.at_host:receive()
    if call then
        self.at_server = call.name .. " " .. tostring(call.node == self.crate) .. " " .. call.sender .. " "
                         .. call.arguments[1] .. " " .. call.arguments[2] .. " " .. call.arguments[3] .. " "
                         .. call.arguments[4].y .. " " .. tostring(call.arguments[5]) .. " " .. call.delivery
    end
    local reply = self.at_guest:receive()
    if reply then
        self.at_client = reply.name .. " " .. tostring(reply.node == self.copy) .. " " .. reply.sender .. " "
                         .. reply.arguments[1] .. " " .. reply.delivery
    end
    local p = self.copy.position
    self.mirrored = p.x .. " " .. p.y .. " " .. p.z
    if self.at_server ~= "" and self.at_client ~= "" then
        local stats = self.at_host:stats()
        self.stats = stats.budget .. " " .. tostring(stats.snapshots > 0) .. " " .. stats.calls_sent .. " "
                     .. self.at_guest:stats().calls_received
        self.at_guest:close()
        self.done = not self.at_guest:open()
    end
end
return game
)");
    REQUIRE(game != nullptr);
    double time = fixture.engine.network->now();
    for (int frame = 0; frame < 600 && !game->has_failed(); ++frame)
    {
        fixture.frame();
        time += 1.0 / 60.0;
        fixture.engine.network->update(time);
        if (flag(*game, "done"))
        {
            break;
        }
    }
    CHECK_FALSE(game->has_failed());
    CHECK(flag(*game, "done"));
    CHECK(text(*game, "mirrored") == "1.0 2.0 3.0");
    CHECK(text(*game, "ids") == "true true");
    CHECK(text(*game, "at_server") == "push true 91 5 0.5 hard 1.0 true reliable");
    CHECK(text(*game, "at_client") == "pushed true 0 ok unreliable");
    CHECK(text(*game, "stats") == "200 true 1 1");
    CHECK(text(*game, "bad_endpoint").find("over a server") != std::string::npos);
    CHECK(text(*game, "bad_argument").find("argument 1") != std::string::npos);
}

TEST_CASE("lua: at 150 ms latency a script predicts its player and a shot at what it saw hits after the rewind")
{
    runtime::scripting_settings limits;
    engine_fixture fixture{limits};
    runtime::network_settings network;
    network.simulate_latency_ms = 150.0f;
    fixture.engine.network->init(network);
    fixture.engine.scenes->load(core::string_id{"mirror"}, runtime::load_mode::additive);
    runtime::lua_behavior* game = fixture.attach("game", "game.lua", R"(
local game = { properties = { at_once = "", walked = "", shots = 0, hits = 0, wrong_side = "", done = false } }
local function walk(node, input, delta)
    local p = node.position
    node.position = vec3.new(p.x + input[1] * 4 * delta, p.y, p.z)
end
function game:on_start()
    self.server = net.host({})
    self.client = net.join("127.0.0.1:" .. self.server:port(), { id = 92 })
    local mirror = scenes.find("mirror")
    self.avatar = self.node:scene():create_node("avatar")
    self.avatar:add_component("replicated", { properties = "position", authority = "predicted", owner = 92 })
    self.target = self.node:scene():create_node("target")
    self.target:add_component("replicated", { properties = "position", hit_radius = 0.5 })
    self.target.position = vec3.new(-6, 10, 0)
    self.copy = mirror:create_node("avatar")
    self.copy:add_component("replicated", { properties = "position" })
    self.seen = mirror:create_node("target")
    self.seen:add_component("replicated", { properties = "position" })
    self.at_host = net.replicate(self.server, self.node:scene())
    self.at_guest = net.replicate(self.client, mirror)
    self.at_host:simulate(walk)
    self.at_guest:simulate(walk)
    local ok, err = pcall(function() self.at_host:view_time() end)
    self.wrong_side = ok and "" or tostring(err)
    self.time = 0
end
function game:on_update(dt)
    self.time = self.time + dt
    if self.ready then
        self.target.position = vec3.new(-6 + 6 * (self.time - self.ready), 10, 0)
    end
    if self.client:status() ~= "connected" or self.at_guest:node(self.at_host:id(self.avatar)) == nil
       or self.at_guest:node(self.at_host:id(self.target)) == nil then
        return
    end
    self.ready = self.ready or self.time
    if self.steps == nil then
        self.steps = 0
        self.at_guest:input(self.copy, { 1 }, 1 / 60)
        self.at_once = string.format("%.4f %.4f", self.copy.position.x, self.avatar.position.x)
    elseif self.steps < 60 then
        self.at_guest:input(self.copy, { 1 }, 1 / 60)
    end
    self.steps = self.steps + 1
    -- From the 40th frame, the client fires at the target where it sees it, with its view time.
    if self.steps > 40 and self.steps <= 100 then
        self.at_guest:call(self.copy, "shoot", { self.at_guest:view_time(), self.seen.position })
    end
    local call = self.at_host:receive()
    while call do
        self.shots = self.shots + 1
        local hit = self.at_host:raycast_at(call.arguments[1], vec3.new(0, 0, 0), call.arguments[2], 100, call.node)
        if hit ~= nil and hit.node == self.target then
            self.hits = self.hits + 1
        end
        call = self.at_host:receive()
    end
    if self.steps > 160 then
        local stats = self.at_guest:stats()
        self.walked = string.format("%.3f %.3f %d %d", self.copy.position.x, self.avatar.position.x,
                                    stats.inputs_predicted, stats.corrections)
        self.done = true
    end
end
return game
)");
    REQUIRE(game != nullptr);
    double time = fixture.engine.network->now();
    for (int frame = 0; frame < 900 && !game->has_failed(); ++frame)
    {
        fixture.frame();
        time += 1.0 / 60.0;
        fixture.engine.network->update(time);
        if (flag(*game, "done"))
        {
            break;
        }
    }
    CHECK_FALSE(game->has_failed());
    REQUIRE(flag(*game, "done"));
    // The first input moved the client's player at once, before the server heard of it.
    CHECK(text(*game, "at_once") == "0.0667 0.0000");
    CHECK(text(*game, "walked") == "4.000 4.000 60 0");
    CHECK(number(*game, "shots") == 60.0f);
    CHECK(number(*game, "hits") == 60.0f);
    CHECK(text(*game, "wrong_side").find("a client's") != std::string::npos);
}
#endif

TEST_CASE("lua: a vec3 holds doubles, so a far position round-trips exactly through a node")
{
    engine_fixture fixture;
    runtime::lua_behavior* far = fixture.attach("far", "far.lua", R"(
local far = { properties = { exact = false, sum = false, text = "" } }
function far:on_start()
    local position = vec3(100000.0001, -2.5, 0.25)
    self.node.position = position
    local back = self.node.position
    self.exact = back.x == 100000.0001 and back.y == -2.5 and back == position
    self.sum = (back + vec3(0.0001, 0, 0)).x == 100000.0001 + 0.0001
    self.text = tostring(back)
end
return far
)");
    REQUIRE(far != nullptr);
    fixture.frame();

    CHECK_FALSE(far->has_failed());
    CHECK(flag(*far, "exact"));
    CHECK(flag(*far, "sum"));
    CHECK(text(*far, "text") == "vec3(100000.0001, -2.5, 0.25)");
    CHECK(far->owner().transform.get_position() == core::math::dvec3{100000.0001, -2.5, 0.25});
}

TEST_CASE("lua: a Lua task of a state tree completes, and a script drives the tree through its component")
{
    engine_fixture fixture;
    const std::string count = core::os::generic_path_to_utf8(fixture.directory.write_file("count.lua", R"(
local count = { properties = { ticks = 0 } }
function count:start(ctx)
    self.ticks = 0
    return "running"
end
function count:update(dt, ctx)
    self.ticks = self.ticks + 1
    if self.ticks >= 2 then
        ctx.blackboard:set("counted", self.ticks)
        return "success"
    end
    return "running"
end
return count
)"));
    std::string error;
    const std::optional<assets::state_tree> tree = assets::parse_state_tree(
        R"({"format": "alphaengine.state_tree", "version": 1, "root": {"name": "root", "children": [
            {"name": "counting", "tasks": [{"script": ")" +
            count + R"("}], "transitions": [{"on": "success", "to": "done"}]},
            {"name": "done", "transitions": [{"on": "event", "event": "again", "to": "counting"}]}]}})",
        "test",
        &error);
    REQUIRE_MESSAGE(tree.has_value(), error);

    runtime::lua_behavior* driver = fixture.attach("sentry", "driver.lua", R"(
local driver = { properties = { state = "", path = "", seen = 0, counted = 0, inside = false } }
function driver:on_update(dt)
    local tree = self.node:get_component("state_tree")
    if tree == nil then return end
    self.state = tree:state() or ""
    self.path = table.concat(tree:active_path(), "/")
    self.inside = tree:in_state("root")
    self.counted = tree:blackboard():get("counted") or 0
    if self.state == "done" and self.seen == 0 then
        self.seen = 1
        tree:send_event("again")
    end
end
return driver
)");
    REQUIRE(driver != nullptr);
    runtime::node& sentry = *fixture.scene().find(core::string_id{"sentry"});
    auto* component =
        sentry.add_component(runtime::state_tree_component{std::make_shared<const assets::state_tree>(*tree)});
    REQUIRE(component != nullptr);

    // Entered, then updated twice: the task succeeds and the success transition is taken.
    for (int frame = 0; frame < 3; ++frame)
    {
        runtime::tick_state_trees(*fixture.engine.scenes, 0.25f);
    }
    CHECK(component->instance()->active_state() == "done");
    CHECK(component->board()->get_number("counted") == doctest::Approx(2.0));
    fixture.frame();
    CHECK_FALSE(driver->has_failed());
    CHECK(text(*driver, "state") == "done");
    CHECK(text(*driver, "path") == "root/done");
    CHECK(flag(*driver, "inside"));
    CHECK(number(*driver, "counted") == doctest::Approx(2.0f));
    // The event the script sent takes the tree back to counting.
    runtime::tick_state_trees(*fixture.engine.scenes, 0.25f);
    CHECK(component->instance()->active_state() == "counting");
}

TEST_CASE("lua: the crowd table spawns agents, sends them to goals and finds them")
{
    engine_fixture fixture;
    runtime::lua_behavior* herder = fixture.attach("herder", "herder.lua", R"(
local herder = { properties = { kind = -1, spawned = 0, near = 0, walkers = 0, unknown = false, despawned = false,
                                gone = false, arrived = false, level = "", lane = -1, at = 0 } }

function herder:on_start()
    self.kind = crowd.add_archetype{ name = "walker", max_speed = 2, max_acceleration = 4, arrival_radius = 0.25 }
    crowd.add_archetype{ name = "runner", max_speed = 5 }
    self.lead = crowd.spawn("walker", vec3.new(0, 0, 0))
    local flock = crowd.spawn_many(self.kind, { vec3.new(1, 0, 0), vec3.new(2, 0, 0), vec3.new(30, 0, 0) })
    crowd.spawn("runner", vec3.new(0.5, 0, 0))
    self.spawned = crowd.count()
    self.walkers = crowd.count("walker")
    self.near = #crowd.query(vec3.new(0, 0, 0), 2.5)
    self.unknown = not pcall(crowd.spawn, "swimmer", vec3.new(0, 0, 0))
    self.despawned = crowd.despawn(flock[3])
    self.gone = not crowd.alive(flock[3]) and crowd.get(flock[3]) == nil and not crowd.set_goal(flock[3], vec3.new(0, 0, 0))
    crowd.set_goal(self.lead, vec3.new(0, -4, 0))
    crowd.set_level(self.lead, "reduced")
end

function herder:on_update(dt)
    local state = crowd.get(self.lead)
    self.arrived = crowd.arrived(self.lead)
    self.level = state.level
    self.lane = state.lane or -1
    self.at = crowd.position(self.lead).y
end
return herder
)");
    REQUIRE(herder != nullptr);
    fixture.frame();
    CHECK_FALSE(herder->has_failed());
    CHECK(number(*herder, "kind") == doctest::Approx(0.0f));
    CHECK(number(*herder, "spawned") == doctest::Approx(5.0f));
    CHECK(number(*herder, "walkers") == doctest::Approx(4.0f));
    CHECK(number(*herder, "near") == doctest::Approx(4.0f));
    CHECK(flag(*herder, "unknown"));
    CHECK(flag(*herder, "despawned"));
    CHECK(flag(*herder, "gone"));
    CHECK(fixture.engine.crowds->count() == 4);

    for (int step = 0; step < 60; ++step)
    {
        fixture.engine.crowds->update(0.1, fixture.engine.jobs.get());
    }
    fixture.frame();
    CHECK_FALSE(herder->has_failed());
    CHECK(flag(*herder, "arrived"));
    CHECK(number(*herder, "at") == doctest::Approx(-4.0f).epsilon(0.07));
    CHECK(text(*herder, "level") == "reduced");
    CHECK(number(*herder, "lane") == doctest::Approx(-1.0f));
    fixture.engine.crowds->clear();
}

TEST_CASE("lua: the crowd table makes lanes and flow fields and sends agents along them")
{
    engine_fixture fixture;
    runtime::lua_behavior* driver = fixture.attach("driver", "driver.lua", R"(
local driver = { properties = { lanes = 0, joined = false, length = 0, from_node = false, walker_lane = "",
                                fielded = "", avoidance = 0, arrived_lane = false, arrived_flow = false,
                                lane_at = 0, removed = false, refused = false } }

function driver:on_start()
    crowd.add_archetype{ name = "walker", max_speed = 2, arrival_radius = 0.25 }
    self.first = crowd.add_lane({ vec3.new(0, 0, 0), vec3.new(4, 0, 0) }, { width = 0 })
    self.second = crowd.add_lane({ vec3.new(4, 0, 0), vec3.new(4, 4, 0) }, { width = 0, speed_limit = 1.5 })
    self.lanes = #crowd.lanes()
    local next = crowd.lane_next(self.first)
    self.joined = #next == 1 and next[1] == self.second
    self.length = crowd.lane_length(self.first)
    self.from_node = crowd.lane_of(self.node) == nil and crowd.lane_of(self.node:find("road")) ~= nil

    self.lane_walker = crowd.spawn("walker", vec3.new(0, 0, 0))
    crowd.set_lane(self.lane_walker, self.first)
    self.walker_lane = crowd.get(self.lane_walker).movement

    local field = crowd.flow_field{ goal = vec3.new(-10, 0, 0), min = vec3.new(-20, -5, 0), max = vec3.new(-5, 5, 0),
                                    cell_size = 0.5, blocked = { { min = vec3.new(-13, -5, 0), max = vec3.new(-12, 3, 0) } } }
    self.flow_walker = crowd.spawn("walker", vec3.new(-17, 0, 0))
    crowd.set_flow(self.flow_walker, field)
    local state = crowd.get(self.flow_walker)
    self.fielded = state.movement .. ":" .. tostring(state.flow == field)
    self.refused = not crowd.set_lane(self.flow_walker, 99) and not pcall(crowd.flow_field, { goal = vec3.new(0, 0, 0) })

    crowd.set_avoidance{ margin = 0.2 }
    self.avoidance = crowd.avoidance().margin
    crowd.set_debug_draw(true)
end

function driver:on_update(dt)
    local walker = crowd.get(self.lane_walker)
    self.arrived_lane = self.arrived_lane or (walker.arrived and walker.lane == self.second)
    self.lane_at = walker.position.y
    self.arrived_flow = crowd.arrived(self.flow_walker)
    if self.arrived_lane and not self.removed then
        self.removed = crowd.remove_lane(self.second) and crowd.get(self.lane_walker).movement == "none"
    end
end
return driver
)");
    REQUIRE(driver != nullptr);
    // A lane made by a node's component, under the driver's node.
    runtime::node& road =
        fixture.scene().create_node(core::string_id{"road"}, fixture.scene().find(core::string_id{"driver"}));
    road.transform.set_position(core::math::dvec3{0.0, 20.0, 0.0});
    road.add_component(runtime::crowd_lane_component{
        {core::math::vec3{0.0f, 0.0f, 0.0f}, core::math::vec3{8.0f, 0.0f, 0.0f}}, 0.0f, 0.0f});
    fixture.engine.scenes->apply_deferred();
    fixture.engine.scenes->propagate_transforms();
    fixture.engine.crowds->sync_lanes(*fixture.engine.scenes);
    REQUIRE(fixture.engine.crowds->lane_of(road) != runtime::crowd::no_lane);
    CHECK(fixture.engine.crowds->lanes().point_at(fixture.engine.crowds->lane_of(road), 0.0).y ==
          doctest::Approx(20.0));
    fixture.frame();
    CHECK_FALSE(driver->has_failed());
    CHECK(number(*driver, "lanes") == doctest::Approx(3.0f));
    CHECK(flag(*driver, "joined"));
    CHECK(number(*driver, "length") == doctest::Approx(4.0f));
    CHECK(flag(*driver, "from_node"));
    CHECK(text(*driver, "walker_lane") == "lane");
    CHECK(text(*driver, "fielded") == "flow:true");
    CHECK(flag(*driver, "refused"));
    CHECK(number(*driver, "avoidance") == doctest::Approx(0.2f));
    CHECK(fixture.engine.crowds->debug_draw());

    for (int step = 0; step < 400; ++step)
    {
        fixture.engine.crowds->update(0.05, fixture.engine.jobs.get());
    }
    fixture.frame();
    fixture.frame();
    CHECK_FALSE(driver->has_failed());
    CHECK(flag(*driver, "arrived_lane"));
    CHECK(number(*driver, "lane_at") == doctest::Approx(4.0f).epsilon(0.07));
    CHECK(flag(*driver, "arrived_flow"));
    CHECK(flag(*driver, "removed"));

    // The node's lane goes with the node.
    fixture.scene().destroy_node(road);
    fixture.engine.scenes->apply_deferred();
    fixture.engine.crowds->sync_lanes(*fixture.engine.scenes);
    CHECK(fixture.engine.crowds->lanes().count() == 1);
    fixture.engine.crowds->clear();
    fixture.engine.crowds->lanes().clear();
}

TEST_CASE("lua: the crowd table sets levels of detail and promotes an agent to a node and back")
{
    engine_fixture fixture;
    runtime::lua_behavior* director = fixture.attach("director", "director.lua", R"(
local director = { properties = { lod = "", viewers = 0, promotion = "", promoted = false, marked = false,
                                   counted = 0, demoted = false, back = "", refused = false } }

function director:on_start()
    crowd.add_archetype{ name = "walker" }
    crowd.set_lod{ automatic = false, reduced_distance = 30, reduced_interval = 2 }
    local lod = crowd.lod()
    self.lod = tostring(lod.automatic) .. ":" .. lod.reduced_distance .. ":" .. lod.reduced_interval .. ":" ..
        lod.minimal_interval
    crowd.set_viewers({ vec3.new(1, 2, 3), vec3.new(4, 5, 6) })
    self.viewers = #crowd.viewers()
    crowd.set_promotion{ promote_distance = 5, demote_distance = 8 }
    local promotion = crowd.promotion()
    self.promotion = tostring(promotion.automatic) .. ":" .. promotion.promote_distance .. ":" ..
        promotion.demote_distance

    local agent = crowd.spawn("walker", vec3.new(3, 4, 0))
    crowd.set_level(agent, "reduced")
    local node = crowd.promote(agent)
    self.promoted = node ~= nil and crowd.get(agent).promoted and crowd.promoted_node(agent) == node
    self.marked = crowd.agent_of(node) == agent and crowd.agent_of(self.node) == nil
    self.refused = crowd.promote(agent) == nil
    self.counted = crowd.promoted_count()
    node.position = vec3.new(6, 7, 0)
    self.demoted = crowd.demote(agent) and not crowd.get(agent).promoted and crowd.promoted_count() == 0
    local state = crowd.get(agent)
    self.back = state.position.x .. ":" .. state.position.y .. ":" .. state.level
end
return director
)");
    REQUIRE(director != nullptr);
    fixture.frame();
    CHECK_FALSE(director->has_failed());
    CHECK(text(*director, "lod") == "false:30.0:2:16");
    CHECK(number(*director, "viewers") == doctest::Approx(2.0f));
    CHECK(text(*director, "promotion") == "false:5.0:8.0");
    CHECK(flag(*director, "promoted"));
    CHECK(flag(*director, "marked"));
    CHECK(flag(*director, "refused"));
    CHECK(number(*director, "counted") == doctest::Approx(1.0f));
    CHECK(flag(*director, "demoted"));
    CHECK(text(*director, "back") == "6.0:7.0:reduced");
    fixture.engine.crowds->clear();
    fixture.engine.crowds->set_lod({});
    fixture.engine.crowds->set_viewers({});
}

TEST_CASE("lua: a smart object's script hears its slot claimed, used and released, and a script claims one")
{
    engine_fixture fixture;
    runtime::lua_behavior* bench_script = fixture.attach("bench", "bench.lua", R"(
local bench = { properties = { heard = "" } }
function bench:on_smart_object_use(kind, user, slot, action)
    self.heard = self.heard .. kind .. ":" .. (user and user.name or "-") .. ":" .. (slot and slot.name or "-") .. ":"
        .. (action or "-") .. " "
end
return bench
)");
    REQUIRE(bench_script != nullptr);
    runtime::node& bench = *fixture.scene().find(core::string_id{"bench"});
    bench.add_component(runtime::smart_object_component{"bench", true, 0.0f});
    runtime::node& seat = fixture.scene().create_node(core::string_id{"seat"}, &bench);
    runtime::smart_object_slot_component slot;
    slot.actions = "sit";
    seat.add_component(slot);

    runtime::lua_behavior* visitor = fixture.attach("visitor", "visitor.lua", R"(
local visitor = { properties = { found = 0, claimed = false, again = 0, released = false } }
function visitor:on_update(dt)
    if self.claimed then return end
    local slots = smart_objects.find{ action = "sit", tags = { "bench" } }
    self.found = #slots
    local id = smart_objects.claim(slots[1].slot, self.node, "sit")
    self.claimed = id ~= nil and smart_objects.user(id) == self.node
    smart_objects.use(id)
    self.again = #smart_objects.find{ action = "sit" }
    self.released = smart_objects.release(id)
end
return visitor
)");
    REQUIRE(visitor != nullptr);
    fixture.frame();
    fixture.frame();
    CHECK_FALSE(visitor->has_failed());
    CHECK_FALSE(bench_script->has_failed());
    CHECK(number(*visitor, "found") == doctest::Approx(1.0f));
    CHECK(flag(*visitor, "claimed"));
    CHECK(number(*visitor, "again") == doctest::Approx(0.0f));
    CHECK(flag(*visitor, "released"));
    CHECK(text(*bench_script, "heard") == "claimed:visitor:seat:sit used:visitor:seat:sit released:visitor:seat:sit ");
}

TEST_CASE("lua: the content table lists the project's chunks and mounts one, which is an event")
{
    engine_fixture fixture;
    tests::temporary_directory directory;
    std::filesystem::create_directories(directory.path() / "content.bonus");
    std::string error;
    const std::optional<std::vector<assets::content_chunk>> chunks = assets::parse_content_chunks(
        nlohmann::json::parse(R"([{"name": "bonus", "ships": false}, {"name": "extra", "requires": ["bonus"]}])"),
        error);
    REQUIRE(chunks.has_value());
    // No files or database to mount into: the chunk's state and the event are what the script sees.
    fixture.engine.content->configure(
        *chunks, directory.path() / "content", false, nullptr, nullptr, fixture.engine.events.get());
    runtime::lua_behavior* probe = fixture.attach("probe", "probe.lua", R"(
local probe = { properties = { listed = "", before = false, mounted = false, after = false, heard = "",
                                refused = "", installed = false } }

function probe:on_start()
    events.on("chunk_mounted", function(event) self.heard = event.name end)
    local names = {}
    for _, chunk in ipairs(content.chunks()) do
        names[#names + 1] = chunk.name .. ":" .. tostring(chunk.ships) .. ":" .. tostring(chunk.installed)
    end
    self.listed = table.concat(names, ",")
    self.installed = content.is_installed("bonus") and content.is_owned("bonus")
    self.before = content.is_mounted("bonus")
    self.mounted = content.mount("bonus")
    self.after = content.is_mounted("bonus")
    local ok, reason = content.mount("extra")
    self.refused = tostring(ok) .. ":" .. reason
end

return probe
)");
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    fixture.frame();
    fixture.engine.events->flush();
    CHECK(text(*probe, "listed") == "bonus:false:true,extra:true:false");
    CHECK(flag(*probe, "installed"));
    CHECK_FALSE(flag(*probe, "before"));
    CHECK(flag(*probe, "mounted"));
    CHECK(flag(*probe, "after"));
    CHECK(text(*probe, "heard") == "bonus");
    CHECK(text(*probe, "refused") == "false:the chunk 'extra' is not installed");
}

TEST_CASE("lua: a script scores options by utility, with an input of its own, which goes as the host closes")
{
    {
        engine_fixture fixture;
        const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
            R"({"format": "alphaengine.behavior_tree", "version": 1, "blackboard": {"hunger": 75, "tired": 0.4},
                "root": {"type": "wait", "seconds": 1}})",
            "test");
        REQUIRE(tree.has_value());
        runtime::lua_behavior* scorer = fixture.attach("villager", "scorer.lua", R"(
local scorer = { properties = { best = "", eat = -1, sleep = -1, empty = -1, failed = "" } }
local options = {
    { name = "eat", considerations = { { input = "blackboard", key = "hunger", range = { 0, 100 } } } },
    { name = "sleep", weight = 2, considerations = { { input = "function", key = "tiredness" } } },
}
function scorer:on_start()
    ai.register_input("tiredness", function(node, board) return board:get("tired") end)
end
function scorer:on_update(dt)
    local best, scores = ai.score(self.node, options)
    self.best = best
    self.eat = scores.eat
    self.sleep = scores.sleep
    local none, nothing = ai.score(self.node, {})
    self.empty = none == nil and next(nothing) == nil and 1 or 0
    local ok, message = pcall(ai.score, self.node, { { considerations = {} } })
    self.failed = ok and "" or tostring(message)
end
return scorer
)");
        REQUIRE(scorer != nullptr);
        fixture.scene()
            .find(core::string_id{"villager"})
            ->add_component(runtime::behavior_tree_component{std::make_shared<const assets::behavior_tree>(*tree)});
        fixture.frame();
        fixture.frame();
        CHECK_FALSE(scorer->has_failed());
        CHECK(runtime::ai::has_utility_input("tiredness"));
        CHECK(text(*scorer, "best") == "sleep");
        CHECK(number(*scorer, "eat") == doctest::Approx(0.75f));
        CHECK(number(*scorer, "sleep") == doctest::Approx(0.8f));
        CHECK(number(*scorer, "empty") == doctest::Approx(1.0f));
        CHECK(text(*scorer, "failed").find("is not a table with a name") != std::string::npos);
    }
    CHECK_FALSE(runtime::ai::has_utility_input("tiredness"));
}

TEST_CASE("lua: dialogue.say plays a line whose subtitle reaches the script, then its end")
{
    engine_fixture fixture;
    std::string error;
    const std::optional<assets::dialogue> lines = assets::parse_dialogue(R"({ "format": "alphaengine.dialogue",
        "version": 1, "lines": [ { "id": "hello", "text_key": "line.hello", "audio": null, "duration": 1 },
        { "id": "shout", "text_key": "line.shout", "audio": null, "duration": 1, "priority": 200 } ] })",
                                                                         "test",
                                                                         error);
    REQUIRE_MESSAGE(lines.has_value(), error);
    fixture.engine.dialogue->add(*lines, "test");
    runtime::lua_behavior* listener = fixture.attach("listener", "listener.lua", R"(
local listener = { properties = { heard = "", said = 0 } }
function listener:on_start()
    events.on("dialogue_line_started", function(event)
        self.heard = self.heard .. "started " .. event.line .. " " .. event.text .. " " .. event.duration .. ";"
    end)
    events.on("dialogue_line_interrupted", function(event)
        self.heard = self.heard .. "interrupted " .. event.line .. " by " .. event.by .. ";"
    end)
    events.on("dialogue_line_finished", function(event)
        self.heard = self.heard .. "finished " .. event.line .. ";"
    end)
    self.said = dialogue.say("hello")
    dialogue.say("shout", { channel = "main" })
    self.current = dialogue.current()
    self.queued = dialogue.queued("main")
end
return listener
)");
    REQUIRE(listener != nullptr);
    fixture.frame();
    fixture.engine.dialogue->update(1.5);
    fixture.engine.events->flush();
    fixture.frame();
    CHECK_FALSE(listener->has_failed());
    CHECK(text(*listener, "heard") ==
          "started hello line.hello 1.0;interrupted hello by shout;started shout line.shout 1.0;finished shout;");
}

TEST_CASE("lua: audio.play_sound's unscaled option runs a container's delay on real time at a time scale of 0")
{
    engine_fixture fixture;
    const std::string clip =
        (std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests/fixtures/audio/sine_441hz_mono_44k.ogg")
            .generic_string();
    const std::string path =
        fixture.directory
            .write_file("late.sound.json",
                        R"({ "format": "alphaengine.sound", "version": 1, "root": { "type": "clip", "clip": ")" + clip +
                            R"(", "delay": 0.1 } })")
            .generic_string();
    fixture.engine.audio->set_time_scale(0.0f);
    runtime::lua_behavior* probe = fixture.attach("probe", "probe.lua", R"(
local probe = { properties = { late = -1, held = -1 } }
function probe:on_start()
    self.late_sound = audio.play_sound(")" + path + R"(", { unscaled = true })
    self.held_sound = audio.play_sound(")" + path + R"(")
end
function probe:on_update()
    self.late = self.late_sound.voices
    self.held = self.held_sound.voices
end
return probe
)");
    REQUIRE(probe != nullptr);
    fixture.frame();
    fixture.engine.sounds->update(0.2);
    fixture.frame();
    CHECK_FALSE(probe->has_failed());
    CHECK(number(*probe, "late") == 1.0);
    CHECK(number(*probe, "held") == 0.0);
}

TEST_CASE("lua: audio.play_graph plays an audio graph whose parameters and triggers a script drives")
{
    engine_fixture fixture;
    const std::string graph = R"({ "format": "alphaengine.audio_graph", "version": 1, "nodes": [
        { "id": "pitch", "type": "parameter", "name": "pitch", "default": 440, "min": 20, "max": 2000 },
        { "id": "go", "type": "trigger", "name": "go" },
        { "id": "env", "type": "envelope", "inputs": { "trigger": { "from": "go" } } },
        { "id": "tone", "type": "sine", "inputs": { "frequency": { "from": "pitch" }, "amplitude": { "from": "env" } } },
        { "id": "out", "type": "output", "inputs": { "in": { "from": "tone" } } } ] })";
    const std::string path = fixture.directory.write_file("blip.audiograph.json", graph).generic_string();
    runtime::lua_behavior* probe = fixture.attach("probe", "probe.lua", R"(
local probe = { properties = { playing = false, unknown = "", missing = "" } }
function probe:on_start()
    local voice = audio.play_graph(")" + path + R"(", { parameters = { pitch = 880 }, gain = 0.5 })
    voice:set_parameter("pitch", 660)
    voice:trigger("go")
    self.playing = voice.playing
    local ok, message = pcall(voice.set_parameter, voice, "volume", 1)
    self.unknown = message
    ok, message = pcall(audio.play_graph, "no/such.audiograph.json")
    self.missing = message
    voice:stop()
end
return probe
)");
    REQUIRE(probe != nullptr);
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    fixture.frame();
    CHECK_FALSE(probe->has_failed());
    CHECK(flag(*probe, "playing"));
    CHECK(text(*probe, "unknown").find("has no parameter 'volume'") != std::string::npos);
    CHECK(text(*probe, "missing").find("is no audio graph") != std::string::npos);
}
