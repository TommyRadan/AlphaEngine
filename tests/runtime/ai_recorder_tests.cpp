// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <assets/behavior_tree.hpp>
#include <core/math/dvec3.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/ai/ai_recorder.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/ai/env_query.hpp>
#include <runtime/ai/smart_objects.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <tests/support/test_support.hpp>

// The AI recorder over a scene no engine made: an agent runs a behaviour
// tree of two timed activities, ticked by hand as the engine's
// behavior_trees system ticks it, and the recorder captures each frame as
// the engine's ai_recorder system does.

namespace
{
    namespace ai = runtime::ai;

    constexpr const char* k_day_tree = R"({
        "format": "alphaengine.behavior_tree", "version": 1,
        "blackboard": {"mode": "idle"},
        "root": {"type": "sequence", "name": "day", "children": [
            {"type": "task", "name": "to_walk", "task": "set", "args": {"key": "mode", "value": "walk"}},
            {"type": "wait", "name": "walk", "seconds": 1},
            {"type": "task", "name": "to_rest", "task": "set", "args": {"key": "mode", "value": "rest"}},
            {"type": "wait", "name": "rest", "seconds": 0.5}
        ]}
    })";

    struct recorder_fixture
    {
        recorder_fixture()
        {
            scenes.init();
            agent = &scenes.persistent_scene().create_node(core::string_id{"guard"});
            std::string error;
            std::optional<assets::behavior_tree> tree = assets::parse_behavior_tree(k_day_tree, "test", &error);
            REQUIRE_MESSAGE(tree.has_value(), error);
            agent->add_component(
                runtime::behavior_tree_component{std::make_shared<const assets::behavior_tree>(std::move(*tree))});
        }

        ~recorder_fixture()
        {
            scenes.quit();
        }

        recorder_fixture(const recorder_fixture&) = delete;
        recorder_fixture& operator=(const recorder_fixture&) = delete;

        // Runs @p frames frames of @p delta seconds, capturing each; the agent's state on each, by frame.
        std::vector<ai::agent_snapshot> run(int frames, double delta = 0.25)
        {
            std::vector<ai::agent_snapshot> states;
            for (int i = 0; i < frames; ++i)
            {
                runtime::tick_behavior_trees(scenes, static_cast<float>(delta));
                recorder.capture(scenes, delta);
                states.push_back(recorder.snapshot_of(*agent));
            }
            return states;
        }

        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::node* agent{nullptr};
        ai::ai_recorder recorder;
    };
} // namespace

TEST_CASE("ai recorder: only the changes are kept, and any frame's state is rebuilt from them")
{
    recorder_fixture fixture;
    const std::vector<ai::agent_snapshot> states = fixture.run(24);
    const ai::ai_recording& recording = fixture.recorder.recording();
    REQUIRE(recording.frames.size() == 24);
    CHECK(recording.frames.front().frame == 1);
    CHECK(recording.frames.back().seconds == doctest::Approx(6.0));
    REQUIRE(recording.agents.size() == 1);
    const ai::agent_track& track = recording.agents.front();
    CHECK(track.agent.id == 1);
    CHECK(track.agent.name == "guard");
    // The tree changes every few frames: only those keep a change, and each one keeps something.
    CHECK(track.deltas.size() < 24);
    CHECK(track.deltas.size() > 4);
    for (const ai::agent_delta& delta : track.deltas)
    {
        CHECK_FALSE(delta.empty());
        // A key that did not change is not kept again.
        for (const auto& [key, value] : delta.blackboard)
        {
            CHECK(key == "mode");
        }
    }
    CHECK(track.base == ai::agent_snapshot{});

    for (std::size_t frame = 1; frame <= states.size(); ++frame)
    {
        const std::optional<ai::agent_frame> rebuilt = recording.frame_of(1, frame);
        REQUIRE(rebuilt.has_value());
        CHECK(rebuilt->state == states[frame - 1]);
    }
    const std::optional<ai::agent_frame> first = recording.frame_of(1, 1);
    REQUIRE(first.has_value());
    CHECK(first->state.blackboard.at("mode") == ai::recorded_value{std::string{"walk"}});
    CHECK(first->state.tree_path == std::vector<std::uint32_t>{0, 2});
    CHECK(first->state.tree_statuses[1] == ai::status::success);
    CHECK_FALSE(recording.frame_of(2, 1).has_value());
    CHECK(recording.frame_at(1.0) == 4u);
    CHECK(recording.frame_at(0.0) == 1u);
}

TEST_CASE("ai recorder: the ring buffer drops the oldest frames, folding them into each agent's base")
{
    recorder_fixture fixture;
    fixture.recorder.set_seconds(1.0);
    const std::vector<ai::agent_snapshot> states = fixture.run(20);
    const ai::ai_recording& recording = fixture.recorder.recording();
    // One second at four frames a second, and the frame the second starts from.
    REQUIRE(recording.frames.size() == 5);
    CHECK(recording.frames.front().frame == 16);
    CHECK(recording.frames.back().frame == 20);
    CHECK_FALSE(recording.frame_of(1, 15).has_value());
    CHECK(recording.agents.front().base == states[14]);
    for (std::uint64_t frame = 16; frame <= 20; ++frame)
    {
        const std::optional<ai::agent_frame> rebuilt = recording.frame_of(1, frame);
        REQUIRE(rebuilt.has_value());
        CHECK(rebuilt->state == states[frame - 1]);
    }
    for (const ai::agent_delta& delta : recording.agents.front().deltas)
    {
        CHECK(delta.frame >= 16);
    }
}

TEST_CASE("ai recorder: a recording read from a file matches the one written")
{
    recorder_fixture fixture;
    runtime::node& target = fixture.scenes.persistent_scene().create_node(core::string_id{"intruder"});
    fixture.run(6);
    fixture.agent->get_component<runtime::behavior_tree_component>()->board()->set("target", target.handle());
    fixture.agent->get_component<runtime::behavior_tree_component>()->board()->set("last_seen",
                                                                                   core::math::vec3{1.0f, 2.0f, 3.0f});
    ai::record_log(*fixture.agent, "not recorded: no engine");
    fixture.recorder.log(*fixture.agent, "spotted the intruder");
    ai::recorded_shape line;
    line.shape = ai::recorded_shape::kind::line;
    line.from = core::math::dvec3{0.0, 0.0, 1.0};
    line.to = core::math::dvec3{4.0, 5.0, 1.0};
    line.color = core::math::vec4{1.0f, 0.0f, 0.0f, 1.0f};
    fixture.recorder.shape(*fixture.agent, line);
    fixture.run(10);

    const ai::ai_recording& written = fixture.recorder.recording();
    tests::temporary_directory directory;
    const std::string path = (directory.path() / "guard.airec.json").string();
    std::string error;
    REQUIRE_MESSAGE(fixture.recorder.save(path, &error), error);
    const std::optional<ai::ai_recording> read = ai::load_ai_recording(path, &error);
    REQUIRE_MESSAGE(read.has_value(), error);
    CHECK(*read == written);
    for (const ai::ai_recording::frame_info& frame : written.frames)
    {
        const std::optional<ai::agent_frame> before = written.frame_of(1, frame.frame);
        const std::optional<ai::agent_frame> after = read->frame_of(1, frame.frame);
        REQUIRE(before.has_value());
        REQUIRE(after.has_value());
        CHECK(after->state == before->state);
        CHECK(after->entries == before->entries);
        CHECK(after->shapes == before->shapes);
    }
    // The node a blackboard held is kept by its name, a vector as it was.
    const std::optional<ai::agent_frame> last = read->frame_of(1, written.frames.back().frame);
    REQUIRE(last.has_value());
    CHECK(last->state.blackboard.at("target") == ai::recorded_value{ai::recorded_node{"intruder"}});
    CHECK(ai::describe(last->state.blackboard.at("target")) == "node 'intruder'");
    CHECK(last->state.blackboard.at("last_seen") == ai::recorded_value{core::math::vec3{1.0f, 2.0f, 3.0f}});
    // The line and the shape landed on the frame they were made in.
    const std::optional<ai::agent_frame> logged = read->frame_of(1, 7);
    REQUIRE(logged.has_value());
    REQUIRE(logged->entries.size() == 1);
    CHECK(logged->entries[0].text == "spotted the intruder");
    REQUIRE(logged->shapes.size() == 1);
    CHECK(logged->shapes[0] == line);

    CHECK_FALSE(ai::ai_recording::from_json("{}", &error).has_value());
    CHECK(error.find("format") != std::string::npos);
    CHECK_FALSE(ai::ai_recording::from_json(R"({"format": "alphaengine.ai_recording", "version": 1,
        "agents": [{"id": 1, "name": "a", "base": {"tree_path": [], "states": [], "target": ""},
                    "deltas": [{"frame": 1, "tree_statuses": [[0, "sleeping"]]}]}]})",
                                            &error)
                    .has_value());
    CHECK_FALSE(ai::load_ai_recording((directory.path() / "missing.json").string(), &error).has_value());
}

TEST_CASE("ai recorder: lines, shapes, query answers and smart object claims land on their frame, by category")
{
    recorder_fixture fixture;
    runtime::node& bench = fixture.scenes.persistent_scene().create_node(core::string_id{"bench"});
    runtime::node& seat = fixture.scenes.persistent_scene().create_node(core::string_id{"seat"}, &bench);
    runtime::node& bystander = fixture.scenes.persistent_scene().create_node(core::string_id{"bystander"});

    ai::query_result answer;
    answer.candidates = 12;
    answer.items.push_back(ai::query_item{core::math::dvec3{1.0, 2.0, 0.0}, {}, 0.75f});
    answer.items.push_back(ai::query_item{core::math::dvec3{3.0, 2.0, 0.0}, {}, 0.5f});
    fixture.recorder.query_finished(*fixture.agent, answer);
    ai::smart_object_event claimed;
    claimed.kind = ai::smart_object_event_kind::claimed;
    claimed.object = &bench;
    claimed.slot = &seat;
    claimed.user = fixture.agent;
    claimed.action = "sit";
    fixture.recorder.smart_object(claimed);
    // An agent with nothing to capture still gets the lines logged about it.
    fixture.recorder.log(bystander, "waved");
    fixture.run(1);

    const ai::ai_recording& recording = fixture.recorder.recording();
    std::optional<ai::agent_frame> frame = recording.frame_of(1, 1);
    REQUIRE(frame.has_value());
    REQUIRE(frame->entries.size() == 2);
    CHECK(frame->entries[0].category == ai::record_category::queries);
    CHECK(frame->entries[0].text == "query answered (1.00, 2.00, 0.00), score 0.750, of 12 candidates");
    CHECK(frame->entries[1].category == ai::record_category::smart_objects);
    CHECK(frame->entries[1].text == "claimed the slot 'seat' of 'bench' to sit");
    CHECK(frame->shapes.size() == 2);
    const ai::agent_track* other = recording.find("bystander");
    REQUIRE(other != nullptr);
    const std::optional<ai::agent_frame> waved = recording.frame_of(other->agent.id, 1);
    REQUIRE(waved.has_value());
    REQUIRE(waved->entries.size() == 1);
    CHECK(waved->entries[0].text == "waved");
    // A frame keeps only what happened on it.
    fixture.run(1);
    frame = recording.frame_of(1, 2);
    REQUIRE(frame.has_value());
    CHECK(frame->entries.empty());

    // A category switched off keeps nothing of its own.
    fixture.recorder.set_categories(ai::all_record_categories & ~ai::record_bit(ai::record_category::tree) &
                                    ~ai::record_bit(ai::record_category::log));
    CHECK_FALSE(fixture.recorder.records(ai::record_category::tree));
    fixture.recorder.log(*fixture.agent, "dropped");
    CHECK(fixture.recorder.snapshot_of(*fixture.agent) == ai::agent_snapshot{});
    fixture.run(1);
    frame = recording.frame_of(1, 3);
    REQUIRE(frame.has_value());
    CHECK(frame->entries.empty());
    CHECK(frame->state.tree_path.empty());
    CHECK(frame->state.blackboard.empty());

    // A paused recorder keeps what it holds and records nothing more.
    fixture.recorder.set_paused(true);
    fixture.run(3);
    CHECK(recording.frames.size() == 3);
    CHECK(ai::record_category_from_name("smart_objects") == ai::record_category::smart_objects);
    CHECK(ai::record_category_name(ai::record_category::navigation) == "navigation");
    fixture.recorder.clear();
    CHECK(recording.frames.empty());
    CHECK(recording.agents.empty());
}
