// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <assets/gltf_importer.hpp>
#include <assets/humanoid_rig.hpp>
#include <assets/motion_database.hpp>
#include <core/math/math.hpp>

namespace
{
    namespace math = core::math;
    using assets::motion_database;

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
            const float swing = std::sin(t * 3.14159265f);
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
            const float angle = 0.5f * 1.5707964f * (t / 4.0f);
            turning.rotation.keys.push_back(
                {.time = t, .value = math::quat{std::cos(angle), 0.0f, std::sin(angle), 0.0f}});
            turning.translation.keys.push_back({.time = t, .value = math::vec3{0.0f, 1.0f, 0.2f * t}});
        }
        turn.tracks = {turning};
        document.animations = {walk, turn};
        return document;
    }

    const char* const source_text = R"({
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

    assets::motion_database build()
    {
        std::string error;
        const std::optional<assets::motion_database_source> source =
            assets::parse_motion_database_source(source_text, "figure", &error);
        INFO(error);
        REQUIRE(source.has_value());
        std::optional<motion_database> database = assets::build_motion_database(*source, figure(), &error);
        INFO(error);
        REQUIRE(database.has_value());
        return std::move(*database);
    }
} // namespace

TEST_CASE("motion database: the source reads its model, clips and features, and refuses what is malformed")
{
    std::string error;
    const std::optional<assets::motion_database_source> source =
        assets::parse_motion_database_source(source_text, "figure", &error);
    INFO(error);
    REQUIRE(source.has_value());
    CHECK(source->model == "models/figure.gltf");
    CHECK(source->root == "hips");
    CHECK(source->mirror);
    REQUIRE(source->clips.size() == 2);
    CHECK_FALSE(source->clips[0].end.has_value());
    CHECK(source->clips[1].loop);
    CHECK(*source->clips[1].end == doctest::Approx(4.0f));
    REQUIRE(source->features.size() == 6);
    CHECK(source->features[2].kind == assets::motion_feature_kind::joint_velocity);
    CHECK(source->features[2].weight == doctest::Approx(0.5f));
    CHECK(source->features[5].kind == assets::motion_feature_kind::trajectory_facing);

    const auto refused = [&error](const std::string& text, const char* reason)
    {
        CHECK_FALSE(assets::parse_motion_database_source(text, "x", &error).has_value());
        INFO(error);
        CHECK(error.find(reason) != std::string::npos);
    };
    const std::string features = R"("features": [ { "type": "trajectory_position", "time": 1 } ])";
    const std::string clips = R"("clips": [ { "animation": "walk" } ])";
    refused("[]", "not a JSON object");
    refused("{" + clips + ", " + features + "}", "model");
    refused(R"({ "model": "m", )" + features + "}", "clips");
    refused(R"({ "model": "m", )" + clips + "}", "features");
    refused(R"({ "model": "m", )" + clips + R"(, "features": [ { "type": "speed" } ] })", "unknown type");
    refused(R"({ "model": "m", )" + clips + R"(, "features": [ { "type": "joint_position" } ] })", "joint");
    refused(R"({ "model": "m", )" + clips + R"(, "features": [ { "type": "trajectory_facing" } ] })", "time");
    refused(R"({ "model": "m", "clips": [ { "animation": "a", "start": 2, "end": 1 } ], )" + features + "}", "end");
}

TEST_CASE("motion database: a query made from a database frame returns that frame")
{
    const motion_database database = build();
    REQUIRE(database.frame_count() > 100);
    CHECK(database.dimensions == 3 + 3 + 3 + 2 + 2 + 2);
    CHECK(database.clips.size() == 4);
    CHECK(database.clips[2].mirrored);

    std::vector<float> raw;
    std::vector<float> query;
    for (std::size_t frame = 0; frame < database.frame_count(); frame += 7)
    {
        assets::motion_frame_features(database, frame, raw);
        assets::normalize_motion_query(database, raw, query);
        INFO("frame ", frame);
        // As the frame carrying on what plays, it wins outright.
        const assets::motion_match carried = assets::search_motion_database(
            database, assets::motion_search{.query = query, .continuing = frame, .switch_cost = 0.01f});
        CHECK(carried.frame == frame);
        CHECK(carried.cost == doctest::Approx(0.0f).epsilon(1e-4));
        // Without it, the best is that frame or one just like it.
        const assets::motion_match found =
            assets::search_motion_database(database, assets::motion_search{.query = query});
        CHECK(found.cost <= 1e-6f);
    }
}

TEST_CASE("motion database: the pruned search returns what a full scan returns")
{
    const motion_database database = build();
    std::mt19937 random{1234u};
    std::uniform_real_distribution<float> value{-3.0f, 3.0f};
    std::uniform_int_distribution<std::size_t> pick{0, database.frame_count() - 1};
    std::vector<float> query(database.dimensions);
    const std::uint32_t walk = database.tag_mask("walk");
    const std::uint32_t turn = database.tag_mask("turn");
    REQUIRE(walk != 0);
    REQUIRE(turn != 0);
    for (int i = 0; i < 400; ++i)
    {
        for (float& v : query)
        {
            v = value(random);
        }
        assets::motion_search search{.query = query};
        if (i % 2 == 1)
        {
            search.continuing = pick(random);
            search.switch_cost = 0.5f * static_cast<float>(i % 7);
        }
        if (i % 5 == 1)
        {
            search.required_tags = walk;
        }
        if (i % 5 == 2)
        {
            search.excluded_tags = walk;
        }
        const assets::motion_match pruned = assets::search_motion_database(database, search);
        const assets::motion_match full = assets::scan_motion_database(database, search);
        INFO("query ", i);
        CHECK(pruned.frame == full.frame);
        CHECK(pruned.cost == full.cost);
        REQUIRE(pruned.frame != motion_database::npos);
        const std::uint32_t tags = database.clips[database.frame_clips[pruned.frame]].tags;
        CHECK((tags & search.required_tags) == search.required_tags);
        CHECK((tags & search.excluded_tags) == 0);
    }
    // No clip carries both tags.
    std::vector<float> zero(database.dimensions, 0.0f);
    CHECK(assets::search_motion_database(database, {.query = zero, .required_tags = walk | turn}).frame ==
          motion_database::npos);
}

TEST_CASE("motion database: the database builds and writes the same bytes on reruns and reads back whole")
{
    const std::vector<std::byte> first = assets::write_motion_database(build());
    const std::vector<std::byte> second = assets::write_motion_database(build());
    CHECK(first == second);
    std::string error;
    const std::optional<motion_database> read = assets::read_motion_database(first, &error);
    INFO(error);
    REQUIRE(read.has_value());
    CHECK(*read == build());

    std::vector<std::byte> cut{first.begin(), first.end() - 5};
    CHECK_FALSE(assets::read_motion_database(cut, &error).has_value());
    std::vector<std::byte> wrong = first;
    wrong[0] = std::byte{'X'};
    CHECK_FALSE(assets::read_motion_database(wrong, &error).has_value());
}

TEST_CASE("motion database: a mirrored frame takes its features from the other side, turned across")
{
    const motion_database database = build();
    const assets::motion_database_clip& walk = database.clips[0];
    const assets::motion_database_clip& mirrored = database.clips[2];
    REQUIRE(mirrored.animation == "walk");
    REQUIRE(mirrored.mirrored);
    REQUIRE(walk.frame_count == mirrored.frame_count);
    std::vector<float> plain;
    std::vector<float> flipped;
    for (std::uint32_t i = 0; i < walk.frame_count; i += 11)
    {
        assets::motion_frame_features(database, walk.first_frame + i, plain);
        assets::motion_frame_features(database, mirrored.first_frame + i, flipped);
        INFO("frame ", i);
        // The left foot mirrored is the right foot, across negated; and the other way round.
        CHECK(flipped[0] == doctest::Approx(-plain[3]).epsilon(1e-4));
        CHECK(flipped[1] == doctest::Approx(plain[4]).epsilon(1e-4));
        CHECK(flipped[2] == doctest::Approx(plain[5]).epsilon(1e-4));
        CHECK(flipped[3] == doctest::Approx(-plain[0]).epsilon(1e-4));
        CHECK(flipped[5] == doctest::Approx(plain[2]).epsilon(1e-4));
        // The hips' velocity and the trajectory turn across.
        CHECK(flipped[6] == doctest::Approx(-plain[6]).epsilon(1e-4));
        CHECK(flipped[8] == doctest::Approx(plain[8]).epsilon(1e-4));
        CHECK(flipped[9] == doctest::Approx(-plain[9]).epsilon(1e-4));
        CHECK(flipped[10] == doctest::Approx(plain[10]).epsilon(1e-4));
        CHECK(flipped[13] == doctest::Approx(-plain[13]).epsilon(1e-4));
    }
}

TEST_CASE("motion database: the trajectory follows the root's motion, a looping clip carried on into its next pass")
{
    const motion_database database = build();
    // The walk's first frame: a metre ahead after a second, facing as it is. A frame
    // holds each foot's position (0 to 5), the hips' velocity (6 to 8), and, across and
    // forward, where it is half a second (9, 10) and a second (11, 12) on and which way
    // it faces then (13, 14).
    std::vector<float> raw;
    assets::motion_frame_features(database, database.clips[0].first_frame, raw);
    CHECK(raw[11] == doctest::Approx(0.0f).epsilon(1e-3));
    CHECK(raw[12] == doctest::Approx(1.0f).epsilon(1e-3));
    CHECK(raw[13] == doctest::Approx(0.0f).epsilon(1e-3));
    CHECK(raw[14] == doctest::Approx(1.0f).epsilon(1e-3));
    // A walk that does not loop has no frame within a second of its end.
    const float last = database.frame_times[database.clips[0].first_frame + database.clips[0].frame_count - 1];
    CHECK(last <= 3.0f + 1e-4f);

    // The turn loops: its last frames look ahead into its next pass, still turning left.
    const assets::motion_database_clip& turn = database.clips[1];
    CHECK(database.frame_times[turn.first_frame + turn.frame_count - 1] > 3.9f);
    assets::motion_frame_features(database, turn.first_frame + turn.frame_count - 1, raw);
    // A quarter turn over four seconds: about 0.39 radians in the second ahead.
    const float turned = std::atan2(raw[13], raw[14]);
    CHECK(turned == doctest::Approx(0.3927f).epsilon(0.05));
}
