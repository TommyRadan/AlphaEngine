// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <assets/behavior_tree.hpp>
#include <assets/state_tree.hpp>
#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/ai/perception.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/perception_component.hpp>
#include <runtime/components/state_tree_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

// A seer and its targets in a scene whose services hold a physics world (the
// lines of sight) and the perception world, updated by hand as the engine's
// perception system would.

namespace
{
    namespace math = core::math;

    struct perception_fixture
    {
        perception_fixture()
        {
            physics.init(&events, jobs);
            services.physics = &physics;
            services.perception = &perception;
            scenes.init();
            seer = &scene().create_node(core::string_id{"guard"});
            std::string error;
            const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
                R"({"format": "alphaengine.behavior_tree", "version": 1, "root": {"type": "wait", "seconds": 100}})",
                "test",
                &error);
            REQUIRE(tree.has_value());
            seer->add_component(runtime::behavior_tree_component{std::make_shared<const assets::behavior_tree>(*tree)});
            runtime::perception_settings settings;
            settings.update_interval = 0.0f;
            seer->add_component(runtime::perception_component{settings});
        }

        ~perception_fixture()
        {
            scenes.quit();
            physics.quit();
        }

        perception_fixture(const perception_fixture&) = delete;
        perception_fixture& operator=(const perception_fixture&) = delete;

        runtime::scene& scene()
        {
            return scenes.persistent_scene();
        }

        runtime::node& add_target(const math::dvec3& position, const char* name = "thief")
        {
            runtime::node& made = scene().create_node(core::string_id{name});
            made.transform.set_position(position);
            made.add_component(runtime::perceivable_component{});
            return made;
        }

        runtime::node& add_wall(const math::dvec3& position, const math::vec3& half_extents)
        {
            runtime::node& made = scene().create_node(core::string_id{"wall"});
            made.transform.set_position(position);
            made.add_component(runtime::collider_component::box(half_extents));
            return made;
        }

        // The scene settled, the bodies in the physics world, and one perception update of @p seconds.
        void update(float seconds = 0.1f)
        {
            scenes.apply_deferred();
            scenes.propagate_transforms();
            physics.step(1.0 / 64.0);
            perception.update(scenes, &physics, seconds);
        }

        runtime::perception_component& sense()
        {
            return *seer->get_component<runtime::perception_component>();
        }

        runtime::ai::blackboard& board()
        {
            return *seer->get_component<runtime::behavior_tree_component>()->board();
        }

        core::event_bus events;
        core::job_pool jobs;
        runtime::physics::world physics;
        runtime::ai::perception_world perception;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
        runtime::node* seer{nullptr};
    };
} // namespace

TEST_CASE("perception: a seer sees a target ahead of it, not one behind a wall, behind it or beyond its range")
{
    perception_fixture fixture;
    runtime::node& thief = fixture.add_target(math::vec3{8.0f, 0.0f, 0.0f});
    fixture.update();
    CHECK(fixture.sense().sees(thief));
    CHECK(fixture.sense().target() == &thief);
    CHECK(fixture.board().get_node("target") == &thief);
    CHECK(fixture.board().get_position("last_seen")->x == doctest::Approx(8.0f));

    // A wall between them.
    runtime::node& wall = fixture.add_wall(math::vec3{4.0f, 0.0f, 1.5f}, math::vec3{0.25f, 3.0f, 1.5f});
    fixture.update();
    CHECK_FALSE(fixture.sense().sees(thief));
    CHECK_FALSE(fixture.board().has("target"));
    // It remembers where it last saw the thief.
    CHECK(fixture.board().get_position("last_seen")->x == doctest::Approx(8.0f));
    fixture.scene().destroy_node(wall);

    // Behind it, and beyond its range.
    thief.transform.set_position(math::vec3{-6.0f, 0.0f, 0.0f});
    fixture.update();
    CHECK_FALSE(fixture.sense().sees(thief));
    thief.transform.set_position(math::vec3{30.0f, 0.0f, 0.0f});
    fixture.update();
    CHECK_FALSE(fixture.sense().sees(thief));

    // Turned to face it, within range again: seen.
    thief.transform.set_position(math::vec3{-6.0f, 0.0f, 0.0f});
    fixture.seer->transform.set_rotation(math::vec3{0.0f, 0.0f, 3.14159265f});
    fixture.update();
    CHECK(fixture.sense().sees(thief));
}

TEST_CASE("perception: a seer 100 km from the origin sees and hears as one at it")
{
    const math::dvec3 offset{100000.37, -100000.81, 0.0};
    perception_fixture fixture;
    fixture.seer->transform.set_position(offset);
    runtime::node& thief = fixture.add_target(offset + math::dvec3{8.0, 0.0, 0.0});
    fixture.update();
    CHECK(fixture.sense().sees(thief));
    CHECK(fixture.board().get_position("last_seen")->x == doctest::Approx(offset.x + 8.0).epsilon(1e-7));

    // A wall between them blocks the look; one beside the line of sight does not.
    runtime::node& wall = fixture.add_wall(offset + math::dvec3{4.0, 0.0, 1.5}, math::vec3{0.25f, 3.0f, 1.5f});
    fixture.update();
    CHECK_FALSE(fixture.sense().sees(thief));
    fixture.scene().destroy_node(wall);
    fixture.add_wall(offset + math::dvec3{4.0, 3.5, 1.5}, math::vec3{0.25f, 3.0f, 1.5f});
    fixture.update();
    CHECK(fixture.sense().sees(thief));

    // A noise just within its hearing range is heard.
    fixture.perception.emit_noise(offset + math::dvec3{-5.0, 0.0, 0.0}, 20.0f);
    fixture.update();
    CHECK(fixture.board().get_position("heard")->x == doctest::Approx(offset.x - 5.0).epsilon(1e-7));
}

TEST_CASE("perception: a seer with a state tree and no behaviour tree writes into the state tree's blackboard")
{
    perception_fixture fixture;
    fixture.seer->remove_component<runtime::behavior_tree_component>();
    std::string error;
    const std::optional<assets::state_tree> tree = assets::parse_state_tree(
        R"({"format": "alphaengine.state_tree", "version": 1, "root": {"name": "watch"}})", "test", &error);
    REQUIRE_MESSAGE(tree.has_value(), error);
    auto* states =
        fixture.seer->add_component(runtime::state_tree_component{std::make_shared<const assets::state_tree>(*tree)});
    REQUIRE(states != nullptr);
    runtime::node& thief = fixture.add_target(math::vec3{8.0f, 0.0f, 0.0f});
    fixture.update();
    REQUIRE(states->board() != nullptr);
    CHECK(states->board()->get_node("target") == &thief);
    CHECK(states->board()->get_position("last_seen").has_value());
}

TEST_CASE("perception: a target out of sight is remembered for its memory, then forgotten")
{
    perception_fixture fixture;
    runtime::perception_settings settings = fixture.sense().settings();
    settings.memory_seconds = 1.0f;
    fixture.sense().set_settings(settings);
    runtime::node& thief = fixture.add_target(math::vec3{6.0f, 0.0f, 0.0f});
    fixture.update();
    REQUIRE(fixture.sense().sees(thief));
    thief.transform.set_position(math::vec3{-6.0f, 0.0f, 0.0f});
    fixture.update(0.5f);
    CHECK(fixture.sense().last_seen().has_value());
    CHECK(fixture.board().has("last_seen"));
    fixture.update(0.75f);
    CHECK_FALSE(fixture.sense().last_seen().has_value());
    CHECK_FALSE(fixture.board().has("last_seen"));
    CHECK(fixture.sense().targets().empty());
}

TEST_CASE("perception: a seer hears a noise within its range and the noise's, not its own, and forgets it")
{
    perception_fixture fixture;
    runtime::perception_settings settings = fixture.sense().settings();
    settings.hearing_range = 8.0f;
    settings.memory_seconds = 1.0f;
    fixture.sense().set_settings(settings);

    fixture.perception.emit_noise(math::vec3{0.0f, 5.0f, 0.0f}, 2.0f);
    fixture.update();
    CHECK_FALSE(fixture.sense().heard().has_value());

    fixture.perception.emit_noise(math::vec3{0.0f, 12.0f, 0.0f}, 50.0f);
    fixture.update();
    CHECK_FALSE(fixture.sense().heard().has_value());

    fixture.perception.emit_noise(math::vec3{0.0f, 5.0f, 0.0f}, 10.0f, fixture.seer);
    fixture.update();
    CHECK_FALSE(fixture.sense().heard().has_value());

    fixture.perception.emit_noise(math::vec3{0.0f, 5.0f, 0.0f}, 10.0f);
    CHECK(fixture.perception.noises().size() == 1);
    fixture.update();
    REQUIRE(fixture.sense().heard().has_value());
    CHECK(fixture.sense().heard()->y == doctest::Approx(5.0f));
    CHECK(fixture.board().get_position("heard")->y == doctest::Approx(5.0f));
    CHECK(fixture.perception.noises().empty());
    fixture.update(1.5f);
    CHECK_FALSE(fixture.sense().heard().has_value());
    CHECK_FALSE(fixture.board().has("heard"));
}

TEST_CASE("perception: a seer looks at its update interval, and writes the keys its settings name")
{
    perception_fixture fixture;
    runtime::perception_settings settings = fixture.sense().settings();
    settings.update_interval = 0.5f;
    settings.target_key = "enemy";
    settings.last_seen_key = "";
    fixture.sense().set_settings(settings);
    runtime::node& thief = fixture.add_target(math::vec3{6.0f, 0.0f, 0.0f});
    fixture.update(0.1f);
    CHECK(fixture.sense().sees(thief));
    CHECK(fixture.board().get_node("enemy") == &thief);
    CHECK_FALSE(fixture.board().has("target"));
    CHECK_FALSE(fixture.board().has("last_seen"));

    // Out of view, but not looked again until the interval has passed.
    thief.transform.set_position(math::vec3{-6.0f, 0.0f, 0.0f});
    fixture.update(0.2f);
    CHECK(fixture.sense().sees(thief));
    fixture.update(0.3f);
    CHECK_FALSE(fixture.sense().sees(thief));
    CHECK_FALSE(fixture.board().has("enemy"));
}

TEST_CASE("perception: the components are registered under the names scene files use")
{
    const runtime::type_registry& registry = runtime::default_type_registry();
    const runtime::type_info* perception = registry.find(std::string_view{"perception"});
    REQUIRE(perception != nullptr);
    CHECK(perception->find_field("sight_range") != nullptr);
    CHECK(perception->find_field("target_key") != nullptr);
    const runtime::type_info* perceivable = registry.find(std::string_view{"perceivable"});
    REQUIRE(perceivable != nullptr);
    CHECK(perceivable->find_field("aim_height") != nullptr);
}

TEST_CASE("perception: a seer sees the perceivable nodes of every enabled scene")
{
    perception_fixture fixture;
    runtime::scene& level = fixture.scenes.load(core::string_id{"level"}, runtime::load_mode::additive);
    runtime::node& thief = level.create_node(core::string_id{"thief"});
    thief.transform.set_position(math::vec3{7.0f, 0.0f, 0.0f});
    thief.add_component(runtime::perceivable_component{});
    fixture.update();
    CHECK(fixture.sense().sees(thief));
    CHECK(fixture.board().get_node("target") == &thief);
}

TEST_CASE("perception: the bodies of the seer's and the target's hierarchies do not block sight, a wall does")
{
    perception_fixture fixture;
    // A head collider on a child of the seer, around its eye.
    runtime::node& head = fixture.scene().create_node(core::string_id{"head"}, fixture.seer);
    head.transform.set_position(math::vec3{0.0f, 0.0f, 1.6f});
    head.add_component(runtime::collider_component::box(math::vec3{0.3f, 0.3f, 0.3f}));
    // Hitboxes on a child of the target, around where it is looked at.
    runtime::node& thief = fixture.add_target(math::vec3{8.0f, 0.0f, 0.0f});
    runtime::node& hitbox = fixture.scene().create_node(core::string_id{"hitbox"}, &thief);
    hitbox.transform.set_position(math::vec3{0.0f, 0.0f, 1.0f});
    hitbox.add_component(runtime::collider_component::box(math::vec3{0.5f, 0.5f, 1.0f}));
    fixture.update();
    CHECK(fixture.sense().sees(thief));

    fixture.add_wall(math::vec3{4.0f, 0.0f, 1.5f}, math::vec3{0.25f, 3.0f, 1.5f});
    fixture.update();
    CHECK_FALSE(fixture.sense().sees(thief));
}

TEST_CASE("perception: where it last saw a target follows the nearest of those seen at one look")
{
    perception_fixture fixture;
    runtime::node& far = fixture.add_target(math::vec3{10.0f, 0.0f, 0.0f}, "far");
    runtime::node& near = fixture.add_target(math::vec3{-5.0f, 0.0f, 0.0f}, "near");
    fixture.update();
    REQUIRE(fixture.sense().sees(far));
    REQUIRE_FALSE(fixture.sense().sees(near));
    near.transform.set_position(math::vec3{5.0f, 0.0f, 0.0f});
    fixture.update();
    REQUIRE(fixture.sense().sees(near));
    CHECK(fixture.sense().target() == &near);
    CHECK(fixture.sense().last_seen()->x == doctest::Approx(5.0f));
    // Both out of sight together: the search goes to the nearer one's place.
    far.transform.set_position(math::vec3{-10.0f, 0.0f, 0.0f});
    near.transform.set_position(math::vec3{-5.0f, 0.0f, 0.0f});
    fixture.update();
    CHECK_FALSE(fixture.board().has("target"));
    CHECK(fixture.board().get_position("last_seen")->x == doctest::Approx(5.0f));
}

TEST_CASE("perception: a key is written when the seer perceives anew, so a tree may clear it")
{
    perception_fixture fixture;
    runtime::node& thief = fixture.add_target(math::vec3{6.0f, 0.0f, 0.0f});
    fixture.update();
    thief.transform.set_position(math::vec3{-6.0f, 0.0f, 0.0f});
    fixture.update();
    REQUIRE(fixture.board().has("last_seen"));
    // A search done: the tree clears the key, and it stays clear.
    fixture.board().erase("last_seen");
    fixture.update();
    fixture.update();
    CHECK_FALSE(fixture.board().has("last_seen"));
    // Seen again somewhere else: written again.
    thief.transform.set_position(math::vec3{7.0f, 1.0f, 0.0f});
    fixture.update();
    CHECK(fixture.board().get_position("last_seen")->x == doctest::Approx(7.0f));

    // The same noise heard again after the tree cleared it is written again.
    fixture.perception.emit_noise(math::vec3{0.0f, 5.0f, 0.0f}, 10.0f);
    fixture.update();
    REQUIRE(fixture.board().has("heard"));
    fixture.board().erase("heard");
    fixture.update();
    CHECK_FALSE(fixture.board().has("heard"));
    fixture.perception.emit_noise(math::vec3{0.0f, 5.0f, 0.0f}, 10.0f);
    fixture.update();
    CHECK(fixture.board().get_position("heard")->y == doctest::Approx(5.0f));

    // A key renamed: what it wrote under the old name goes.
    REQUIRE(fixture.board().has("target"));
    runtime::perception_settings settings = fixture.sense().settings();
    settings.target_key = "enemy";
    fixture.sense().set_settings(settings);
    fixture.update();
    CHECK_FALSE(fixture.board().has("target"));
    CHECK(fixture.board().get_node("enemy") == &thief);
}

TEST_CASE("perception: a target destroyed or deactivated while remembered is forgotten")
{
    perception_fixture fixture;
    runtime::node& thief = fixture.add_target(math::vec3{6.0f, 0.0f, 0.0f}, "thief");
    runtime::node& other = fixture.add_target(math::vec3{7.0f, 2.0f, 0.0f}, "other");
    fixture.update();
    REQUIRE(fixture.sense().targets().size() == 2);
    thief.set_active(false);
    fixture.update();
    CHECK_FALSE(fixture.sense().sees(thief));
    CHECK(fixture.sense().targets().size() == 1);
    fixture.scene().destroy_node(other);
    fixture.update();
    CHECK(fixture.sense().targets().empty());
    CHECK_FALSE(fixture.board().has("target"));
    CHECK_FALSE(fixture.board().has("last_seen"));
}

TEST_CASE("perception: it remembers what made the noise it heard, until the source is gone")
{
    perception_fixture fixture;
    runtime::node& bell = fixture.scene().create_node(core::string_id{"bell"});
    fixture.perception.emit_noise(math::vec3{0.0f, 5.0f, 0.0f}, 10.0f, &bell);
    fixture.update();
    CHECK(fixture.sense().heard_source() == &bell);
    CHECK(fixture.board().get_node("heard_source") == &bell);
    fixture.scene().destroy_node(bell);
    fixture.update();
    CHECK(fixture.sense().heard().has_value());
    CHECK(fixture.sense().heard_source() == nullptr);
    CHECK_FALSE(fixture.board().has("heard_source"));

    // Noises wait for the update, the newest kept.
    for (std::size_t index = 0; index < runtime::ai::max_noises + 10; ++index)
    {
        fixture.perception.emit_noise(math::vec3{static_cast<float>(index), 0.0f, 0.0f}, 1.0f);
    }
    CHECK(fixture.perception.noises().size() == runtime::ai::max_noises);
    CHECK(fixture.perception.noises().back().position.x ==
          doctest::Approx(static_cast<float>(runtime::ai::max_noises + 9)));
}

TEST_CASE("perception: a behaviour tree branches on what its seer perceives")
{
    perception_fixture fixture;
    std::string error;
    const std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(
        R"({"format": "alphaengine.behavior_tree", "version": 1, "root": {"type": "selector", "children": [
            {"type": "reactive_sequence", "children": [
                {"type": "condition", "condition": "is_set", "args": {"key": "target"}},
                {"type": "task", "task": "set", "args": {"key": "mode", "value": "chase"}}]},
            {"type": "task", "task": "set", "args": {"key": "mode", "value": "patrol"}}]}})",
        "test",
        &error);
    REQUIRE_MESSAGE(tree.has_value(), error);
    auto* component = fixture.seer->get_component<runtime::behavior_tree_component>();
    component->set_tree(std::make_shared<const assets::behavior_tree>(*tree));
    runtime::node& thief = fixture.add_target(math::vec3{-6.0f, 0.0f, 0.0f});
    const auto frame = [&]()
    {
        fixture.update();
        runtime::tick_behavior_trees(fixture.scenes, 0.1f);
        return fixture.board().get_string("mode");
    };
    CHECK(frame() == "patrol");
    thief.transform.set_position(math::vec3{6.0f, 0.0f, 0.0f});
    CHECK(frame() == "chase");
    thief.transform.set_position(math::vec3{-6.0f, 0.0f, 0.0f});
    CHECK(frame() == "patrol");
}

TEST_CASE("perception: a scene file keeps a seer's settings")
{
    tests::temporary_directory directory;
    perception_fixture fixture;
    runtime::perception_settings settings = fixture.sense().settings();
    settings.sight_range = 22.5f;
    settings.sight_layers = 0x80000005u;
    settings.target_key = "enemy";
    settings.heard_source_key = "";
    fixture.sense().set_settings(settings);
    fixture.add_target(math::vec3{1.0f, 0.0f, 0.0f}).get_component<runtime::perceivable_component>()->aim_height =
        1.75f;
    const std::filesystem::path file = directory.path() / "seers.scene.json";
    REQUIRE(runtime::save_scene(fixture.scene(), file));
    runtime::scene* loaded = runtime::load_scene(fixture.scenes, file, true);
    REQUIRE(loaded != nullptr);
    runtime::node* guard = loaded->find(core::string_id{"guard"});
    REQUIRE(guard != nullptr);
    const runtime::perception_component* read = guard->get_component<runtime::perception_component>();
    REQUIRE(read != nullptr);
    CHECK(read->settings().sight_range == doctest::Approx(22.5f));
    CHECK(read->settings().sight_layers == 0x80000005u);
    CHECK(read->settings().target_key == "enemy");
    CHECK(read->settings().heard_source_key.empty());
    CHECK(read->settings().last_seen_key == "last_seen");
    runtime::node* thief = loaded->find(core::string_id{"thief"});
    REQUIRE(thief != nullptr);
    CHECK(thief->get_component<runtime::perceivable_component>()->aim_height == doctest::Approx(1.75f));
}
