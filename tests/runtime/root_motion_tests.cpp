// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

#include <alpha/config.hpp>
#if ALPHA_WITH_PHYSICS
#include <runtime/components/character_controller_component.hpp>
#endif

namespace
{
    namespace math = core::math;
    using runtime::animation::animation_clip;
    using runtime::animation::animation_graph;
    using runtime::animation::graph_instance;
    using runtime::animation::joint_track;

    using clip_list = std::vector<std::shared_ptr<const animation_clip>>;

    // "hips" (standing 1 above the origin, glTF +Y up) with "foot" under it.
    std::shared_ptr<const runtime::animation::skeleton> make_skeleton()
    {
        runtime::animation::skeleton_joint hips{.name = "hips"};
        hips.bind_pose.translation = math::vec3{0.0f, 1.0f, 0.0f};
        return std::make_shared<const runtime::animation::skeleton>(std::vector<runtime::animation::skeleton_joint>{
            hips,
            {.name = "foot", .parent = 0},
        });
    }

    // A turn of @p radians about glTF's up axis (+Y).
    math::quat yaw(float radians)
    {
        return math::quat{std::cos(radians * 0.5f), 0.0f, std::sin(radians * 0.5f), 0.0f};
    }

    // A clip moving the hips linearly from @p from to @p to, turning them from
    // @p from_yaw to @p to_yaw, over @p duration seconds.
    std::shared_ptr<const animation_clip> move(const std::string& name,
                                               const math::vec3& from,
                                               const math::vec3& to,
                                               float duration = 1.0f,
                                               float from_yaw = 0.0f,
                                               float to_yaw = 0.0f)
    {
        joint_track track;
        track.joint = 0;
        track.translation.keys = {{.time = 0.0f, .value = from}, {.time = duration, .value = to}};
        track.rotation.keys = {{.time = 0.0f, .value = yaw(from_yaw)}, {.time = duration, .value = yaw(to_yaw)}};
        return std::make_shared<const animation_clip>(name, std::vector<joint_track>{std::move(track)});
    }

    std::shared_ptr<const animation_clip> walk()
    {
        return move("walk", math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{2.0f, 1.0f, 0.0f});
    }

    std::shared_ptr<const animation_graph> parse(const std::string& text)
    {
        std::string error;
        std::shared_ptr<const animation_graph> graph = runtime::animation::parse_animation_graph(text, &error);
        INFO(error);
        REQUIRE(graph != nullptr);
        return graph;
    }

    // One state playing @p motion, with root motion on the hips as @p root_motion adds to.
    std::shared_ptr<const animation_graph> single(const std::string& motion, const std::string& root_motion = "")
    {
        return parse(R"({ "parameters": [ { "name": "speed" } ], "root_motion": { "joint": "hips")" + root_motion +
                     R"( }, "layers": [ { "name": "base", "states": [ { "name": "s", "motion": )" + motion +
                     R"( } ] } ] })");
    }

    void check_vec(const math::vec3& actual, const math::vec3& expected)
    {
        CHECK(actual.x == doctest::Approx(expected.x).epsilon(1e-4));
        CHECK(actual.y == doctest::Approx(expected.y).epsilon(1e-4));
        CHECK(actual.z == doctest::Approx(expected.z).epsilon(1e-4));
    }

    // The angle of @p q about +Y (glTF up), in radians.
    float yaw_of(const math::quat& q)
    {
        return 2.0f * std::atan2(q.y, q.w);
    }

    math::trs hips_pose(graph_instance& instance)
    {
        std::vector<math::trs> pose;
        instance.evaluate(pose);
        REQUIRE(pose.size() == 2);
        return pose[0];
    }
} // namespace

TEST_CASE("root motion: the root joint's movement over a step is measured and held out of the pose")
{
    graph_instance instance{single(R"("walk")"), make_skeleton(), clip_list{walk()}};
    REQUIRE(instance.root_motion_joint() == 0);

    instance.advance(0.25f);
    check_vec(instance.root_motion().translation, math::vec3{0.5f, 0.0f, 0.0f});
    CHECK(yaw_of(instance.root_motion().rotation) == doctest::Approx(0.0f));
    // The hips stay over the origin at their height while the character moves.
    check_vec(hips_pose(instance).translation, math::vec3{0.0f, 1.0f, 0.0f});

    // Across the loop point: the end of one pass and the start of the next.
    instance.advance(0.65f);
    instance.advance(0.2f);
    check_vec(instance.root_motion().translation, math::vec3{0.4f, 0.0f, 0.0f});
}

TEST_CASE("root motion: a blend space's children move by their weights at the blended pace")
{
    const auto graph = single(R"({ "blend_1d": "speed", "children": [
        { "motion": "walk", "position": 0 }, { "motion": "run", "position": 1 } ] })");
    // walk: 2 m in 1 s; run: 3 m in 0.5 s. Halfway, a pass takes 0.75 s.
    graph_instance instance{
        graph,
        make_skeleton(),
        clip_list{walk(), move("run", math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{3.0f, 1.0f, 0.0f}, 0.5f)}};
    instance.set_float("speed", 0.5f);
    instance.advance(0.375f);
    check_vec(instance.root_motion().translation, math::vec3{1.25f, 0.0f, 0.0f});
}

TEST_CASE("root motion: horizontal root motion leaves the joint its height, and all of it takes the height too")
{
    const auto hop = move("hop", math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{1.0f, 2.0f, 0.0f});

    graph_instance horizontal{single(R"({ "clip": "hop", "loop": false })"), make_skeleton(), clip_list{hop}};
    horizontal.advance(0.5f);
    check_vec(horizontal.root_motion().translation, math::vec3{0.5f, 0.0f, 0.0f});
    check_vec(hips_pose(horizontal).translation, math::vec3{0.0f, 1.5f, 0.0f});

    graph_instance all{
        single(R"({ "clip": "hop", "loop": false })", R"(, "translation": "all")"), make_skeleton(), clip_list{hop}};
    all.advance(0.5f);
    check_vec(all.root_motion().translation, math::vec3{0.5f, 0.5f, 0.0f});
    check_vec(hips_pose(all).translation, math::vec3{0.0f, 1.0f, 0.0f});

    graph_instance none{
        single(R"({ "clip": "hop", "loop": false })", R"(, "translation": "none")"), make_skeleton(), clip_list{hop}};
    none.advance(0.5f);
    check_vec(none.root_motion().translation, math::vec3{0.0f, 0.0f, 0.0f});
    check_vec(hips_pose(none).translation, math::vec3{0.5f, 1.5f, 0.0f});
}

TEST_CASE("root motion: the yaw turned is taken out, and the movement is measured in the turning frame")
{
    const float quarter = core::math::half_pi;
    // Turns a quarter and moves 1 along glTF's x over a second.
    const auto arc = move("arc", math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{1.0f, 1.0f, 0.0f}, 1.0f, 0.0f, quarter);
    graph_instance instance{single(R"({ "clip": "arc", "loop": false })"), make_skeleton(), clip_list{arc}};

    instance.advance(0.25f);
    CHECK(yaw_of(instance.root_motion().rotation) == doctest::Approx(quarter * 0.25f).epsilon(1e-3));
    check_vec(instance.root_motion().translation, math::vec3{0.25f, 0.0f, 0.0f});
    CHECK(yaw_of(hips_pose(instance).rotation) == doctest::Approx(0.0f).epsilon(1e-4));

    // The second quarter-second starts turned: its movement is seen from there.
    instance.advance(0.25f);
    const math::vec3 expected = math::inverse(yaw(quarter * 0.25f)) * math::vec3{0.25f, 0.0f, 0.0f};
    check_vec(instance.root_motion().translation, expected);

    graph_instance kept{
        single(R"({ "clip": "arc", "loop": false })", R"(, "rotation": "none")"), make_skeleton(), clip_list{arc}};
    kept.advance(0.5f);
    CHECK(yaw_of(kept.root_motion().rotation) == doctest::Approx(0.0f));
    CHECK(yaw_of(hips_pose(kept).rotation) == doctest::Approx(quarter * 0.5f).epsilon(1e-3));
}

TEST_CASE("root motion: an override layer blends the root motion by its weight")
{
    const auto graph = parse(R"({ "root_motion": { "joint": "hips" }, "layers": [
        { "name": "base", "states": [ { "name": "s", "motion": "walk" } ] },
        { "name": "still", "weight": 0.5, "states": [ { "name": "s", "motion": "stand" } ] } ] })");
    graph_instance instance{
        graph,
        make_skeleton(),
        clip_list{walk(), move("stand", math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{0.0f, 1.0f, 0.0f})}};
    instance.advance(0.25f);
    check_vec(instance.root_motion().translation, math::vec3{0.25f, 0.0f, 0.0f});
}

TEST_CASE("root motion: without root motion, or with a joint the skeleton lacks, nothing is measured")
{
    graph_instance plain{
        parse(R"({ "layers": [ { "name": "base", "states": [ { "name": "s", "motion": "walk" } ] } ] })"),
        make_skeleton(),
        clip_list{walk()}};
    plain.advance(0.25f);
    CHECK(plain.root_motion_joint() == runtime::animation::no_joint);
    check_vec(plain.root_motion().translation, math::vec3{0.0f, 0.0f, 0.0f});
    check_vec(hips_pose(plain).translation, math::vec3{0.5f, 1.0f, 0.0f});

    graph_instance missing{
        parse(
            R"({ "root_motion": { "joint": "pelvis" }, "layers": [ { "name": "base", "states": [ { "name": "s", "motion": "walk" } ] } ] })"),
        make_skeleton(),
        clip_list{walk()}};
    missing.advance(0.25f);
    CHECK(missing.root_motion_joint() == runtime::animation::no_joint);
    check_vec(missing.root_motion().translation, math::vec3{0.0f, 0.0f, 0.0f});
}

TEST_CASE("root motion: the settings read from the data form, and a malformed one is refused")
{
    const auto graph = parse(R"({ "root_motion": { "joint": "hips", "translation": "all", "rotation": "none",
        "up": [ 0, 0, 2 ] }, "layers": [ { "name": "base", "states": [ { "name": "s", "motion": "walk" } ] } ] })");
    CHECK(graph->root_motion.joint == "hips");
    CHECK(graph->root_motion.translation == runtime::animation::root_translation::all);
    CHECK(graph->root_motion.rotation == runtime::animation::root_rotation::none);
    check_vec(graph->root_motion.up, math::vec3{0.0f, 0.0f, 1.0f});
    CHECK(graph->root_motion.enabled());

    const auto refused = [](const std::string& root_motion)
    {
        std::string error;
        CHECK(runtime::animation::parse_animation_graph(
                  R"({ "root_motion": )" + root_motion +
                      R"(, "layers": [ { "name": "base", "states": [ { "name": "s", "motion": "walk" } ] } ] })",
                  &error) == nullptr);
        return error;
    };
    CHECK(refused(R"({ "translation": "all" })").find("joint") != std::string::npos);
    CHECK(refused(R"({ "joint": "hips", "translation": "sideways" })").find("sideways") != std::string::npos);
    CHECK(refused(R"({ "joint": "hips", "rotation": "roll" })").find("roll") != std::string::npos);
    CHECK(refused(R"({ "joint": "hips", "up": [ 0, 0, 0 ] })").find("direction") != std::string::npos);
}

TEST_CASE("root motion: an animator moves and turns its target's transform, from glTF's up into the engine's")
{
    runtime::scene scene;
    scene.init();
    runtime::node& target = scene.create_node(core::string_id{"character"});
    runtime::node& model = scene.create_node(core::string_id{"hips"}, &target);

    const float quarter = core::math::half_pi;
    runtime::animator_component animator{
        make_skeleton(),
        {move("arc", math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{2.0f, 1.0f, 0.0f}, 1.0f, 0.0f, quarter)}};
    // The +Y-up to +Z-up turn a glTF root is bound with.
    const math::quat gltf_to_engine{std::sqrt(0.5f), std::sqrt(0.5f), 0.0f, 0.0f};
    animator.bind_node(0, model, gltf_to_engine);
    REQUIRE(animator.set_graph(single(R"({ "clip": "arc", "loop": false })")));
    animator.set_root_motion_target(target, runtime::root_motion_mode::transform);
    CHECK(animator.root_motion_target_mode() == runtime::root_motion_mode::transform);

    animator.advance(0.25);
    animator.apply_root_motion(0.25);
    const math::trs moved = target.transform.get_trs();
    check_vec(moved.translation, math::vec3{0.5f, 0.0f, 0.0f});
    // A turn about glTF's +Y is a turn about the engine's +Z.
    const math::vec3 forward = moved.rotation * math::vec3{1.0f, 0.0f, 0.0f};
    CHECK(std::atan2(forward.y, forward.x) == doctest::Approx(quarter * 0.25f).epsilon(1e-3));
    check_vec(animator.root_motion().translation, math::vec3{0.5f, 0.0f, 0.0f});

    // Without a target the root motion is measured but goes nowhere.
    animator.clear_root_motion_target();
    animator.advance(0.25);
    animator.apply_root_motion(0.25);
    check_vec(target.transform.get_trs().translation, math::vec3{0.5f, 0.0f, 0.0f});
    CHECK(animator.root_motion_target_mode() == runtime::root_motion_mode::none);
    scene.quit();
}

#if ALPHA_WITH_PHYSICS
TEST_CASE("root motion: an animator walks its target's character controller at the speed the root moved")
{
    runtime::scene scene;
    scene.init();
    runtime::node& target = scene.create_node(core::string_id{"character"});
    runtime::character_controller_component* controller =
        target.add_component(runtime::character_controller_component{});
    REQUIRE(controller != nullptr);
    runtime::node& model = scene.create_node(core::string_id{"hips"}, &target);

    runtime::animator_component animator{make_skeleton(), {walk()}};
    animator.bind_node(0, model, math::quat{std::sqrt(0.5f), std::sqrt(0.5f), 0.0f, 0.0f});
    REQUIRE(animator.set_graph(single(R"("walk")")));
    animator.set_root_motion_target(target, runtime::root_motion_mode::character_controller);

    animator.advance(0.25);
    animator.apply_root_motion(0.25);
    check_vec(controller->move_velocity(), math::vec3{2.0f, 0.0f, 0.0f});
    // The controller places the node; root motion does not move it.
    check_vec(target.transform.get_trs().translation, math::vec3{0.0f, 0.0f, 0.0f});
    scene.quit();
}
#endif
