// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <memory>
#include <vector>

#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/math.hpp>
#include <core/math/vec4.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/soft_body_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/wind.hpp>

// A figure with an animator and a cape skinned to its chest, in a scene whose services hold a physics world, stepped
// by hand as the engine's stages are: the components' fixed updates hand the cape its joint, the world steps, the
// animators advance and write their poses. The cape is handed its shape in code, so no GPU is needed.

namespace
{
    namespace math = core::math;
    namespace physics = runtime::physics;
    using runtime::animation::no_joint;
    using runtime::animation::skeleton_joint;

    constexpr double k_step_seconds = 1.0 / 60.0;

    skeleton_joint joint(const char* name, std::size_t parent, const math::vec3& translation)
    {
        skeleton_joint made;
        made.name = name;
        made.parent = parent;
        made.bind_pose.translation = translation;
        return made;
    }

    math::vec3 translation_of(const math::mat4& m)
    {
        return math::vec3{m.m[12], m.m[13], m.m[14]};
    }

    struct caped_figure
    {
        caped_figure()
        {
            physics.init(&events, jobs);
            services.physics = &physics;
            scenes.init();

            const auto skeleton = std::make_shared<const runtime::animation::skeleton>(std::vector<skeleton_joint>{
                joint("hips", no_joint, math::vec3{0.0f, 0.0f, 1.0f}),
                joint("chest", 0, math::vec3{0.0f, 0.0f, 0.5f}),
            });
            figure = &scene().create_node(core::string_id{"figure"});
            hips = &scene().create_node(core::string_id{"hips"}, figure);
            hips->transform.set_trs(skeleton->joints()[0].bind_pose);
            chest = &scene().create_node(core::string_id{"chest"}, hips);
            chest->transform.set_trs(skeleton->joints()[1].bind_pose);
            runtime::animator_component animator{skeleton, {}};
            animator.bind_node(0, *hips);
            animator.bind_node(1, *chest);
            hips->add_component(std::move(animator));

            // A cape of 0.8 x 1.0 metres, 16 x 20 quads, hanging behind the chest (its -X side) from its shoulders:
            // the plane stood up in the YZ plane, its top edge (+Y in the plane) level with the chest and its front
            // (+Z in the plane) facing away from the chest, so the back stop lies on the chest's side.
            cape = &scene().create_node(core::string_id{"cape"}, chest);
            cape->transform.set_position(math::vec3{-0.15f, 0.0f, -0.5f});
            cape->transform.set_quaternion(math::quat_from_basis(
                math::vec3{0.0f, -1.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f}, math::vec3{-1.0f, 0.0f, 0.0f}));
            physics::soft_body_settings settings;
            settings.mass = 0.6f;
            settings.stretch_compliance = 1.0e-5f;
            settings.shear_compliance = 1.0e-5f;
            settings.back_stop_distance = 0.02f;
            settings.back_stop_radius = 1.0f;
            runtime::soft_body_component body{settings, physics::soft_body_pin::max_y};
            REQUIRE(body.set_mesh_data(assets::mesh_generators::generate(assets::mesh_generators::plane{
                .width = 0.8f, .height = 1.0f, .width_segments = 16, .height_segments = 20})));
            body.set_skin_joint("chest");
            body.set_skin_max_distance(0.4f);
            cape->add_component(std::move(body));
            scenes.propagate_transforms();
        }

        ~caped_figure()
        {
            scenes.quit();
            physics.quit();
        }

        caped_figure(const caped_figure&) = delete;
        caped_figure& operator=(const caped_figure&) = delete;
        caped_figure(caped_figure&&) = delete;
        caped_figure& operator=(caped_figure&&) = delete;

        runtime::scene& scene()
        {
            return scenes.persistent_scene();
        }

        runtime::soft_body_component& body()
        {
            return *cape->get_component<runtime::soft_body_component>();
        }

        runtime::animator_component& animator()
        {
            return *hips->get_component<runtime::animator_component>();
        }

        // One fixed step as the engine's stages run it; returns how long the physics step took, in milliseconds.
        double step()
        {
            scenes.apply_deferred();
            scenes.fixed_update();
            const auto start = std::chrono::steady_clock::now();
            physics.step(k_step_seconds);
            const double took =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            runtime::advance_animators(scenes, nullptr, nullptr, k_step_seconds);
            animator().apply(1.0);
            scenes.propagate_transforms();
            return took;
        }

        core::event_bus events;
        core::job_pool jobs;
        physics::world physics;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
        runtime::node* figure{nullptr};
        runtime::node* hips{nullptr};
        runtime::node* chest{nullptr};
        runtime::node* cape{nullptr};
    };
} // namespace

TEST_CASE("soft body component: a cape follows its wearer's chest and swings behind it")
{
    caped_figure fixture;
    fixture.step();
    REQUIRE(fixture.body().is_skinned());
    fixture.step();
    REQUIRE(fixture.body().is_simulated());
    const std::shared_ptr<const physics::soft_body_mesh> mesh = fixture.body().mesh();
    REQUIRE(mesh != nullptr);
    REQUIRE(mesh->skinned());

    // Where each shoulder particle sits relative to the chest, as bound.
    const math::mat4 chest_at_bind = fixture.chest->world_matrix();
    const math::mat4 to_chest = math::inverse(chest_at_bind);
    std::vector<math::vec3> held;
    for (std::size_t i = 0; i < mesh->positions.size(); ++i)
    {
        if (mesh->max_distances[i] == 0.0f)
        {
            const math::vec3 p = fixture.body().particle_position(i);
            const math::vec4 local = to_chest * math::vec4{p.x, p.y, p.z, 1.0f};
            held.push_back(math::vec3{local.x, local.y, local.z});
        }
    }
    REQUIRE(held.size() == 17);

    // The figure walks a circle of two metres' radius, turning to face the way it goes, at two metres a second.
    double stepping = 0.0;
    int steps = 0;
    float swing = 0.0f;
    for (int i = 0; i < 60 * 6; ++i)
    {
        const float angle = static_cast<float>(i + 1) * static_cast<float>(k_step_seconds);
        fixture.figure->transform.set_position(math::vec3{2.0f * std::cos(angle), 2.0f * std::sin(angle), 0.0f});
        fixture.figure->transform.set_quaternion(math::quat_from_euler(math::vec3{0.0f, 0.0f, angle + math::half_pi}));
        fixture.scenes.propagate_transforms();
        stepping += fixture.step();
        ++steps;

        const math::mat4 chest = fixture.chest->world_matrix();
        std::size_t k = 0;
        for (std::size_t p = 0; p < mesh->positions.size(); ++p)
        {
            const math::vec3 at = fixture.body().particle_position(p);
            REQUIRE(std::isfinite(at.x));
            REQUIRE(std::isfinite(at.y));
            REQUIRE(std::isfinite(at.z));
            // Nothing in front of the chest: the back stop keeps the cape off it.
            const math::vec4 local = math::inverse(chest) * math::vec4{at.x, at.y, at.z, 1.0f};
            REQUIRE(local.x < 0.0f);
            if (mesh->max_distances[p] == 0.0f)
            {
                // The shoulders ride with the chest (a step behind it, as the animation's pose is).
                const math::vec4 expected = chest * math::vec4{held[k].x, held[k].y, held[k].z, 1.0f};
                CHECK(math::distance(at, math::vec3{expected.x, expected.y, expected.z}) < 0.08f);
                ++k;
            }
            else
            {
                swing = std::max(swing, std::abs(local.x + 0.15f));
            }
        }
    }
    // Carried round the circle, the cape streams out behind.
    CHECK(swing > 0.05f);
    CHECK(math::distance(translation_of(fixture.chest->world_matrix()), translation_of(chest_at_bind)) > 1.0f);
    MESSAGE("A 16 x 20 cape (" << mesh->positions.size() << " particles) on a walking figure takes " << stepping / steps
                               << " ms a physics step at 5 iterations (unit-test build)");
}

TEST_CASE("soft body component: a cape blows in the scene's wind, and hangs again once it stops")
{
    // How far the cape's hem is, on average, from the plane it hangs in at rest, two seconds on.
    const auto lift = [](caped_figure& fixture)
    {
        for (int i = 0; i < 120; ++i)
        {
            fixture.step();
        }
        const std::shared_ptr<const physics::soft_body_mesh> mesh = fixture.body().mesh();
        const math::mat4 to_chest = math::inverse(math::mat4{fixture.chest->world_matrix()});
        float away = 0.0f;
        for (std::size_t p = 0; p < mesh->positions.size(); ++p)
        {
            const math::vec3 at = fixture.body().particle_position(p);
            const math::vec4 local = to_chest * math::vec4{at.x, at.y, at.z, 1.0f};
            away += -0.15f - local.x;
        }
        return away / static_cast<float>(mesh->positions.size());
    };
    runtime::wind_system wind;
    caped_figure fixture;
    fixture.services.wind = &wind;
    fixture.step();
    fixture.step();
    REQUIRE(fixture.body().is_simulated());
    const float calm = lift(fixture);

    rendering_engine::wind_settings settings;
    settings.direction = math::vec2{-1.0f, 0.0f}; // from the chest towards the cape
    settings.speed = 12.0f;
    settings.gust_strength = 0.0f;
    wind.set(settings);
    CHECK(lift(fixture) > calm + 0.05f);

    wind.clear();
    CHECK(lift(fixture) == doctest::Approx(calm).epsilon(0.02).scale(1.0));
}

TEST_CASE("soft body component: a cape without its joint simulates pinned to its node")
{
    caped_figure fixture;
    fixture.body().set_skin_joint("tail");
    fixture.step();
    fixture.step();
    CHECK_FALSE(fixture.body().is_skinned());
    CHECK(fixture.body().is_simulated());
    CHECK_FALSE(fixture.body().mesh()->skinned());
}
