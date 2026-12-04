// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

#include <core/log.hpp>
#include <core/math/vec3.hpp>
#include <core/settings_registry.hpp>
#include <runtime/physics/physics_events.hpp>
#include <runtime/physics/physics_layers.hpp>
#include <runtime/physics/physics_settings.hpp>
#include <tests/runtime/physics_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;

    constexpr std::uint32_t k_default = 0;
    constexpr std::uint32_t k_debris = 1;
    constexpr std::uint32_t k_triggers = 2;

    // Layers named default, debris and triggers, where triggers do not see debris.
    physics::collision_layers triggers_ignore_debris()
    {
        physics::collision_layers layers;
        layers.set_name(k_default, "default");
        layers.set_name(k_debris, "debris");
        layers.set_name(k_triggers, "triggers");
        layers.set_collides(k_triggers, k_debris, false);
        return layers;
    }
} // namespace

TEST_CASE("collision layers: every pair meets until the matrix says otherwise, both ways round")
{
    physics::collision_layers layers;
    for (std::uint32_t a = 0; a < physics::collision_layers::count; ++a)
    {
        CHECK(layers.mask(a) == 0xffffffffu);
    }
    layers.set_collides(3, 7, false);
    CHECK_FALSE(layers.collides(3, 7));
    CHECK_FALSE(layers.collides(7, 3));
    CHECK(layers.collides(3, 3));
    CHECK(layers.collides(7, 8));
    CHECK(layers.mask(3) == (0xffffffffu & ~(1u << 7)));

    layers.set_collides(5, 5, false);
    CHECK_FALSE(layers.collides(5, 5));
    layers.set_collides(7, 3, true);
    CHECK(layers.collides(3, 7));

    // A layer outside 0 to 31 meets every layer, and setting it changes nothing.
    layers.set_collides(40, 5, false);
    CHECK(layers.collides(40, 5));
    CHECK(layers.collides(5, 40));
    CHECK(layers.mask(40) == 0xffffffffu);
}

TEST_CASE("collision layers: a layer is found by its name or its number")
{
    physics::collision_layers layers;
    layers.set_name(4, "debris");
    CHECK(layers.name(4) == "debris");
    CHECK(layers.name(5).empty());
    CHECK(layers.name(99).empty());
    CHECK(layers.find("debris") == 4u);
    CHECK(layers.find("4") == 4u);
    CHECK(layers.find("31") == 31u);
    CHECK_FALSE(layers.find("32").has_value());
    CHECK_FALSE(layers.find("4x").has_value());
    CHECK_FALSE(layers.find("rubble").has_value());
    CHECK_FALSE(layers.find("").has_value());
}

TEST_CASE("collision layers: the physics settings name the layers and give each entry's partners")
{
    physics::physics_settings settings;
    settings.layers = {"default", "debris", "triggers", "player"};
    settings.collision_matrix["debris"] = {"default", "debris"};
    settings.collision_matrix["triggers"] = {"player", "0"};
    std::vector<std::string> problems;
    const physics::collision_layers layers = physics::resolve_collision_layers(settings, &problems);
    CHECK(problems.empty());
    CHECK(layers.name(3) == "player");

    CHECK(layers.collides(1, 0));
    CHECK(layers.collides(1, 1));
    CHECK_FALSE(layers.collides(1, 3));
    CHECK_FALSE(layers.collides(1, 2));
    CHECK(layers.collides(2, 3));
    CHECK(layers.collides(2, 0));
    CHECK_FALSE(layers.collides(2, 2));
    // A layer with no entry meets whatever the others' entries let it.
    CHECK(layers.collides(3, 3));
    CHECK(layers.collides(3, 0));
    CHECK(layers.collides(3, 20));
}

TEST_CASE("collision layers: what the settings cannot place is left out with the reason")
{
    physics::physics_settings settings;
    settings.layers = {"default", "debris", "debris"};
    settings.collision_matrix["rubble"] = {"default"};
    settings.collision_matrix["debris"] = {"default", "nowhere"};
    std::vector<std::string> problems;
    const physics::collision_layers layers = physics::resolve_collision_layers(settings, &problems);
    CHECK(problems.size() == 3);
    CHECK(layers.name(2).empty());
    CHECK(layers.collides(1, 0));
    CHECK_FALSE(layers.collides(1, 1));

    settings.layers.assign(33, "");
    settings.layers.back() = "one too many";
    settings.collision_matrix.clear();
    problems.clear();
    physics::resolve_collision_layers(settings, &problems);
    CHECK(problems.size() == 1);
}

TEST_CASE("collision layers: the physics section reads the layers and the matrix, a later layer over an earlier one")
{
    core::settings_registry registry;
    physics::physics_settings settings;
    physics::register_settings(registry, settings);

    // A project's settings, then the user's settings.json over them.
    CHECK(registry.apply_json(R"({"physics": {"layers": ["default", "debris", "triggers"],
                                              "collision_matrix": {"triggers": ["default"], "debris": [0, 1]}}})"));
    CHECK(registry.apply_json(R"({"physics": {"collision_matrix": {"debris": ["default", "debris", "triggers"]}}})"));
    CHECK(settings.layers == std::vector<std::string>{"default", "debris", "triggers"});
    CHECK(settings.collision_matrix.at("debris") == std::vector<std::string>{"default", "debris", "triggers"});
    CHECK(settings.collision_matrix.at("triggers") == std::vector<std::string>{"default"});

    const physics::collision_layers layers = physics::resolve_collision_layers(settings);
    CHECK_FALSE(layers.collides(k_triggers, k_debris));
    CHECK(layers.collides(k_triggers, k_default));
    CHECK_FALSE(layers.collides(k_triggers, k_triggers));
    CHECK(layers.collides(k_debris, k_debris));

    // An entry of the wrong kind is skipped with a warning; the rest of the section stays.
    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK(registry.apply_json(R"({"physics": {"layers": "default", "collision_matrix": {"debris": [true]},
                                              "gravity": 3}})"));
    CHECK(settings.layers.size() == 3);
    CHECK(settings.collision_matrix.at("debris").size() == 3);
}

TEST_CASE("collision layers: a body falls through a floor on a layer it does not meet")
{
    tests::physics_fixture fixture;
    physics::collision_layers layers;
    layers.set_collides(k_debris, 3, false);
    fixture.world.set_layers(layers);
    CHECK(fixture.world.layers() == layers);

    fixture.add_floor(3);
    physics::rigidbody_state& debris = fixture.add_cube(math::vec3{0.0f, 0.0f, 2.0f}, k_debris);
    physics::rigidbody_state& crate = fixture.add_cube(math::vec3{3.0f, 0.0f, 2.0f}, k_default);
    fixture.step(1.5);
    CHECK(tests::physics_fixture::position(debris).z < -2.0f);
    CHECK(tests::physics_fixture::position(crate).z == doctest::Approx(0.5f).epsilon(0.02));
}

TEST_CASE("collision layers: a trigger ignores the debris the matrix keeps from it and reports the rest")
{
    tests::physics_fixture fixture;
    fixture.world.set_layers(triggers_ignore_debris());
    physics::collider_state& trigger =
        fixture.add_box(math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{4.0f, 4.0f, 1.0f}, k_triggers);
    trigger.settings.is_trigger = true;
    std::vector<const runtime::node*> entered;
    trigger.listeners.add_trigger(
        [&entered](const physics::trigger_event& event)
        {
            if (event.phase == physics::contact_phase::enter)
            {
                entered.push_back(event.other);
            }
        });

    physics::rigidbody_state& debris = fixture.add_cube(math::vec3{-2.0f, 0.0f, 0.0f}, k_debris);
    physics::rigidbody_state& crate = fixture.add_cube(math::vec3{2.0f, 0.0f, 0.0f}, k_default);
    debris.settings.gravity_scale = 0.0f;
    crate.settings.gravity_scale = 0.0f;
    fixture.step(0.25);
    CHECK(entered == std::vector<const runtime::node*>{crate.owner});

    // Debris moved onto a layer the trigger meets is reported at the next step (its collider is the second).
    fixture.colliders[1].settings.layer = k_default;
    fixture.step(0.25);
    CHECK(entered == std::vector<const runtime::node*>{crate.owner, debris.owner});
}

TEST_CASE("collision layers: two bodies resting on each other part when the matrix stops their layers meeting")
{
    tests::physics_fixture fixture;
    fixture.add_floor(k_default);
    physics::rigidbody_state& debris = fixture.add_cube(math::vec3{0.0f, 0.0f, 0.5f}, k_debris);
    fixture.step(0.5);
    CHECK(tests::physics_fixture::position(debris).z == doctest::Approx(0.5f).epsilon(0.02));

    physics::collision_layers layers;
    layers.set_collides(k_debris, k_default, false);
    fixture.world.set_layers(layers);
    fixture.step(1.0);
    CHECK(tests::physics_fixture::position(debris).z < -1.0f);
}

TEST_CASE("collision layers: a character stands only on the floors its layer meets")
{
    tests::physics_fixture fixture;
    physics::collision_layers layers;
    layers.set_collides(4, 5, false);
    fixture.world.set_layers(layers);
    fixture.add_floor(5);
    fixture.add_box(math::vec3{10.0f, 0.0f, -0.5f}, math::vec3{2.0f, 2.0f, 0.5f}, 0);

    physics::character_settings ghost;
    ghost.layer = 4;
    physics::character_state& falling = fixture.add_character(math::vec3{0.0f, 0.0f, 0.5f}, ghost);
    physics::character_state& standing = fixture.add_character(math::vec3{10.0f, 0.0f, 0.5f}, ghost);
    fixture.step(1.0);
    CHECK(falling.owner->transform.get_position().z < -1.0f);
    CHECK(standing.ground == physics::ground_state::on_ground);
    CHECK(standing.owner->transform.get_position().z == doctest::Approx(0.0f).epsilon(0.05));

    // Moved to a layer that does not meet the floor under it, the standing character falls through.
    standing.settings.layer = 6;
    layers.set_collides(6, 0, false);
    layers.set_collides(6, 5, false);
    fixture.world.set_layers(layers);
    fixture.step(1.0);
    CHECK(standing.owner->transform.get_position().z < -1.0f);
}
