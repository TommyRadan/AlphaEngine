// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/frustum.hpp>
#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/animation/update_lod.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    namespace math = core::math;
    using runtime::animation::animation_clip;
    using runtime::animation::joint_track;
    using runtime::animation::update_interval;
    using runtime::animation::update_lod_settings;

    constexpr double step = 1.0 / 64.0;

    std::shared_ptr<const runtime::animation::skeleton> make_skeleton()
    {
        return std::make_shared<const runtime::animation::skeleton>(
            std::vector<runtime::animation::skeleton_joint>{{.name = "hips"}});
    }

    // A walk of 1 s that carries the hips 2 m along x, planting the left
    // foot at its start and the right one halfway.
    std::shared_ptr<const animation_clip> make_walk()
    {
        joint_track track;
        track.joint = 0;
        track.translation.keys = {{.time = 0.0f, .value = math::vec3{0.0f, 0.0f, 0.0f}},
                                  {.time = 1.0f, .value = math::vec3{2.0f, 0.0f, 0.0f}}};
        return std::make_shared<const animation_clip>(
            "walk",
            std::vector<joint_track>{track},
            std::vector<runtime::animation::clip_event>{{0.0f, "footstep", "left"}, {0.5f, "footstep", "right"}});
    }

    // A camera at the origin looking along +x, 90 degrees wide, out to a kilometre.
    rendering_engine::camera_proxy make_camera()
    {
        rendering_engine::camera_proxy camera;
        const math::mat4 view =
            math::look_at(math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f});
        const math::mat4 projection = math::perspective_reversed(math::pi * 0.5f, 1.0f, 0.1f, 1000.0f);
        camera.view = view;
        camera.projection = projection;
        camera.frustum = math::frustum::from_view_projection(projection * view);
        return camera;
    }

    struct crowd_fixture
    {
        crowd_fixture()
        {
            scenes.init();
        }

        // A walker at @p position, playing the walk.
        runtime::animator_component& add_walker(const math::vec3& position)
        {
            runtime::node& walker =
                scenes.persistent_scene().create_node(core::string_id{"walker" + std::to_string(walkers.size())});
            math::trs pose;
            pose.translation = position;
            walker.transform.set_trs(pose);
            runtime::animator_component* animator =
                walker.add_component(runtime::animator_component{make_skeleton(), {make_walk()}});
            REQUIRE(animator != nullptr);
            REQUIRE(animator->play("walk"));
            walkers.push_back(&walker);
            return *animator;
        }

        runtime::animator_component& animator(std::size_t i)
        {
            return *walkers[i]->get_component<runtime::animator_component>();
        }

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        std::vector<runtime::node*> walkers;
    };
} // namespace

TEST_CASE("update lod: the interval doubles at each doubling of the distance, up to the most, and unseen is its own")
{
    update_lod_settings settings;
    // Off by default: every animator advances every step.
    CHECK(update_interval(settings, 500.0f, false) == 1);

    settings.enabled = true;
    CHECK(update_interval(settings, 0.0f, true) == 1);
    CHECK(update_interval(settings, 9.9f, true) == 1);
    CHECK(update_interval(settings, 10.0f, true) == 2);
    CHECK(update_interval(settings, 19.9f, true) == 2);
    CHECK(update_interval(settings, 20.0f, true) == 4);
    CHECK(update_interval(settings, 39.0f, true) == 4);
    CHECK(update_interval(settings, 40.0f, true) == 8);
    CHECK(update_interval(settings, 5000.0f, true) == 8);
    CHECK(update_interval(settings, 1e30f, true) == 8);
    CHECK(update_interval(settings, 2.0f, false) == 8);

    settings.max_interval = 3;
    CHECK(update_interval(settings, 25.0f, true) == 3);
    settings.max_interval = 1000;
    CHECK(update_interval(settings, 1e6f, true) == runtime::animation::max_update_interval);
    settings.offscreen_interval = 0;
    CHECK(update_interval(settings, 2.0f, false) == 1);
    settings.distance = 0.0f;
    CHECK(update_interval(settings, 50.0f, true) == 1);
}

TEST_CASE("update lod: a crowd's animators are spread over the steps of their interval and cover every second")
{
    crowd_fixture fixture;
    for (int i = 0; i < 8; ++i)
    {
        fixture.add_walker(math::vec3{static_cast<float>(i), 0.0f, 0.0f});
    }
    std::array<int, 4> residues{};
    for (runtime::node* walker : fixture.walkers)
    {
        ++residues[walker->handle().slot % 4];
    }
    std::vector<double> covered(fixture.walkers.size(), 0.0);
    for (int s = 0; s < 16; ++s)
    {
        int due = 0;
        for (std::size_t i = 0; i < fixture.walkers.size(); ++i)
        {
            if (const std::optional<double> seconds = fixture.animator(i).pace(4, 0.25))
            {
                ++due;
                covered[i] += *seconds;
                // Every update but an animator's first covers the whole interval.
                if (covered[i] > *seconds)
                {
                    CHECK(*seconds == doctest::Approx(1.0));
                }
            }
        }
        // The walkers whose slot puts them on this step of the four.
        CHECK(due == residues[static_cast<std::size_t>((4 - s % 4) % 4)]);
    }
    for (std::size_t i = 0; i < fixture.walkers.size(); ++i)
    {
        CHECK(fixture.animator(i).update_interval() == 4);
        // Within the three steps since its latest update of the 4 s that passed.
        CHECK(covered[i] <= 4.0);
        CHECK(covered[i] >= 4.0 - 0.75);
    }
}

TEST_CASE("update lod: a crowd at a distance and behind the camera advances less often, and costs less for it")
{
    crowd_fixture fixture;
    fixture.world.create_camera(make_camera());
    // The box around a walker with no skin reaches a metre from its node.
    const std::vector<math::vec3> places = {{5.0f, 0.0f, 0.0f},    // 4 m: every step
                                            {15.0f, 0.0f, 0.0f},   // 14 m: every second step
                                            {31.0f, 0.0f, 0.0f},   // 30 m: every fourth
                                            {101.0f, 0.0f, 0.0f},  // 100 m: every eighth, the most
                                            {-20.0f, 0.0f, 0.0f}}; // behind the camera: unseen
    const std::vector<unsigned int> intervals = {1, 2, 4, 8, 8};
    for (const math::vec3& place : places)
    {
        fixture.add_walker(place);
    }
    fixture.scenes.update();

    core::event_bus events;
    std::vector<int> heard(places.size(), 0);
    auto subscription = events.subscribe<runtime::animation_clip_event>(
        [&](const runtime::animation_clip_event& event)
        {
            for (std::size_t i = 0; i < fixture.walkers.size(); ++i)
            {
                heard[i] += event.owner == fixture.walkers[i] ? 1 : 0;
            }
        });

    update_lod_settings lod;
    lod.enabled = true;
    core::job_pool jobs;
    for (int s = 0; s < 64; ++s)
    {
        runtime::advance_animators(fixture.scenes, &jobs, &events, step, lod);
    }
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < places.size(); ++i)
    {
        CAPTURE(i);
        CHECK(fixture.animator(i).update_interval() == intervals[i]);
        CHECK(fixture.animator(i).update_count() == 64 / intervals[i]);
        // Each foot is heard once over the second, however few the updates.
        CHECK(heard[i] == 2);
        total += fixture.animator(i).update_count();
    }
    // The five cost 64 + 32 + 16 + 8 + 8 = 128 evaluations in place of 320.
    CHECK(total == 128);

    // Off again, every animator advances every step.
    lod.enabled = false;
    runtime::advance_animators(fixture.scenes, &jobs, &events, step, lod);
    for (std::size_t i = 0; i < places.size(); ++i)
    {
        CHECK(fixture.animator(i).update_interval() == 1);
    }
}

TEST_CASE("update lod: an animator's own setting wins over the engine's, and with no camera every step is an update")
{
    crowd_fixture fixture;
    runtime::animator_component& near_one = fixture.add_walker(math::vec3{3.0f, 0.0f, 0.0f});
    runtime::animator_component& far_one = fixture.add_walker(math::vec3{200.0f, 0.0f, 0.0f});
    fixture.scenes.update();
    update_lod_settings lod;
    lod.enabled = true;

    // No camera to measure from.
    runtime::advance_animators(fixture.scenes, nullptr, nullptr, step, lod);
    CHECK(fixture.animator(1).update_interval() == 1);

    fixture.world.create_camera(make_camera());
    fixture.animator(1).set_update_lod(false);
    CHECK(fixture.animator(1).update_lod() == std::optional<bool>{false});
    runtime::advance_animators(fixture.scenes, nullptr, nullptr, step, lod);
    CHECK(fixture.animator(1).update_interval() == 1);

    lod.enabled = false;
    fixture.animator(1).set_update_lod(true);
    runtime::advance_animators(fixture.scenes, nullptr, nullptr, step, lod);
    CHECK(fixture.animator(1).update_interval() == 8);
    CHECK(fixture.animator(0).update_interval() == 1);

    fixture.animator(1).set_update_lod(std::nullopt);
    CHECK_FALSE(fixture.animator(1).update_lod().has_value());
    (void)near_one;
    (void)far_one;
}

TEST_CASE("update lod: an animator updated every few steps writes its latest pose once and holds it")
{
    crowd_fixture fixture;
    fixture.world.create_camera(make_camera());
    std::vector<runtime::node*> hips;
    for (const float x : {5.0f, 101.0f})
    {
        runtime::animator_component& animator = fixture.add_walker(math::vec3{x, 0.0f, 0.0f});
        runtime::node& bone =
            fixture.scenes.persistent_scene().create_node(core::string_id{"hips"}, fixture.walkers.back());
        animator.bind_node(0, bone);
        hips.push_back(&bone);
    }
    fixture.scenes.update();

    update_lod_settings lod;
    lod.enabled = true;
    std::array<int, 2> moved_between_frames{};
    std::array<int, 2> updates_seen{};
    for (int s = 0; s < 32; ++s)
    {
        std::array<std::uint64_t, 2> before{};
        for (std::size_t i = 0; i < 2; ++i)
        {
            before[i] = fixture.animator(i).update_count();
        }
        runtime::advance_animators(fixture.scenes, nullptr, nullptr, step, lod);
        for (std::size_t i = 0; i < 2; ++i)
        {
            // Two render frames per step.
            fixture.animator(i).apply(0.25);
            const float first = hips[i]->transform.get_trs().translation.x;
            fixture.animator(i).apply(0.75);
            const float second = hips[i]->transform.get_trs().translation.x;
            moved_between_frames[i] += first != second ? 1 : 0;
            updates_seen[i] += fixture.animator(i).update_count() != before[i] ? 1 : 0;
        }
    }
    CHECK(fixture.animator(0).update_interval() == 1);
    CHECK(fixture.animator(1).update_interval() == 8);
    // The near walker blends between its two latest steps on every frame;
    // the far one shows its latest update as it stands.
    CHECK(moved_between_frames[0] == 32);
    CHECK(moved_between_frames[1] == 0);
    CHECK(updates_seen[0] == 32);
    CHECK(updates_seen[1] == 4);
}

TEST_CASE("update lod: root motion covers the same ground at every interval")
{
    std::string error;
    const auto graph = runtime::animation::parse_animation_graph(R"({
        "root_motion": { "joint": "hips" },
        "layers": [ { "name": "base", "states": [ { "name": "walk", "motion": "walk" } ] } ]
    })",
                                                                 &error);
    INFO(error);
    REQUIRE(graph != nullptr);

    crowd_fixture fixture;
    fixture.world.create_camera(make_camera());
    std::vector<runtime::node*> bodies;
    for (const float x : {5.0f, 101.0f})
    {
        runtime::node& body = fixture.scenes.persistent_scene().create_node(core::string_id{"body"});
        math::trs pose;
        pose.translation = math::vec3{x, 0.0f, 0.0f};
        body.transform.set_trs(pose);
        runtime::node& bone = fixture.scenes.persistent_scene().create_node(core::string_id{"hips"}, &body);
        runtime::animator_component* animator =
            bone.add_component(runtime::animator_component{make_skeleton(), {make_walk()}});
        REQUIRE(animator != nullptr);
        animator->bind_node(0, bone);
        REQUIRE(animator->set_graph(graph));
        animator->set_root_motion_target(body, runtime::root_motion_mode::transform);
        fixture.walkers.push_back(&bone);
        bodies.push_back(&body);
    }
    fixture.scenes.update();

    update_lod_settings lod;
    lod.enabled = true;
    // Past 64 steps, on to the first step the far body is updated on, so
    // both have covered the same time.
    int steps = 0;
    for (; steps < 64 + 8; ++steps)
    {
        const std::uint64_t before = fixture.animator(1).update_count();
        runtime::advance_animators(fixture.scenes, nullptr, nullptr, step, lod);
        if (steps >= 64 && fixture.animator(1).update_count() != before)
        {
            ++steps;
            break;
        }
    }
    CHECK(fixture.animator(0).update_interval() == 1);
    CHECK(fixture.animator(1).update_interval() == 8);
    CHECK(fixture.animator(1).update_count() * 4 < fixture.animator(0).update_count());
    const double elapsed = static_cast<double>(steps) * step;
    CHECK(bodies[0]->transform.get_trs().translation.x - 5.0f == doctest::Approx(2.0 * elapsed).epsilon(1e-3));
    CHECK(bodies[1]->transform.get_trs().translation.x - 101.0f == doctest::Approx(2.0 * elapsed).epsilon(1e-3));
}
