// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/behavior_tree.hpp>
#include <assets/env_query.hpp>
#include <core/event_engine.hpp>
#include <core/math/math.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/ai/env_query.hpp>
#include <runtime/ai/smart_objects.hpp>
#include <runtime/components/smart_object_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

// Smart objects in a scene of their own, the subsystem updated by hand as
// the engine's smart_objects system would; its events are recorded from the
// fixture's event bus. A user without a navigation agent is put at its slot.

namespace
{
    namespace ai = runtime::ai;
    namespace math = core::math;

    struct smart_fixture
    {
        smart_fixture()
        {
            objects.set_event_bus(&events);
            services.smart_objects = &objects;
            services.queries = &queries;
            scenes.init();
            objects.set_scenes(&scenes);
            recording = events.subscribe<ai::smart_object_event>(
                [this](const ai::smart_object_event& event)
                {
                    std::string line{ai::smart_object_event_name(event.kind)};
                    line += " ";
                    line += event.slot != nullptr ? event.slot->name().c_str() : "-";
                    line += " by ";
                    line += event.user != nullptr ? event.user->name().c_str() : "-";
                    log.push_back(line);
                });
        }

        ~smart_fixture()
        {
            queries.cancel_all();
            scenes.quit();
        }

        smart_fixture(const smart_fixture&) = delete;
        smart_fixture& operator=(const smart_fixture&) = delete;

        runtime::scene& scene()
        {
            return scenes.persistent_scene();
        }

        // A smart object tagged @p tags at @p position, with a slot per action list in @p slots, each a metre
        // further along +Y and facing -Y.
        runtime::node& add_object(const char* name,
                                  const math::vec3& position,
                                  const std::string& tags,
                                  const std::vector<std::string>& slots,
                                  float cooldown = 0.0f)
        {
            runtime::node& object = scene().create_node(core::string_id{name});
            object.transform.set_position(position);
            object.add_component(runtime::smart_object_component{tags, true, cooldown});
            for (std::size_t i = 0; i < slots.size(); ++i)
            {
                const std::string slot_name = std::string{name} + "." + std::to_string(i);
                runtime::node& slot = scene().create_node(core::string_id{slot_name.c_str()}, &object);
                slot.transform.set_position(math::vec3{0.0f, static_cast<float>(i), 0.0f});
                slot.transform.set_rotation(math::vec3{0.0f, 0.0f, -math::half_pi});
                runtime::smart_object_slot_component settings;
                settings.actions = slots[i];
                slot.add_component(settings);
            }
            scenes.propagate_transforms();
            return object;
        }

        runtime::node& slot(const char* name)
        {
            runtime::node* found = scene().find(core::string_id{name});
            REQUIRE(found != nullptr);
            return *found;
        }

        runtime::node& add_user(const char* name)
        {
            runtime::node& user = scene().create_node(core::string_id{name});
            scenes.propagate_transforms();
            return user;
        }

        std::vector<std::string> found(const ai::smart_object_filter& filter)
        {
            std::vector<std::string> names;
            for (const ai::smart_object_slot_ref& each : objects.find(filter))
            {
                names.push_back(each.slot.get()->name().c_str());
            }
            return names;
        }

        core::event_bus events;
        ai::smart_objects objects;
        ai::query_system queries;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
        core::subscription recording;
        std::vector<std::string> log;
    };

    ai::smart_object_filter
    filter_of(const std::string& action, std::vector<std::string> tags = {}, float radius = 0.0f)
    {
        ai::smart_object_filter filter;
        filter.action = action;
        filter.tags = std::move(tags);
        filter.radius = radius;
        return filter;
    }

    using names = std::vector<std::string>;
} // namespace

TEST_CASE("smart objects: a comma-separated list splits into its names")
{
    CHECK(runtime::split_names("sit, lie,,  rest ") == names{"sit", "lie", "rest"});
    CHECK(runtime::split_names("").empty());
}

TEST_CASE("smart objects: a search finds the offered slots by action and tag, the nearest first")
{
    smart_fixture fixture;
    fixture.add_object("bench", math::vec3{5.0f, 0.0f, 0.0f}, "bench, seat", {"sit", "sit, lie"});
    fixture.add_object("machine", math::vec3{2.0f, 0.0f, 0.0f}, "machine", {"buy"});
    runtime::node& door = fixture.add_object("door", math::vec3{40.0f, 0.0f, 0.0f}, "", {"open"});
    runtime::node& front = fixture.slot("door.0");
    front.get_component<runtime::smart_object_slot_component>()->tags = "front";

    CHECK(fixture.found(filter_of("sit")) == names{"bench.0", "bench.1"});
    CHECK(fixture.found(filter_of("lie")) == names{"bench.1"});
    CHECK(fixture.found(filter_of("buy")) == names{"machine.0"});
    CHECK(fixture.found(filter_of("", {"machine"})) == names{"machine.0"});
    CHECK(fixture.found(filter_of("sit", {"machine"})).empty());
    CHECK(fixture.found(filter_of("sit", {"bench", "seat"})).size() == 2);
    // A slot's own tags count with its object's.
    CHECK(fixture.found(filter_of("open", {"front"})) == names{"door.0"});
    // Every slot, the nearest to the origin first; then within a radius.
    CHECK(fixture.found(filter_of("")) == names{"machine.0", "bench.0", "bench.1", "door.0"});
    CHECK(fixture.found(filter_of("", {}, 10.0f)) == names{"machine.0", "bench.0", "bench.1"});

    ai::smart_object_filter one = filter_of("sit");
    one.max_results = 1;
    const std::vector<ai::smart_object_slot_ref> nearest = fixture.objects.find(one);
    REQUIRE(nearest.size() == 1);
    CHECK(nearest[0].object.get() == fixture.scene().find(core::string_id{"bench"}));
    CHECK(nearest[0].position.x == doctest::Approx(5.0));
    // Slots face -Y.
    CHECK(nearest[0].forward.y == doctest::Approx(-1.0f));
    CHECK(runtime::ai::smart_object_of(front) == &door);
}

TEST_CASE("smart objects: a claimed slot is not found again until it is released and its cooldown runs out")
{
    smart_fixture fixture;
    fixture.add_object("bench", math::vec3{0.0f, 0.0f, 0.0f}, "bench", {"sit", "sit"}, 1.0f);
    runtime::node& ann = fixture.add_user("ann");
    runtime::node& bob = fixture.add_user("bob");
    runtime::node& seat = fixture.slot("bench.0");

    const ai::smart_object_claim claim = fixture.objects.claim(seat, ann, "sit");
    REQUIRE(claim != 0);
    CHECK(fixture.objects.claim_on(seat) == claim);
    CHECK(fixture.objects.user_of(claim) == &ann);
    CHECK(fixture.found(filter_of("sit")) == names{"bench.1"});
    CHECK(fixture.objects.claim(seat, bob) == 0);
    // An action the slot does not offer is refused.
    CHECK(fixture.objects.claim(fixture.slot("bench.1"), bob, "lie") == 0);

    CHECK(fixture.objects.release(claim));
    CHECK_FALSE(fixture.objects.release(claim));
    CHECK(fixture.found(filter_of("sit")) == names{"bench.1"});
    fixture.objects.update(0.5f);
    CHECK_FALSE(fixture.objects.offered(seat));
    fixture.objects.update(0.5f);
    CHECK(fixture.objects.offered(seat));
    CHECK(fixture.found(filter_of("sit")) == names{"bench.0", "bench.1"});
}

TEST_CASE("smart objects: destroying the user, the slot or the object releases its claim")
{
    smart_fixture fixture;
    fixture.add_object("bench", math::vec3{0.0f, 0.0f, 0.0f}, "bench", {"sit", "sit"});
    runtime::node& ann = fixture.add_user("ann");
    runtime::node& seat = fixture.slot("bench.0");
    REQUIRE(fixture.objects.claim(seat, ann) != 0);
    fixture.scene().destroy_node(ann);
    fixture.scenes.apply_deferred();
    fixture.objects.update(0.0f);
    CHECK(fixture.objects.claims() == 0);
    CHECK(fixture.log.back() == "released bench.0 by -");
    CHECK(fixture.objects.offered(seat));

    runtime::node& bob = fixture.add_user("bob");
    REQUIRE(fixture.objects.claim(fixture.slot("bench.1"), bob) != 0);
    fixture.scene().destroy_node(*fixture.scene().find(core::string_id{"bench"}));
    fixture.scenes.apply_deferred();
    fixture.objects.update(0.0f);
    CHECK(fixture.objects.claims() == 0);
    CHECK(fixture.log.back() == "released - by bob");
}

TEST_CASE("smart objects: a disabled object, or an inactive slot, offers nothing")
{
    smart_fixture fixture;
    runtime::node& bench = fixture.add_object("bench", math::vec3{0.0f, 0.0f, 0.0f}, "bench", {"sit", "sit"});
    runtime::node& ann = fixture.add_user("ann");
    bench.get_component<runtime::smart_object_component>()->enabled = false;
    CHECK(fixture.found(filter_of("sit")).empty());
    CHECK(fixture.objects.claim(fixture.slot("bench.0"), ann) == 0);

    bench.get_component<runtime::smart_object_component>()->enabled = true;
    fixture.slot("bench.1").set_active(false);
    CHECK(fixture.found(filter_of("sit")) == names{"bench.0"});
    bench.set_active(false);
    CHECK(fixture.found(filter_of("sit")).empty());
}

TEST_CASE("smart objects: claims, uses and releases are emitted in order")
{
    smart_fixture fixture;
    fixture.add_object("machine", math::vec3{0.0f, 0.0f, 0.0f}, "machine", {"buy"});
    runtime::node& ann = fixture.add_user("ann");
    const ai::smart_object_claim claim = fixture.objects.claim(fixture.slot("machine.0"), ann, "buy");
    CHECK(fixture.objects.use(claim));
    CHECK(fixture.objects.in_use(claim));
    CHECK(fixture.objects.release_all(ann) == 1);
    CHECK(fixture.log == names{"claimed machine.0 by ann", "used machine.0 by ann", "released machine.0 by ann"});
    CHECK_FALSE(fixture.objects.use(claim));
}

TEST_CASE("smart objects: the use_smart_object task claims, goes to, faces, uses and releases a slot")
{
    smart_fixture fixture;
    fixture.add_object("bench", math::vec3{3.0f, 4.0f, 0.0f}, "bench", {"sit", "sit"});
    runtime::node& ann = fixture.add_user("ann");
    std::string error;
    const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
        R"({"format": "alphaengine.behavior_tree", "version": 1, "root":
            {"type": "task", "task": "use_smart_object", "args": {"action": "sit", "tags": "bench", "duration": 1}}})",
        "test",
        &error);
    REQUIRE_MESSAGE(tree.has_value(), error);
    ai::tree_instance instance{std::make_shared<const assets::behavior_tree>(*tree)};

    // Claimed and, with no navigation agent, put there and used at once.
    CHECK(instance.tick(ann, &fixture.services, 0.25f) == ai::status::running);
    fixture.scenes.propagate_transforms();
    CHECK(fixture.log == names{"claimed bench.0 by ann", "used bench.0 by ann"});
    CHECK(ann.world_position().x == doctest::Approx(3.0));
    CHECK(ann.world_position().y == doctest::Approx(4.0));
    CHECK(ann.transform.get_rotation().z == doctest::Approx(-math::half_pi));
    // The loop lasts a second.
    CHECK(instance.tick(ann, &fixture.services, 0.25f) == ai::status::running);
    for (int i = 0; i < 3; ++i)
    {
        CHECK(instance.tick(ann, &fixture.services, 0.25f) == ai::status::running);
    }
    CHECK(fixture.objects.claims() == 1);
    CHECK(instance.tick(ann, &fixture.services, 0.25f) == ai::status::running);
    CHECK(instance.tick(ann, &fixture.services, 0.25f) == ai::status::success);
    CHECK(fixture.objects.claims() == 0);
    CHECK(fixture.log.back() == "released bench.0 by ann");

    // Halted mid-use, it releases its slot; with nothing offered it fails.
    CHECK(instance.tick(ann, &fixture.services, 0.25f) == ai::status::running);
    CHECK(fixture.objects.claims() == 1);
    instance.halt(ann, &fixture.services);
    CHECK(fixture.objects.claims() == 0);
    fixture.scene().find(core::string_id{"bench"})->get_component<runtime::smart_object_component>()->enabled = false;
    CHECK(instance.tick(ann, &fixture.services, 0.25f) == ai::status::failure);
}

TEST_CASE("smart objects: an environment query's smart_objects generator makes the offered slots")
{
    smart_fixture fixture;
    fixture.add_object("bench", math::vec3{2.0f, 0.0f, 0.0f}, "bench", {"sit", "sit"});
    fixture.add_object("machine", math::vec3{1.0f, 0.0f, 0.0f}, "machine", {"buy"});
    runtime::node& ann = fixture.add_user("ann");
    REQUIRE(fixture.objects.claim(fixture.slot("bench.0"), ann) != 0);
    std::string error;
    const std::optional<assets::env_query> query = assets::parse_env_query(
        R"({"format": "alphaengine.env_query", "version": 1,
            "generator": {"type": "smart_objects", "action": "sit", "tags": "bench", "radius": 10},
            "tests": [{"type": "distance", "score": {"prefer": "low"}}], "result": "sorted"})",
        "test",
        &error);
    REQUIRE_MESSAGE(query.has_value(), error);
    ai::query_request request;
    request.query = std::make_shared<const assets::env_query>(*query);
    request.owner = &ann;
    const ai::query_result result = fixture.queries.run_now(std::move(request));
    REQUIRE(result.items.size() == 1);
    CHECK(result.items[0].node.get() == &fixture.slot("bench.1"));
}
