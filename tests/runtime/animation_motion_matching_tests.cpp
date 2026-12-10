// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <assets/gltf_importer.hpp>
#include <assets/humanoid_rig.hpp>
#include <assets/motion_database.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/motion_matching.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/gltf_instantiate.hpp>

namespace
{
    namespace math = core::math;
    using assets::motion_database;
    using runtime::animation::graph_instance;
    using runtime::animation::motion_trajectory_point;

    constexpr float pi = 3.14159265f;

    assets::gltf_node node(const char* name, std::size_t parent, const math::vec3& translation)
    {
        assets::gltf_node made;
        made.name = name;
        made.parent = parent;
        made.translation = translation;
        return made;
    }

    // A figure facing glTF's +Z: the hips and two feet under them, the left one on +X.
    // "walk" carries it forward at 1 m/s for four seconds, swaying across and swinging
    // its feet; "turn" turns it a quarter turn to the left as it creeps forward.
    assets::gltf_document figure()
    {
        assets::gltf_document document;
        document.nodes = {node("hips", assets::gltf_npos, {0.0f, 1.0f, 0.0f}),
                          node("foot.L", 0, {0.1f, -0.9f, 0.0f}),
                          node("foot.R", 0, {-0.1f, -0.9f, 0.0f})};
        document.nodes[0].children = {1, 2};
        document.humanoid[assets::humanoid_bone::hips] = 0;
        document.humanoid[assets::humanoid_bone::left_foot] = 1;
        document.humanoid[assets::humanoid_bone::right_foot] = 2;

        assets::gltf_animation walk;
        walk.name = "walk";
        assets::gltf_node_track hips{.node = 0};
        assets::gltf_node_track left{.node = 1};
        assets::gltf_node_track right{.node = 2};
        for (int i = 0; i <= 16; ++i)
        {
            const float t = static_cast<float>(i) * 0.25f;
            const float swing = std::sin(t * pi);
            hips.translation.keys.push_back({.time = t, .value = math::vec3{0.05f * swing, 1.0f, t}});
            left.translation.keys.push_back({.time = t, .value = math::vec3{0.1f, -0.9f, 0.3f * swing}});
            right.translation.keys.push_back({.time = t, .value = math::vec3{-0.1f, -0.9f, -0.3f * swing}});
        }
        walk.tracks = {hips, left, right};

        assets::gltf_animation turn;
        turn.name = "turn";
        assets::gltf_node_track turning{.node = 0};
        for (int i = 0; i <= 8; ++i)
        {
            const float t = static_cast<float>(i) * 0.5f;
            const float angle = 0.5f * 0.5f * pi * (t / 4.0f);
            turning.rotation.keys.push_back(
                {.time = t, .value = math::quat{std::cos(angle), 0.0f, std::sin(angle), 0.0f}});
            turning.translation.keys.push_back({.time = t, .value = math::vec3{0.0f, 1.0f, 0.2f * t}});
        }
        turn.tracks = {turning};
        document.animations = {walk, turn};
        return document;
    }

    std::shared_ptr<const motion_database> build()
    {
        const char* const text = R"({
            "model": "models/figure.gltf",
            "sample_rate": 30,
            "mirror": true,
            "clips": [
                { "animation": "walk", "tags": ["walk"] },
                { "animation": "turn", "start": 0.5, "end": 4, "loop": true, "tags": ["turn"] }
            ],
            "features": [
                { "type": "joint_position", "joint": "left_foot" },
                { "type": "joint_position", "joint": "right_foot" },
                { "type": "joint_velocity", "joint": "hips", "weight": 0.5 },
                { "type": "trajectory_position", "time": 0.5 },
                { "type": "trajectory_position", "time": 1.0 },
                { "type": "trajectory_facing", "time": 1.0, "weight": 2 }
            ]
        })";
        std::string error;
        const std::optional<assets::motion_database_source> source =
            assets::parse_motion_database_source(text, "figure", &error);
        INFO(error);
        REQUIRE(source.has_value());
        std::optional<motion_database> database = assets::build_motion_database(*source, figure(), &error);
        INFO(error);
        REQUIRE(database.has_value());
        return std::make_shared<const motion_database>(std::move(*database));
    }

    std::shared_ptr<const runtime::animation::animation_graph> matching_graph(const std::string& tags = "[]")
    {
        const std::string text = R"({
            "version": 1,
            "root_motion": { "joint": "hips" },
            "layers": [ {
                "name": "base", "entry": "move",
                "states": [ { "name": "move", "motion": {
                    "motion_matching": "animation/figure.motiondb.json",
                    "search_interval": 0.1, "blend_time": 0.2, "switch_cost": 0.05, "tags": )" +
                                 tags + R"( } } ] } ]
        })";
        std::string error;
        auto graph = runtime::animation::parse_animation_graph(text, &error);
        INFO(error);
        REQUIRE(graph != nullptr);
        return graph;
    }

    // The trajectory frame @p frame of @p database measures, as points by time.
    std::vector<motion_trajectory_point> trajectory_of(const motion_database& database, std::size_t frame)
    {
        std::vector<float> raw;
        assets::motion_frame_features(database, frame, raw);
        // The figure's schema: two feet and the hips' velocity (9), then
        // where it is at 0.5 s and 1 s (2 each) and which way it faces at 1 s.
        return {motion_trajectory_point{0.5f, {raw[9], raw[10]}, {0.0f, 1.0f}},
                motion_trajectory_point{1.0f, {raw[11], raw[12]}, {raw[13], raw[14]}}};
    }

    // The search the graph makes from frame @p from with @p points asked for, on its first search.
    assets::motion_match expected_match(const motion_database& database,
                                        std::size_t from,
                                        const std::vector<motion_trajectory_point>& points,
                                        float switch_cost,
                                        std::size_t continuing)
    {
        std::vector<float> raw;
        assets::motion_frame_features(database, from, raw);
        const motion_trajectory_point near = runtime::animation::sample_trajectory(points, 0.5f);
        const motion_trajectory_point far = runtime::animation::sample_trajectory(points, 1.0f);
        raw[9] = near.position.x;
        raw[10] = near.position.y;
        raw[11] = far.position.x;
        raw[12] = far.position.y;
        raw[13] = far.facing.x;
        raw[14] = far.facing.y;
        std::vector<float> query;
        assets::normalize_motion_query(database, raw, query);
        assets::motion_search search;
        search.query = query;
        search.continuing = continuing;
        search.switch_cost = switch_cost;
        return assets::search_motion_database(database, search);
    }
} // namespace

TEST_CASE("motion matching: the spring reaches the velocity and the facing asked for without overshooting")
{
    runtime::animation::trajectory_spring spring;
    spring.reset(math::vec2{0.0f, 0.0f}, 0.0f);
    const math::vec2 goal{1.2f, 0.9f};
    const float goal_yaw = 0.75f * pi;
    float fastest = 0.0f;
    float previous_yaw = 0.0f;
    for (int step = 0; step < 240; ++step)
    {
        spring.update(goal, goal_yaw, 1.0f / 60.0f);
        fastest = std::max(fastest, math::length(spring.velocity));
        // Turning the shorter way, it never turns back.
        CHECK(spring.yaw >= previous_yaw - 1e-5f);
        previous_yaw = spring.yaw;
    }
    CHECK(fastest <= math::length(goal) + 1e-3f);
    CHECK(spring.velocity.x == doctest::Approx(goal.x).epsilon(1e-3));
    CHECK(spring.velocity.y == doctest::Approx(goal.y).epsilon(1e-3));
    CHECK(spring.yaw == doctest::Approx(goal_yaw).epsilon(1e-3));

    // The prediction from rest: the velocity's integral, which ends up moving at the goal.
    spring.reset(math::vec2{0.0f, 0.0f}, 0.0f);
    math::vec2 first;
    math::vec2 second;
    float yaw = 0.0f;
    spring.predict(goal, goal_yaw, 3.0f, first, yaw);
    spring.predict(goal, goal_yaw, 4.0f, second, yaw);
    CHECK((second - first).x == doctest::Approx(goal.x).epsilon(1e-3));
    CHECK((second - first).y == doctest::Approx(goal.y).epsilon(1e-3));
    CHECK(yaw == doctest::Approx(goal_yaw).epsilon(1e-3));
    // It lags: a character starting from rest falls behind one already moving.
    CHECK(math::length(first) < 3.0f * math::length(goal));

    // The prediction is where the updates take it.
    spring.reset(math::vec2{0.3f, -0.2f}, 0.5f);
    math::vec2 predicted;
    float predicted_yaw = 0.0f;
    spring.predict(goal, -2.5f, 0.5f, predicted, predicted_yaw);
    runtime::animation::trajectory_spring stepped = spring;
    math::vec2 travelled{0.0f, 0.0f};
    for (int step = 0; step < 500; ++step)
    {
        const math::vec2 before = stepped.velocity;
        stepped.update(goal, -2.5f, 0.001f);
        travelled = travelled + (before + stepped.velocity) * 0.0005f;
    }
    CHECK(travelled.x == doctest::Approx(predicted.x).epsilon(1e-2));
    CHECK(travelled.y == doctest::Approx(predicted.y).epsilon(1e-2));
    CHECK(std::remainder(stepped.yaw - predicted_yaw, 2.0f * pi) == doctest::Approx(0.0f).epsilon(1e-3));
}

TEST_CASE("motion matching: a trajectory is sampled between its points, from the character's place at time 0")
{
    const std::vector<motion_trajectory_point> points{{0.5f, {0.0f, 1.0f}, {0.0f, 1.0f}},
                                                      {1.0f, {1.0f, 2.0f}, {1.0f, 0.0f}}};
    const motion_trajectory_point start = runtime::animation::sample_trajectory(points, 0.25f);
    CHECK(start.position.y == doctest::Approx(0.5f));
    const motion_trajectory_point middle = runtime::animation::sample_trajectory(points, 0.75f);
    CHECK(middle.position.x == doctest::Approx(0.5f));
    CHECK(middle.position.y == doctest::Approx(1.5f));
    CHECK(math::length(middle.facing) == doctest::Approx(1.0f));
    CHECK(middle.facing.x == doctest::Approx(std::sqrt(0.5f)));
    const motion_trajectory_point beyond = runtime::animation::sample_trajectory(points, 3.0f);
    CHECK(beyond.position.x == doctest::Approx(1.0f));
    CHECK(beyond.facing.x == doctest::Approx(1.0f));
}

TEST_CASE("motion matching: a pose mirrors through each joint's counterpart, and back again")
{
    const auto skeleton = runtime::gltf_skeleton(figure());
    REQUIRE(skeleton != nullptr);
    const runtime::animation::pose_mirror mirror{*skeleton, math::vec3{1.0f, 0.0f, 0.0f}};
    REQUIRE(mirror.is_valid());
    CHECK(mirror.counterparts() == std::vector<std::size_t>{0, 2, 1});

    std::vector<math::trs> pose = skeleton->bind_pose();
    // The hips turn left and move across; the left foot steps forward.
    pose[0].rotation = math::quat{std::cos(0.3f), 0.0f, std::sin(0.3f), 0.0f};
    pose[0].translation = math::vec3{0.2f, 1.0f, 0.5f};
    pose[1].translation = math::vec3{0.1f, -0.9f, 0.4f};
    std::vector<math::trs> mirrored = pose;
    mirror.apply(mirrored);

    std::vector<math::mat4> before;
    std::vector<math::mat4> after;
    skeleton->model_matrices(pose, before);
    skeleton->model_matrices(mirrored, after);
    const auto position = [](const math::mat4& m) { return math::to_trs(m).translation; };
    // The hips move the other way across and turn right.
    CHECK(position(after[0]).x == doctest::Approx(-0.2f));
    CHECK(position(after[0]).z == doctest::Approx(0.5f));
    const math::vec3 facing = math::to_trs(after[0]).rotation * math::vec3{0.0f, 0.0f, 1.0f};
    CHECK(facing.x == doctest::Approx(-std::sin(0.6f)).epsilon(1e-4));
    // The right foot stands where the left one stood, reflected.
    for (const auto& [from, to] : {std::pair<std::size_t, std::size_t>{1, 2}, {2, 1}})
    {
        CHECK(position(after[to]).x == doctest::Approx(-position(before[from]).x).epsilon(1e-4));
        CHECK(position(after[to]).y == doctest::Approx(position(before[from]).y).epsilon(1e-4));
        CHECK(position(after[to]).z == doctest::Approx(position(before[from]).z).epsilon(1e-4));
    }

    mirror.apply(mirrored);
    for (std::size_t j = 0; j < pose.size(); ++j)
    {
        CHECK(mirrored[j].translation.x == doctest::Approx(pose[j].translation.x).epsilon(1e-4));
        CHECK(mirrored[j].translation.z == doctest::Approx(pose[j].translation.z).epsilon(1e-4));
        CHECK(std::abs(math::dot(mirrored[j].rotation, pose[j].rotation)) == doctest::Approx(1.0f).epsilon(1e-4));
    }
}

TEST_CASE("motion matching: the graph reads a motion matching motion and refuses one a blend space plays")
{
    const auto graph = matching_graph(R"(["walk"])");
    REQUIRE(graph->motions.size() == 1);
    const runtime::animation::graph_motion& motion = graph->motions[0];
    CHECK(motion.kind == runtime::animation::motion_kind::motion_matching);
    CHECK(motion.database == "animation/figure.motiondb.json");
    CHECK(motion.switch_cost == doctest::Approx(0.05f));
    CHECK(motion.required_tags == std::vector<std::string>{"walk"});

    std::string error;
    CHECK(runtime::animation::parse_animation_graph(
              R"({ "parameters": [ { "name": "x" } ], "layers": [ { "name": "a", "entry": "s", "states": [
                   { "name": "s", "motion": { "blend_1d": "x", "children": [
                     { "motion": { "motion_matching": "db" }, "position": 0 } ] } } ] } ] })",
              &error) == nullptr);
    CHECK(error.find("motion matching") != std::string::npos);
    CHECK(runtime::animation::parse_animation_graph(
              R"({ "layers": [ { "name": "a", "entry": "s", "states": [
                   { "name": "s", "motion": { "motion_matching": "db", "search_interval": 0 } } ] } ] })",
              &error) == nullptr);
}

TEST_CASE("motion matching: a graph state plays the frame its search picks, and jumps to a better one inertialized")
{
    const std::shared_ptr<const motion_database> database = build();
    const assets::gltf_document document = figure();
    const auto skeleton = runtime::gltf_skeleton(document);
    const auto clips = runtime::gltf_clips(document);
    graph_instance instance{matching_graph(), skeleton, clips};
    REQUIRE(instance.is_valid());
    REQUIRE(instance.motion_matching_motions().size() == 1);
    const std::size_t motion = instance.motion_matching_motions()[0];

    // Without a database it holds the bind pose.
    instance.advance(1.0f / 60.0f);
    std::vector<math::trs> pose;
    instance.evaluate(pose);
    CHECK(pose[1].translation.z == doctest::Approx(0.0f));
    CHECK(instance.motion_matching(motion).clip == motion_database::npos);

    REQUIRE(instance.set_motion_database(motion, database));
    CHECK(instance.motion_database(motion) == database.get());

    // Asked for the turn's trajectory, mirrored: the first search starts from the first frame.
    std::size_t turn = motion_database::npos;
    for (std::size_t c = 0; c < database->clips.size(); ++c)
    {
        if (database->clips[c].animation == "turn" && database->clips[c].mirrored)
        {
            turn = c;
        }
    }
    REQUIRE(turn != motion_database::npos);
    const std::size_t target = database->clips[turn].first_frame + 20;
    const std::vector<motion_trajectory_point> points = trajectory_of(*database, target);
    instance.set_motion_trajectory(points);
    const assets::motion_match first = expected_match(*database, 0, points, 0.05f, motion_database::npos);
    REQUIRE(first.frame != motion_database::npos);
    instance.advance(1.0f / 60.0f);
    runtime::animation::motion_matching_status status = instance.motion_matching(motion);
    CHECK(status.frame == first.frame);
    CHECK(status.clip == database->frame_clips[first.frame]);
    CHECK(status.time == doctest::Approx(database->frame_times[first.frame]));
    CHECK(status.searches == 1);
    CHECK(status.jumps == 0);
    // It turns: a mirrored turn's frame, near the one whose trajectory it asked for.
    CHECK(status.mirrored);
    CHECK(database->clips[status.clip].animation == "turn");

    // The pose is the frame's, mirrored, but for the hips root motion holds.
    instance.evaluate(pose);
    std::vector<math::trs> sampled = skeleton->bind_pose();
    clips[1]->sample(status.time, sampled);
    runtime::animation::pose_mirror{*skeleton, math::cross(database->up, database->forward)}.apply(sampled);
    for (std::size_t j = 1; j < pose.size(); ++j)
    {
        CHECK(pose[j].translation.x == doctest::Approx(sampled[j].translation.x).epsilon(1e-4));
        CHECK(pose[j].translation.z == doctest::Approx(sampled[j].translation.z).epsilon(1e-4));
    }
    // A mirrored left turn turns right: the root motion's yaw is clockwise about +Y.
    instance.advance(1.0f / 60.0f);
    const math::quat turned = instance.root_motion().rotation;
    CHECK(turned.y * turned.w < 0.0f);

    // Asked for the walk now: the next search jumps to it, inertialized.
    std::size_t walk = motion_database::npos;
    for (std::size_t c = 0; c < database->clips.size(); ++c)
    {
        if (database->clips[c].animation == "walk" && !database->clips[c].mirrored)
        {
            walk = c;
        }
    }
    const std::vector<motion_trajectory_point> walking =
        trajectory_of(*database, database->clips[walk].first_frame + 30);
    instance.set_motion_trajectory(walking);
    for (int step = 0; step < 6 && instance.motion_matching(motion).jumps == 0; ++step)
    {
        instance.advance(1.0f / 60.0f);
    }
    status = instance.motion_matching(motion);
    CHECK(status.jumps == 1);
    CHECK(database->clips[status.clip].animation == "walk");
    instance.evaluate(pose);
    CHECK(instance.is_inertializing());

    // With nothing asked for it carries on its own trajectory: no more jumps.
    instance.set_motion_trajectory({});
    const std::size_t before = status.searches;
    for (int step = 0; step < 30; ++step)
    {
        instance.advance(1.0f / 60.0f);
    }
    status = instance.motion_matching(motion);
    CHECK(status.searches > before);
    CHECK(status.jumps == 1);
}

TEST_CASE("motion matching: the tags a state asks for keep its search to the clips that carry them")
{
    const std::shared_ptr<const motion_database> database = build();
    const assets::gltf_document document = figure();
    graph_instance instance{
        matching_graph(R"(["walk"])"), runtime::gltf_skeleton(document), runtime::gltf_clips(document)};
    const std::size_t motion = instance.motion_matching_motions()[0];
    REQUIRE(instance.set_motion_database(motion, database));
    // The turn's trajectory, which only a walk frame may answer.
    std::size_t turn = 0;
    while (database->clips[turn].animation != "turn")
    {
        ++turn;
    }
    instance.set_motion_trajectory(trajectory_of(*database, database->clips[turn].first_frame + 10));
    instance.advance(1.0f / 60.0f);
    const runtime::animation::motion_matching_status status = instance.motion_matching(motion);
    REQUIRE(status.clip != motion_database::npos);
    CHECK(database->clips[status.clip].animation == "walk");
}
