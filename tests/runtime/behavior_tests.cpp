// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <alpha/config.hpp>
#include <core/math/vec3.hpp>
#include <core/memory_tracking.hpp>
#include <rendering_engine/lighting/point_light.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#include <tests/support/test_support.hpp>

// Several behaviours on one node. A behaviour's update hooks read the engine's clock, and a scripted behaviour
// needs the engine's script host, so the cases that update behaviours construct a runtime::engine without
// initialising it — no window, GPU device or audio device comes up — and bring up only its script host and its
// scenes. The rest need no engine.

namespace
{
    using event_log = std::vector<std::string>;

    // Logs its lifecycle; its updates log too, and move its node one unit along x per frame.
    struct logging_behavior : runtime::behavior
    {
        logging_behavior() = default;
        logging_behavior(std::string tag, event_log* log) : tag{std::move(tag)}, log{log} {}

        void on_enable() override
        {
            record("enable");
        }

        void on_start() override
        {
            record("start");
        }

        void on_fixed_update(double) override
        {
            record("fixed");
        }

        void on_update(double) override
        {
            record("update");
            core::math::vec3 position = owner().transform.get_position();
            position.x += 1.0f;
            owner().transform.set_position(position);
            if (on_frame)
            {
                on_frame(owner());
            }
        }

        void on_disable() override
        {
            record("disable");
        }

        void on_destroy() override
        {
            record("destroy");
        }

        std::unique_ptr<runtime::behavior> clone() const override
        {
            return std::make_unique<logging_behavior>(*this);
        }

        void record(const char* hook)
        {
            if (log != nullptr)
            {
                log->push_back(std::string{hook} + ":" + tag);
            }
        }

        std::string tag;
        event_log* log{nullptr};
        std::function<void(runtime::node&)> on_frame;
    };

    // Declines to be cloned, as a behaviour that does not override clone() does.
    struct unclonable_behavior : runtime::behavior
    {
    };

    // A second registered behaviour type, for the serializer.
    struct named_behavior : runtime::behavior
    {
        std::string label;
    };

    struct scene_fixture
    {
        scene_fixture()
        {
            scene.init();
        }

        ~scene_fixture()
        {
            scene.quit();
        }

        scene_fixture(const scene_fixture&) = delete;
        scene_fixture& operator=(const scene_fixture&) = delete;

        runtime::scene scene;
        event_log log;
    };

    // An engine constructed but not initialised, with its script host and scenes up: enough to update
    // behaviours, scripted ones included. Its clock is never ticked, so every delta is zero.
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

        runtime::engine engine{runtime::engine_settings{}};
        event_log log;
    };

    constexpr const char* k_lift_script = R"(
local lift = {}

function lift:on_update(dt)
    self.node.position = self.node.position + vec3(0, 0, 1)
end

return lift
)";
} // namespace

REFLECT_TYPES()
{
    registry.register_behavior<named_behavior>("test_named_behavior").field("label", &named_behavior::label);
}

TEST_CASE("behaviour: add_behavior adds to a node's behaviours rather than replacing them")
{
    scene_fixture fixture;
    runtime::node& owner = fixture.scene.create_node(core::string_id{"owner"});
    auto* first = runtime::add_behavior<logging_behavior>(owner, "first", &fixture.log);
    auto* second = runtime::add_behavior<logging_behavior>(owner, "second", &fixture.log);
    auto* third = runtime::add_behavior<unclonable_behavior>(owner);
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    REQUIRE(third != nullptr);

    const runtime::behavior_component* holder = owner.get_component<runtime::behavior_component>();
    REQUIRE(holder != nullptr);
    REQUIRE(holder->size() == 3);
    CHECK(holder->at(0) == first);
    CHECK(holder->at(1) == second);
    CHECK(holder->at(2) == third);
    CHECK(holder->at(3) == nullptr);
    CHECK(holder->get() == first);
    CHECK(holder->get_as<unclonable_behavior>() == third);
    CHECK(&second->owner() == &owner);
    CHECK(first->is_enabled());
    CHECK(second->is_enabled());

    // They follow their node's active state together, and go together, each once.
    owner.set_active(false);
    owner.set_active(true);
    fixture.scene.destroy_node(owner);
    fixture.scene.apply_deferred();
    CHECK(fixture.log == event_log{"enable:first",
                                   "enable:second",
                                   "disable:first",
                                   "disable:second",
                                   "enable:first",
                                   "enable:second",
                                   "disable:first",
                                   "destroy:first",
                                   "disable:second",
                                   "destroy:second"});
}

TEST_CASE("behaviour: a behaviour added to a disabled node waits for the node to be enabled")
{
    scene_fixture fixture;
    runtime::node& owner = fixture.scene.create_node(core::string_id{"owner"});
    runtime::add_behavior<logging_behavior>(owner, "first", &fixture.log);
    owner.set_active(false);
    auto* late = runtime::add_behavior<logging_behavior>(owner, "late", &fixture.log);
    REQUIRE(late != nullptr);
    CHECK_FALSE(late->is_enabled());
    owner.set_active(true);
    CHECK(late->is_enabled());
}

TEST_CASE("behaviour: a clone copies every behaviour that can be copied, in order")
{
    scene_fixture fixture;
    runtime::node& original = fixture.scene.create_node(core::string_id{"original"});
    runtime::add_behavior<logging_behavior>(original, "a", nullptr);
    runtime::add_behavior<unclonable_behavior>(original);
    runtime::add_behavior<logging_behavior>(original, "b", nullptr);

    runtime::node& copy = fixture.scene.clone(original);
    const runtime::behavior_component* holder = copy.get_component<runtime::behavior_component>();
    REQUIRE(holder != nullptr);
    REQUIRE(holder->size() == 2);
    auto* a = dynamic_cast<logging_behavior*>(holder->at(0));
    auto* b = dynamic_cast<logging_behavior*>(holder->at(1));
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    CHECK(a->tag == "a");
    CHECK(b->tag == "b");
    CHECK(&a->owner() == &copy);
    CHECK(a->is_enabled());

    // A node whose only behaviour declines is copied without the component.
    runtime::node& lone = fixture.scene.create_node(core::string_id{"lone"});
    runtime::add_behavior<unclonable_behavior>(lone);
    CHECK_FALSE(fixture.scene.clone(lone).has_component<runtime::behavior_component>());
}

TEST_CASE("behaviour: a clone copies a behaviour of a registered type through its reflected fields")
{
    scene_fixture fixture;
    runtime::node& original = fixture.scene.create_node(core::string_id{"original"});
    auto* source = runtime::add_behavior<named_behavior>(original);
    REQUIRE(source != nullptr);
    source->label = "named";

    runtime::node& copy = fixture.scene.clone(original);
    const runtime::behavior_component* holder = copy.get_component<runtime::behavior_component>();
    REQUIRE(holder != nullptr);
    REQUIRE(holder->size() == 1);
    auto* cloned = dynamic_cast<named_behavior*>(holder->at(0));
    REQUIRE(cloned != nullptr);
    CHECK(cloned != source);
    CHECK(cloned->label == "named");
    CHECK(&cloned->owner() == &copy);
}

TEST_CASE("behaviour: every behaviour on a node saves and loads, in order")
{
    scene_fixture fixture;
    runtime::node& owner = fixture.scene.create_node(core::string_id{"owner"});
    runtime::add_behavior<named_behavior>(owner)->label = "first";
    runtime::add_behavior<named_behavior>(owner)->label = "second";

    const std::string saved = runtime::save_scene(fixture.scene).to_string();
    const auto document = runtime::scene_document::parse(saved);
    REQUIRE(document.has_value());

    scene_fixture loaded;
    const std::vector<runtime::node*> roots = runtime::instantiate(*document, loaded.scene.root);
    REQUIRE(roots.size() == 1);
    const runtime::behavior_component* holder = roots.front()->get_component<runtime::behavior_component>();
    REQUIRE(holder != nullptr);
    REQUIRE(holder->size() == 2);
    auto* first = dynamic_cast<named_behavior*>(holder->at(0));
    auto* second = dynamic_cast<named_behavior*>(holder->at(1));
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    CHECK(first->label == "first");
    CHECK(second->label == "second");
    CHECK(runtime::save_scene(loaded.scene).to_string() == saved);
}

TEST_CASE("behaviour: two behaviours on one node, native and Lua, both run")
{
    tests::temporary_directory directory;
    const std::string script = directory.write_file("lift.lua", k_lift_script).string();

    engine_fixture fixture;
    runtime::node& owner = fixture.scene().create_node(core::string_id{"owner"});
    auto* native = runtime::add_behavior<logging_behavior>(owner, "native", &fixture.log);
    auto* scripted = runtime::add_behavior<runtime::lua_behavior>(owner, *fixture.engine.scripts, script);
    REQUIRE(native != nullptr);
    REQUIRE(scripted != nullptr);
    CHECK(scripted->is_loaded());

    fixture.frame();
    fixture.frame();

    // The native one moves the node along x, the script along z, once per frame each.
    const core::math::vec3 position = owner.transform.get_position();
    CHECK(position.x == doctest::Approx(2.0f));
    CHECK(position.z == doctest::Approx(2.0f));
    CHECK_FALSE(scripted->has_failed());
    CHECK(fixture.log == event_log{"enable:native", "start:native", "update:native", "update:native"});
}

#if !ALPHA_WITH_AUDIO
namespace
{
    constexpr const char* k_audio_probe_script = R"(
local probe = {}

function probe:on_start()
    local ok, message = pcall(assets.audio, "beep.wav")
    if not ok and tostring(message):find("assets.audio('beep.wav'): this build of the engine has no audio", 1, true) then
        self.node.position = vec3(1, 0, 0)
    end
end

return probe
)";
} // namespace

TEST_CASE("behaviour: without audio, a script asking for an audio asset gets a script error that says so")
{
    tests::temporary_directory directory;
    const std::string script = directory.write_file("probe.lua", k_audio_probe_script).string();

    engine_fixture fixture;
    runtime::node& owner = fixture.scene().create_node(core::string_id{"owner"});
    auto* scripted = runtime::add_behavior<runtime::lua_behavior>(owner, *fixture.engine.scripts, script);
    REQUIRE(scripted != nullptr);

    fixture.frame();

    // The script moves its node only when the call failed with the message.
    CHECK_FALSE(scripted->has_failed());
    CHECK(owner.transform.get_position().x == doctest::Approx(1.0f));
}
#endif

TEST_CASE("behaviour: one a behaviour adds to its own node during an update first runs on the next update")
{
    engine_fixture fixture;
    runtime::node& owner = fixture.scene().create_node(core::string_id{"owner"});
    auto* first = runtime::add_behavior<logging_behavior>(owner, "first", &fixture.log);
    REQUIRE(first != nullptr);
    event_log& log = fixture.log;
    first->on_frame = [&log](runtime::node& self)
    {
        const runtime::behavior_component* holder = self.get_component<runtime::behavior_component>();
        if (holder->size() == 1)
        {
            runtime::add_behavior<logging_behavior>(self, "added", &log);
        }
    };

    fixture.frame();
    CHECK(fixture.log == event_log{"enable:first", "start:first", "update:first", "enable:added"});

    fixture.log.clear();
    fixture.frame();
    CHECK(fixture.log == event_log{"update:first", "start:added", "update:added"});
}

TEST_CASE("behaviour: a light on a node a behaviour moves follows it in the same frame, whatever order they were added")
{
    for (const bool light_first : {true, false})
    {
        CAPTURE(light_first);
        engine_fixture fixture;
        runtime::node& lamp = fixture.scene().create_node(core::string_id{"lamp"});
        auto add_light = [&lamp]
        { lamp.add_component(runtime::light_component{std::make_unique<rendering_engine::point_light>()}); };
        if (light_first)
        {
            add_light();
        }
        runtime::add_behavior<logging_behavior>(lamp, "mover", nullptr);
        if (!light_first)
        {
            add_light();
        }

        rendering_engine::render_world& world = *fixture.scene().world();
        for (float expected : {1.0f, 2.0f, 3.0f})
        {
            fixture.frame();
            REQUIRE(world.enabled_lights().size() == 1);
            const rendering_engine::light_proxy* proxy = world.light(world.enabled_lights().front());
            REQUIRE(proxy != nullptr);
            CHECK(proxy->position.x == doctest::Approx(expected));
        }
    }
}

TEST_CASE("behaviour: the Lua state's memory is charged to the scripting tag while the script host is up")
{
    const std::int64_t before = core::memory::stats(core::memory::tag::scripting).bytes;
    {
        engine_fixture fixture;
        CHECK(core::memory::stats(core::memory::tag::scripting).bytes > before);
    }
    CHECK(core::memory::stats(core::memory::tag::scripting).bytes == before);
}
