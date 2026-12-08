// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <assets/foliage.hpp>
#include <assets/foliage_layer.hpp>
#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/ray.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/foliage_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <tests/runtime/physics_fixture.hpp>

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;

    const math::vec3 k_down{0.0f, 0.0f, -1.0f};
    const math::vec3 k_along_y{0.0f, 1.0f, 0.0f};

    physics::instance_capsule capsule_at(float x, float y, float radius = 0.5f, float height = 4.0f)
    {
        physics::instance_capsule capsule;
        capsule.base = math::vec3{x, y, 0.0f};
        capsule.radius = radius;
        capsule.height = height;
        return capsule;
    }

    // Trees a plant to every 4 square metres over 40 x 20 metres of level
    // ground, each colliding as a capsule 0.3 metres across and 2 tall at
    // its own scale, on collision layer 3.
    constexpr std::string_view k_grove = R"({
        "format": "alphaengine.foliage_layer",
        "version": 1,
        "cell_size": 8,
        "area": { "min": [-20, -10], "max": [20, 10] },
        "collision_layer": 3,
        "types": [
            {
                "name": "tree",
                "levels": [ { "mesh": "quad:1x1" } ],
                "scatter": { "density": 0.25, "scale": [0.5, 1.5], "seed": 5 },
                "collision": { "radius": 0.3, "height": 2 }
            },
            {
                "name": "grass",
                "levels": [ { "mesh": "quad:1x1" } ],
                "scatter": { "density": 0.25, "seed": 6 }
            }
        ]
    })";

    // A scene whose services hold a physics world, stepped by hand.
    struct grove_fixture
    {
        grove_fixture()
        {
            physics.init(&events, jobs);
            services.physics = &physics;
            scenes.init();
        }

        ~grove_fixture()
        {
            scenes.quit();
            physics.quit();
        }

        grove_fixture(const grove_fixture&) = delete;
        grove_fixture& operator=(const grove_fixture&) = delete;
        grove_fixture(grove_fixture&&) = delete;
        grove_fixture& operator=(grove_fixture&&) = delete;

        void step()
        {
            physics.step(1.0 / 64.0);
        }

        // Whether a ray straight down onto (@p x, @p y) hits @p owner, with
        // the height it hits at.
        std::optional<float> hit_from_above(const runtime::node& owner,
                                            float x,
                                            float y,
                                            std::uint32_t mask = physics::world::all_layers) const
        {
            const std::optional<physics::raycast_hit> hit =
                physics.raycast(math::ray{math::vec3{x, y, 50.0f}, k_down}, 100.0f, false, mask);
            if (!hit.has_value() || hit->node != &owner)
            {
                return std::nullopt;
            }
            return hit->point.z;
        }

        core::event_bus events;
        core::job_pool jobs;
        runtime::physics::world physics;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
    };
} // namespace

TEST_CASE("physics instance colliders: groups of upright capsules are static bodies a query reports the owner of")
{
    tests::physics_fixture fixture;
    runtime::node& grove = fixture.scene.create_node();
    physics::instance_collider_state state;
    state.groups = {{capsule_at(0.0f, 0.0f)}, {capsule_at(10.0f, 0.0f), capsule_at(12.0f, 0.0f, 0.25f, 0.3f)}};
    fixture.world.attach(grove, state);
    CHECK(state.attached == &fixture.world);
    CHECK(state.owner == &grove);

    // Nothing is built before the next step.
    const math::ray toward_first{math::vec3{0.0f, -5.0f, 1.0f}, k_along_y};
    CHECK_FALSE(fixture.world.raycast(toward_first, 20.0f).has_value());
    fixture.world.step(tests::physics_fixture::step_seconds);

    // A capsule stands on its base, its side a radius from its axis, its
    // top a height above its base; a lone one is a body of its own, and a
    // short one is a sphere.
    std::optional<physics::raycast_hit> hit = fixture.world.raycast(toward_first, 20.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->node == &grove);
    CHECK(hit->point.y == doctest::Approx(-0.5f).epsilon(0.01));
    CHECK(hit->normal.y == doctest::Approx(-1.0f).epsilon(0.01));
    hit = fixture.world.raycast(math::ray{math::vec3{10.0f, 0.0f, 10.0f}, k_down}, 20.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->node == &grove);
    CHECK(hit->point.z == doctest::Approx(4.0f).epsilon(0.01));
    hit = fixture.world.raycast(math::ray{math::vec3{12.0f, 0.0f, 10.0f}, k_down}, 20.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->point.z == doctest::Approx(0.5f).epsilon(0.01));
    CHECK_FALSE(fixture.world.raycast(math::ray{math::vec3{0.0f, -5.0f, 4.5f}, k_along_y}, 20.0f).has_value());
    CHECK_FALSE(fixture.world.raycast(math::ray{math::vec3{5.0f, 0.0f, 10.0f}, k_down}, 20.0f).has_value());
    CHECK(fixture.world.overlap_sphere(math::vec3{10.0f, 0.6f, 1.0f}, 0.2f) == std::vector<runtime::node*>{&grove});
    // The bodies are not counted among the components' bodies.
    CHECK(fixture.world.body_count() == 0);

    // On a layer a mask leaves out, a query passes through them.
    state.layer = 4;
    ++state.revision;
    fixture.world.step(tests::physics_fixture::step_seconds);
    CHECK_FALSE(fixture.world.raycast(toward_first, 20.0f, false, 1u << 0).has_value());
    CHECK(fixture.world.raycast(toward_first, 20.0f, false, 1u << 4).has_value());

    // Inactive, they leave the world; active again, they come back.
    state.active = false;
    fixture.world.step(tests::physics_fixture::step_seconds);
    CHECK_FALSE(fixture.world.raycast(toward_first, 20.0f).has_value());
    state.active = true;
    fixture.world.step(tests::physics_fixture::step_seconds);
    CHECK(fixture.world.raycast(toward_first, 20.0f).has_value());

    // New groups replace the bodies at the next step.
    state.groups = {{capsule_at(20.0f, 0.0f)}};
    ++state.revision;
    fixture.world.step(tests::physics_fixture::step_seconds);
    CHECK_FALSE(fixture.world.raycast(toward_first, 20.0f).has_value());
    hit = fixture.world.raycast(math::ray{math::vec3{20.0f, 0.0f, 10.0f}, k_down}, 20.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->node == &grove);

    // Detached, they are gone at once.
    fixture.world.detach(state);
    CHECK(state.attached == nullptr);
    CHECK_FALSE(fixture.world.raycast(math::ray{math::vec3{20.0f, 0.0f, 10.0f}, k_down}, 20.0f).has_value());
}

TEST_CASE("physics instance colliders: a body pushed into a capsule stops at it")
{
    tests::physics_fixture fixture;
    fixture.add_floor();
    runtime::node& grove = fixture.scene.create_node();
    physics::instance_collider_state state;
    state.groups = {{capsule_at(0.0f, 0.0f), capsule_at(0.0f, 20.0f)}};
    fixture.world.attach(grove, state);

    // Two cubes slide along +Y: one at a capsule, one beside it, past
    // where the capsule stands.
    physics::rigidbody_state& blocked = fixture.add_cube(math::vec3{0.0f, -3.0f, 0.5f});
    physics::rigidbody_state& free = fixture.add_cube(math::vec3{3.0f, -3.0f, 0.5f});
    blocked.linear_velocity = math::vec3{0.0f, 8.0f, 0.0f};
    free.linear_velocity = math::vec3{0.0f, 8.0f, 0.0f};
    fixture.step(2.0);
    CHECK(tests::physics_fixture::position(blocked).y < -0.9f);
    CHECK(tests::physics_fixture::position(free).y > 0.5f);
}

TEST_CASE("foliage component: the plants of a type with a collision stand as capsules in the physics world")
{
    grove_fixture fixture;
    runtime::scene& scene = fixture.scenes.persistent_scene();
    runtime::node& grove = scene.create_node(core::string_id{"grove"});
    grove.transform.set_position(math::vec3{100.0f, 0.0f, 0.0f});
    scene.propagate_transforms();

    std::string error;
    std::optional<assets::foliage_layer> layer = assets::parse_foliage_layer(k_grove, &error);
    REQUIRE_MESSAGE(layer.has_value(), error);
    REQUIRE(layer->types[0].collision.has_value());
    CHECK(layer->collision_layer == 3);
    runtime::foliage_component made;
    made.set_layer(std::move(*layer));
    runtime::foliage_component* foliage = grove.add_component(std::move(made));
    REQUIRE(foliage != nullptr);
    const physics::instance_collider_state* colliders = foliage->colliders();
    REQUIRE(colliders != nullptr);
    CHECK(colliders->attached == &fixture.physics);

    // The extraction scatters the plants and places a capsule for each
    // tree, none for the grass, grouped by the cells of the layer's grid.
    foliage->extract(grove);
    std::size_t trees = 0;
    for (const assets::foliage_instance& plant : foliage->instances())
    {
        trees += plant.type == 0 ? 1 : 0;
    }
    REQUIRE(trees > 0);
    REQUIRE(trees < foliage->instances().size());
    std::size_t capsules = 0;
    for (const std::vector<physics::instance_capsule>& group : colliders->groups)
    {
        CHECK_FALSE(group.empty());
        capsules += group.size();
    }
    CHECK(capsules == trees);
    CHECK(colliders->groups.size() > 1);
    CHECK(colliders->groups.size() <= 24);
    CHECK(colliders->layer == 3);

    const assets::foliage_instance* tree = nullptr;
    for (const assets::foliage_instance& plant : foliage->instances())
    {
        if (plant.type == 0)
        {
            tree = &plant;
            break;
        }
    }
    REQUIRE(tree != nullptr);
    const float top = 2.0f * tree->scale;
    const physics::instance_capsule& first = colliders->groups.front().front();
    CHECK(first.base.x == doctest::Approx(100.0f + tree->position.x));
    CHECK(first.radius == doctest::Approx(0.3f * tree->scale));
    CHECK(first.height == doctest::Approx(top));

    // After a step a ray down onto the tree hits the top of its capsule,
    // on the layer's collision layer alone.
    const uint64_t revision = colliders->revision;
    fixture.step();
    std::optional<float> height = fixture.hit_from_above(grove, 100.0f + tree->position.x, tree->position.y);
    REQUIRE(height.has_value());
    CHECK(*height == doctest::Approx(top).epsilon(0.01));
    CHECK_FALSE(fixture.hit_from_above(grove, 100.0f + tree->position.x, tree->position.y, 1u << 0).has_value());

    // An extraction with nothing changed places nothing again.
    foliage->extract(grove);
    CHECK(colliders->revision == revision);

    // Moving the node moves the capsules with it.
    grove.transform.set_position(math::vec3{100.0f, 0.0f, 5.0f});
    scene.propagate_transforms();
    foliage->extract(grove);
    CHECK(colliders->revision > revision);
    fixture.step();
    height = fixture.hit_from_above(grove, 100.0f + tree->position.x, tree->position.y);
    REQUIRE(height.has_value());
    CHECK(*height == doctest::Approx(5.0f + top).epsilon(0.01));

    // An inactive layer collides with nothing.
    grove.set_active(false);
    fixture.step();
    CHECK_FALSE(fixture.hit_from_above(grove, 100.0f + tree->position.x, tree->position.y).has_value());
    grove.set_active(true);
    fixture.step();
    CHECK(fixture.hit_from_above(grove, 100.0f + tree->position.x, tree->position.y).has_value());

    // Removing the component takes its bodies out of the world. The tree
    // is one of the component's instances, so its position is kept first.
    const math::vec3 tree_position = tree->position;
    grove.remove_component<runtime::foliage_component>();
    CHECK_FALSE(fixture.hit_from_above(grove, 100.0f + tree_position.x, tree_position.y).has_value());
}

TEST_CASE("foliage component: a brush paints onto the colliders below a layer with no terrain")
{
    grove_fixture fixture;
    runtime::scene& scene = fixture.scenes.persistent_scene();

    // A slab whose top is 2 metres up, beside open ground with nothing below.
    runtime::node& slab = scene.create_node(core::string_id{"slab"});
    slab.transform.set_position(math::vec3{0.0f, 0.0f, 1.5f});
    scene.propagate_transforms();
    physics::collider_state shape;
    shape.settings.fit_to_mesh = false;
    shape.settings.half_extents = math::vec3{10.0f, 10.0f, 0.5f};
    fixture.physics.attach(slab, shape);

    // The layer stands a metre up; its own capsules are left out of the
    // ground a brush paints on.
    runtime::node& grove = scene.create_node(core::string_id{"grove"});
    grove.transform.set_position(math::vec3{0.0f, 0.0f, 1.0f});
    scene.propagate_transforms();
    std::string error;
    std::optional<assets::foliage_layer> layer = assets::parse_foliage_layer(k_grove, &error);
    REQUIRE_MESSAGE(layer.has_value(), error);
    layer->area.reset();
    runtime::foliage_component made;
    made.set_layer(std::move(*layer));
    runtime::foliage_component* foliage = grove.add_component(std::move(made));
    REQUIRE(foliage != nullptr);
    fixture.step();

    const std::size_t placed = foliage->paint(grove, math::vec2{0.0f, 0.0f}, 4.0f, 0);
    REQUIRE(placed > 0);
    for (const assets::foliage_instance& plant : foliage->instances())
    {
        // In the layer's space, a metre below the slab's top.
        CHECK(plant.position.z == doctest::Approx(1.0f).epsilon(0.01));
    }
    foliage->extract(grove);
    fixture.step();
    CHECK(foliage->paint(grove, math::vec2{0.0f, 0.0f}, 4.0f, 0) == placed);

    // Past the slab's edge there is no ground to stand on.
    CHECK(foliage->paint(grove, math::vec2{40.0f, 0.0f}, 4.0f, 0) == 0);
    fixture.physics.detach(shape);
}
