// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/face_rig.hpp>
#include <assets/humanoid_rig.hpp>
#include <core/guid.hpp>
#include <core/math/curve.hpp>
#include <core/math/math.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/skeleton.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;
    using runtime::animation::animation_clip;
    using runtime::animation::animation_graph;
    using runtime::animation::graph_instance;
    using runtime::animation::joint_track;
    using runtime::animation::no_graph_index;

    using clip_list = std::vector<std::shared_ptr<const animation_clip>>;

    // "root" with "arm" under it, both at the origin.
    std::shared_ptr<const runtime::animation::skeleton> make_skeleton()
    {
        return std::make_shared<const runtime::animation::skeleton>(std::vector<runtime::animation::skeleton_joint>{
            {.name = "root"},
            {.name = "arm", .parent = 0},
        });
    }

    // A clip holding @p joints at x = @p x for @p duration seconds.
    std::shared_ptr<const animation_clip>
    hold(const std::string& name, float x, float duration = 1.0f, const std::vector<std::size_t>& joints = {0, 1})
    {
        std::vector<joint_track> tracks;
        for (std::size_t joint : joints)
        {
            joint_track track;
            track.joint = joint;
            track.translation.keys = {{.time = 0.0f, .value = math::vec3{x, 0.0f, 0.0f}},
                                      {.time = duration, .value = math::vec3{x, 0.0f, 0.0f}}};
            tracks.push_back(std::move(track));
        }
        return std::make_shared<const animation_clip>(name, std::move(tracks));
    }

    // A clip giving joint 1's two morph targets @p first and @p second.
    std::shared_ptr<const animation_clip> face(const std::string& name, float first, float second)
    {
        joint_track track;
        track.joint = 1;
        for (float value : {first, second})
        {
            math::curve<float> curve;
            curve.keys = {{.time = 0.0f, .value = value}, {.time = 1.0f, .value = value}};
            track.weights.push_back(std::move(curve));
        }
        return std::make_shared<const animation_clip>(name, std::vector<joint_track>{std::move(track)});
    }

    std::shared_ptr<const animation_graph> parse(const std::string& text)
    {
        std::string error;
        std::shared_ptr<const animation_graph> graph = runtime::animation::parse_animation_graph(text, &error);
        INFO(error);
        REQUIRE(graph != nullptr);
        return graph;
    }

    std::string parse_error(const std::string& text)
    {
        std::string error;
        CHECK(runtime::animation::parse_animation_graph(text, &error) == nullptr);
        return error;
    }

    // Root and arm x of the instance's pose.
    std::pair<float, float> pose_x(graph_instance& instance)
    {
        std::vector<math::trs> pose;
        instance.evaluate(pose);
        REQUIRE(pose.size() == 2);
        return {pose[0].translation.x, pose[1].translation.x};
    }

    float root_x(graph_instance& instance)
    {
        return pose_x(instance).first;
    }

    // A single-layer graph whose one state blends over "speed" (1D).
    const char* const locomotion_graph = R"({
        "version": 1,
        "parameters": [ { "name": "speed", "type": "float" } ],
        "layers": [ { "name": "base", "states": [ { "name": "move", "motion": { "blend_1d": "speed", "children": [
            { "motion": "idle", "position": 0 },
            { "motion": "walk", "position": 1 },
            { "motion": "run", "position": 3 } ] } } ] } ]
    })";
} // namespace

TEST_CASE("animation graph: the data form reads into parameters, motions, layers and transitions")
{
    const auto graph = parse(R"({
        "version": 1,
        "parameters": [ { "name": "speed" }, { "name": "jump", "type": "trigger" },
                        { "name": "armed", "type": "bool", "default": true }, { "name": "gear", "type": "int", "default": 2 } ],
        "layers": [
          { "name": "base", "entry": "idle",
            "states": [ { "name": "jump", "motion": { "clip": "jump", "loop": false, "speed": 2 } },
                        { "name": "idle", "motion": "idle", "speed": 0.5, "speed_parameter": "speed" } ],
            "transitions": [ { "from": "idle", "to": "jump", "duration": 0.1, "conditions": [ { "parameter": "jump" } ] },
                             { "from": "jump", "to": "idle", "duration": 0.2, "exit_time": 0.9, "interruption": "source" },
                             { "from": "*", "to": "idle", "conditions": [ { "parameter": "speed", "test": "less", "value": 1 } ] } ] },
          { "name": "upper", "weight": 0.5, "blend": "additive", "mask": [ { "joint": "arm", "weight": 0.75, "children": false } ],
            "states": [ { "name": "aim", "motion": { "blend_2d": [ "speed", "gear" ], "children": [
                { "motion": "idle", "position": [ 0, 0 ] }, { "motion": "walk", "position": [ 1, 2 ] } ] } } ] } ]
    })");

    REQUIRE(graph->parameters.size() == 4);
    CHECK(graph->parameters[1].type == runtime::animation::parameter_type::trigger);
    CHECK(graph->parameters[2].default_value == 1.0f);
    CHECK(graph->parameters[3].default_value == 2.0f);
    CHECK(graph->find_parameter("armed") == 2);
    CHECK(graph->find_parameter("missing") == no_graph_index);

    REQUIRE(graph->layers.size() == 2);
    const auto& base = graph->layers[0];
    CHECK(base.entry_state == 1);
    CHECK(graph->find_state(0, "jump") == 0);
    CHECK(base.states[1].speed == 0.5f);
    CHECK(base.states[1].speed_parameter == 0);
    const auto& jump = graph->motions[base.states[0].motion];
    CHECK(jump.clip == "jump");
    CHECK_FALSE(jump.loop);
    CHECK(jump.speed == 2.0f);

    REQUIRE(base.transitions.size() == 3);
    CHECK(base.transitions[0].from == 1);
    CHECK(base.transitions[0].to == 0);
    CHECK(base.transitions[0].conditions[0].test == runtime::animation::condition_test::is_true);
    CHECK(base.transitions[1].has_exit_time);
    CHECK(base.transitions[1].exit_time == doctest::Approx(0.9f));
    CHECK(base.transitions[1].interruption == runtime::animation::interruption_source::source);
    CHECK(base.transitions[2].from == no_graph_index);
    CHECK(base.transitions[2].conditions[0].test == runtime::animation::condition_test::less);

    const auto& upper = graph->layers[1];
    CHECK(graph->find_layer("upper") == 1);
    CHECK(upper.weight == 0.5f);
    CHECK(upper.blend == runtime::animation::layer_blend::additive);
    REQUIRE(upper.mask.size() == 1);
    CHECK(upper.mask[0].weight == 0.75f);
    CHECK_FALSE(upper.mask[0].include_children);
    const auto& aim = graph->motions[upper.states[0].motion];
    CHECK(aim.kind == runtime::animation::motion_kind::blend_2d);
    CHECK(aim.parameter_y == 3);
    REQUIRE(aim.children.size() == 2);
    CHECK(aim.children[1].position.y == 2.0f);
}

TEST_CASE("animation graph: a malformed graph is refused and the error says why")
{
    CHECK(parse_error("[]").find("not a JSON object") != std::string::npos);
    CHECK(parse_error(R"({ "version": 2, "layers": [] })").find("version") != std::string::npos);
    CHECK(parse_error(R"({ "layers": [] })").find("no layers") != std::string::npos);
    CHECK(parse_error(R"({ "layers": [ { "name": "a", "states": [] } ] })").find("no states") != std::string::npos);
    CHECK(parse_error(R"({ "layers": [ { "name": "a", "states": [ { "name": "s", "motion": { "blend_1d": "x",
            "children": [ { "motion": "c", "position": 0 } ] } } ] } ] })")
              .find("'x'") != std::string::npos);
    CHECK(parse_error(R"({ "layers": [ { "name": "a", "states": [ { "name": "s", "motion": "c" } ],
            "transitions": [ { "to": "t" } ] } ] })")
              .find("no state") != std::string::npos);
    CHECK(parse_error(R"({ "layers": [ { "name": "a", "states": [ { "name": "s", "motion": "c" },
            { "name": "s", "motion": "c" } ] } ] })")
              .find("twice") != std::string::npos);
    CHECK(parse_error(R"({ "parameters": [ { "name": "p", "type": "vector" } ], "layers": [] })").find("vector") !=
          std::string::npos);
    CHECK(parse_error(R"({ "parameters": [ { "name": "p" } ], "layers": [ { "name": "a",
            "states": [ { "name": "s", "motion": "c" } ],
            "transitions": [ { "to": "s", "conditions": [ { "parameter": "p", "test": "greater" } ] } ] } ] })")
              .find("value") != std::string::npos);

    // A blend space that contains itself is refused by validation.
    animation_graph cyclic;
    cyclic.parameters.push_back({.name = "x"});
    cyclic.motions.push_back(
        {.kind = runtime::animation::motion_kind::blend_1d, .parameter_x = 0, .children = {{.motion = 0}}});
    cyclic.layers.push_back({.name = "a", .states = {{.name = "s", .motion = 0}}});
    std::string error;
    CHECK_FALSE(cyclic.validate(&error));
    CHECK(error.find("contains itself") != std::string::npos);
}

TEST_CASE("animation graph: a 1D blend space blends the two children around its parameter")
{
    graph_instance instance{
        parse(locomotion_graph), make_skeleton(), clip_list{hold("idle", 0.0f), hold("walk", 2.0f), hold("run", 6.0f)}};
    REQUIRE(instance.is_valid());

    CHECK(root_x(instance) == doctest::Approx(0.0f));
    CHECK(instance.set_float("speed", 0.5f));
    CHECK(root_x(instance) == doctest::Approx(1.0f));
    instance.set_float("speed", 2.0f);
    CHECK(root_x(instance) == doctest::Approx(4.0f));
    // Past either end, the end child alone.
    instance.set_float("speed", -1.0f);
    CHECK(root_x(instance) == doctest::Approx(0.0f));
    instance.set_float("speed", 5.0f);
    CHECK(root_x(instance) == doctest::Approx(6.0f));
    CHECK_FALSE(instance.set_float("missing", 1.0f));
}

TEST_CASE("animation graph: a 2D blend space weighs its children by gradient bands")
{
    const auto graph = parse(R"({
        "parameters": [ { "name": "x" }, { "name": "y" } ],
        "layers": [ { "name": "base", "states": [ { "name": "move", "motion": { "blend_2d": [ "x", "y" ], "children": [
            { "motion": "a", "position": [ 0, 0 ] },
            { "motion": "b", "position": [ 1, 0 ] },
            { "motion": "c", "position": [ 0, 1 ] } ] } } ] } ]
    })");
    graph_instance instance{graph, make_skeleton(), clip_list{hold("a", 0.0f), hold("b", 1.0f), hold("c", 2.0f)}};

    CHECK(root_x(instance) == doctest::Approx(0.0f));
    instance.set_float("x", 1.0f);
    CHECK(root_x(instance) == doctest::Approx(1.0f));
    instance.set_float("x", 0.0f);
    instance.set_float("y", 1.0f);
    CHECK(root_x(instance) == doctest::Approx(2.0f));
    // Halfway from a to b: a and b by half each, c by nothing.
    instance.set_float("x", 0.5f);
    instance.set_float("y", 0.0f);
    CHECK(root_x(instance) == doctest::Approx(0.5f));
}

TEST_CASE("animation graph: a blend space plays its children in step, at its blended length")
{
    // walk is 1 s long and run 0.5 s; halfway between them the state takes 0.75 s a pass.
    graph_instance instance{parse(locomotion_graph),
                            make_skeleton(),
                            clip_list{hold("idle", 0.0f), hold("walk", 2.0f, 1.0f), hold("run", 6.0f, 0.5f)}};
    instance.set_float("speed", 2.0f);
    instance.advance(0.375f);
    CHECK(instance.status(0).normalized_time == doctest::Approx(0.5f));
    instance.advance(0.375f);
    CHECK(instance.status(0).normalized_time == doctest::Approx(1.0f));
    CHECK(instance.state_name(0) == "move");
}

TEST_CASE("animation graph: a trigger takes its transition, cross-fading, and is consumed")
{
    const auto graph = parse(R"({
        "parameters": [ { "name": "jump", "type": "trigger" } ],
        "layers": [ { "name": "base",
            "states": [ { "name": "idle", "motion": "idle" }, { "name": "jump", "motion": { "clip": "jump", "loop": false } } ],
            "transitions": [ { "from": "idle", "to": "jump", "duration": 0.5, "conditions": [ { "parameter": "jump" } ] } ] } ]
    })");
    graph_instance instance{graph, make_skeleton(), clip_list{hold("idle", 0.0f), hold("jump", 4.0f, 2.0f)}};

    instance.advance(0.25f);
    CHECK(instance.state_name(0) == "idle");

    CHECK(instance.transitions_taken().empty());
    REQUIRE(instance.set_trigger("jump"));
    instance.advance(0.25f);
    CHECK(instance.state_name(0) == "jump");
    CHECK(instance.parameter("jump") == 0.0f);
    REQUIRE(instance.transitions_taken().size() == 1);
    const runtime::animation::graph_transition_event taken = instance.transitions_taken()[0];
    CHECK(taken.layer == 0);
    CHECK(taken.from_state == 0);
    CHECK(taken.to_state == 1);
    CHECK(taken.transition == 0);
    auto status = instance.status(0);
    CHECK(status.transition == 0);
    CHECK(status.previous_state == 0);
    CHECK(status.transition_progress == doctest::Approx(0.0f));
    CHECK(root_x(instance) == doctest::Approx(0.0f));

    instance.advance(0.25f);
    CHECK(instance.transitions_taken().empty());
    CHECK(instance.status(0).transition_progress == doctest::Approx(0.5f));
    CHECK(root_x(instance) == doctest::Approx(2.0f));

    instance.advance(0.25f);
    status = instance.status(0);
    CHECK(status.transition == no_graph_index);
    CHECK(status.previous_state == no_graph_index);
    CHECK(status.transition_progress == 1.0f);
    CHECK(root_x(instance) == doctest::Approx(4.0f));

    // An unset trigger takes nothing; a reset one neither.
    instance.set_state(0, 0);
    instance.set_trigger("jump");
    instance.reset_trigger("jump");
    instance.advance(0.25f);
    CHECK(instance.state_name(0) == "idle");
}

TEST_CASE("animation graph: an exit time waits for the state to play that far, every loop below 1")
{
    const auto graph = parse(R"({
        "parameters": [ { "name": "go", "type": "bool" } ],
        "layers": [ { "name": "base",
            "states": [ { "name": "land", "motion": { "clip": "land", "loop": false } },
                        { "name": "idle", "motion": "idle" },
                        { "name": "walk", "motion": "walk" } ],
            "transitions": [ { "from": "land", "to": "idle", "exit_time": 0.9 },
                             { "from": "idle", "to": "walk", "exit_time": 0.5, "conditions": [ { "parameter": "go" } ] } ] } ]
    })");
    graph_instance instance{
        graph, make_skeleton(), clip_list{hold("land", 1.0f), hold("idle", 0.0f), hold("walk", 2.0f)}};

    instance.advance(0.5f);
    CHECK(instance.state_name(0) == "land");
    instance.advance(0.5f);
    CHECK(instance.state_name(0) == "idle");

    // Set past the loop's halfway point: the transition waits for the next one.
    instance.advance(0.7f);
    instance.set_bool("go", true);
    instance.advance(0.2f);
    CHECK(instance.state_name(0) == "idle");
    instance.advance(0.5f);
    CHECK(instance.state_name(0) == "idle");
    instance.advance(0.2f);
    CHECK(instance.state_name(0) == "walk");
}

TEST_CASE("animation graph: conditions compare parameters, and an int parameter rounds")
{
    const auto graph = parse(R"({
        "parameters": [ { "name": "speed" }, { "name": "gear", "type": "int" } ],
        "layers": [ { "name": "base",
            "states": [ { "name": "idle", "motion": "idle" }, { "name": "walk", "motion": "walk" }, { "name": "drive", "motion": "run" } ],
            "transitions": [ { "from": "idle", "to": "walk", "conditions": [ { "parameter": "speed", "test": "greater", "value": 0.1 } ] },
                             { "from": "walk", "to": "idle", "conditions": [ { "parameter": "speed", "test": "less", "value": 0.1 } ] },
                             { "from": "*", "to": "drive", "conditions": [ { "parameter": "gear", "test": "equals", "value": 2 } ] },
                             { "from": "drive", "to": "idle", "conditions": [ { "parameter": "gear", "test": "not_equals", "value": 2 } ] } ] } ]
    })");
    graph_instance instance{
        graph, make_skeleton(), clip_list{hold("idle", 0.0f), hold("walk", 2.0f), hold("run", 6.0f)}};

    instance.set_float("speed", 0.5f);
    instance.advance(0.1f);
    CHECK(instance.state_name(0) == "walk");
    instance.set_float("speed", 0.0f);
    instance.advance(0.1f);
    CHECK(instance.state_name(0) == "idle");

    instance.set_float("gear", 1.6f);
    CHECK(instance.parameter("gear") == 2.0f);
    instance.advance(0.1f);
    CHECK(instance.state_name(0) == "drive");
    // An any-state transition never restarts the state it enters.
    instance.advance(0.5f);
    CHECK(instance.status(0).normalized_time == doctest::Approx(0.5f));
    instance.set_int("gear", 3);
    instance.advance(0.1f);
    CHECK(instance.state_name(0) == "idle");
}

TEST_CASE("animation graph: a transition's interruption source says what may cut into it")
{
    const auto make = [](const char* interruption)
    {
        return parse(std::string{R"({
            "parameters": [ { "name": "go", "type": "trigger" }, { "name": "alt", "type": "trigger" } ],
            "layers": [ { "name": "base",
                "states": [ { "name": "a", "motion": "idle" }, { "name": "b", "motion": "walk" }, { "name": "c", "motion": "run" } ],
                "transitions": [
                    { "from": "a", "to": "b", "duration": 1, "interruption": ")"} +
                     interruption + R"(", "conditions": [ { "parameter": "go" } ] },
                    { "from": "a", "to": "c", "duration": 1, "conditions": [ { "parameter": "alt" } ] } ] } ]
        })");
    };
    const clip_list clips{hold("idle", 0.0f), hold("walk", 2.0f), hold("run", 6.0f)};

    graph_instance held{make("none"), make_skeleton(), clips};
    held.set_trigger("go");
    held.advance(0.25f);
    held.set_trigger("alt");
    held.advance(0.25f);
    CHECK(held.state_name(0) == "b");
    CHECK(held.parameter("alt") == 1.0f);

    graph_instance cut{make("source"), make_skeleton(), clips};
    cut.set_trigger("go");
    cut.advance(0.25f);
    cut.advance(0.25f);
    const float before = root_x(cut);
    cut.set_trigger("alt");
    cut.advance(0.0f);
    CHECK(cut.state_name(0) == "c");
    CHECK(cut.status(0).previous_state == 1);
    // The interrupted blend carries on from where it was: no pop.
    CHECK(root_x(cut) == doctest::Approx(before));
}

TEST_CASE("animation graph: layers blend over the ones before them by weight and joint mask")
{
    const auto graph = parse(R"({
        "layers": [
          { "name": "base", "states": [ { "name": "s", "motion": "base" } ] },
          { "name": "upper", "mask": [ { "joint": "arm" } ], "states": [ { "name": "s", "motion": "wave" } ] },
          { "name": "lean", "blend": "additive", "weight": 0.5, "states": [ { "name": "s", "motion": "lean" } ] } ]
    })");
    graph_instance instance{
        graph,
        make_skeleton(),
        clip_list{hold("base", 1.0f), hold("wave", 5.0f), hold("lean", 2.0f, 1.0f, std::vector<std::size_t>{1})}};

    // The arm takes the masked layer, the root does not; the additive lean adds half its offset.
    auto [root, arm] = pose_x(instance);
    CHECK(root == doctest::Approx(1.0f));
    CHECK(arm == doctest::Approx(6.0f));

    CHECK(instance.set_layer_weight(1, 0.5f));
    CHECK(instance.set_layer_weight(2, 0.0f));
    std::tie(root, arm) = pose_x(instance);
    CHECK(root == doctest::Approx(1.0f));
    CHECK(arm == doctest::Approx(3.0f));
    CHECK(instance.status(1).weight == 0.5f);
    CHECK_FALSE(instance.set_layer_weight(3, 1.0f));
}

TEST_CASE("animation graph: a mask entry reaches the joints under it unless it says otherwise")
{
    const auto make = [](const char* children)
    {
        return parse(std::string{R"({ "layers": [
            { "name": "base", "states": [ { "name": "s", "motion": "base" } ] },
            { "name": "top", "mask": [ { "joint": "root", "weight": 0.5, "children": )"} +
                     children + R"( } ], "states": [ { "name": "s", "motion": "top" } ] } ] })");
    };
    const clip_list clips{hold("base", 0.0f), hold("top", 4.0f)};

    graph_instance reaching{make("true"), make_skeleton(), clips};
    auto [root, arm] = pose_x(reaching);
    CHECK(root == doctest::Approx(2.0f));
    CHECK(arm == doctest::Approx(2.0f));

    graph_instance alone{make("false"), make_skeleton(), clips};
    std::tie(root, arm) = pose_x(alone);
    CHECK(root == doctest::Approx(2.0f));
    CHECK(arm == doctest::Approx(0.0f));
}

TEST_CASE("animation graph: the graph drives morph-target weights the way it drives the pose")
{
    const auto graph = parse(R"({
        "parameters": [ { "name": "smile" } ],
        "layers": [ { "name": "face", "states": [ { "name": "s", "motion": { "blend_1d": "smile", "children": [
            { "motion": "neutral", "position": 0 }, { "motion": "grin", "position": 1 } ] } } ] } ]
    })");
    graph_instance instance{graph, make_skeleton(), clip_list{face("neutral", 0.0f, 0.0f), face("grin", 1.0f, 0.5f)}};

    const std::vector<float> rest{0.25f, 0.25f};
    std::vector<float> weights;
    instance.set_float("smile", 0.5f);
    REQUIRE(instance.evaluate_weights(1, rest, weights));
    REQUIRE(weights.size() == 2);
    CHECK(weights[0] == doctest::Approx(0.5f));
    CHECK(weights[1] == doctest::Approx(0.25f));

    // A joint no clip gives weights keeps its rest weights.
    CHECK_FALSE(instance.evaluate_weights(0, rest, weights));
    CHECK(weights == rest);
}

TEST_CASE("animation graph: a layer's morph mask reaches the targets it names, by the face rig or by name")
{
    const auto make = [](const char* morph_mask)
    {
        return parse(std::string{R"({ "layers": [
            { "name": "body", "states": [ { "name": "s", "motion": "body" } ] },
            { "name": "face", "mask": [ { "joint": "root", "children": false } ], "morph_mask": )"} +
                     morph_mask + R"(, "states": [ { "name": "s", "motion": "grin" } ] } ] })");
    };
    // The skeleton's face rig maps mouthSmileLeft to "Smile"; "jawOpen" is a target of ARKit's name.
    assets::face_map face_rig;
    face_rig.present = true;
    face_rig.targets[static_cast<std::size_t>(assets::face_shape::mouth_smile_left)] = "Smile";
    const auto skeleton = std::make_shared<const runtime::animation::skeleton>(
        std::vector<runtime::animation::skeleton_joint>{{.name = "root"}, {.name = "arm", .parent = 0}},
        std::vector<runtime::animation::skeleton_skin>{},
        assets::humanoid_map{},
        face_rig);
    const clip_list clips{face("body", 0.2f, 0.2f), face("grin", 1.0f, 1.0f)};
    const std::vector<float> rest{0.0f, 0.0f, 0.0f};
    const std::vector<std::string> names{"Smile", "jawOpen", "Blink"};
    std::vector<float> weights;

    // A shape of the face rig, on a joint the joint mask leaves out: the
    // morph mask alone says what the layer reaches.
    graph_instance shape{make(R"([ { "target": "mouthSmileLeft" } ])"), skeleton, clips};
    REQUIRE(shape.is_valid());
    REQUIRE(shape.evaluate_weights(1, rest, weights, names));
    CHECK(weights[0] == doctest::Approx(1.0f));
    CHECK(weights[1] == doctest::Approx(0.2f));

    // A target by its own name, at a weight.
    graph_instance named{make(R"([ { "target": "jawOpen", "weight": 0.5 } ])"), skeleton, clips};
    REQUIRE(named.evaluate_weights(1, rest, weights, names));
    CHECK(weights[0] == doctest::Approx(0.2f));
    CHECK(weights[1] == doctest::Approx(0.6f));

    // Every target the face rig reaches.
    graph_instance whole{make(R"([ { "face": true } ])"), skeleton, clips};
    REQUIRE(whole.evaluate_weights(1, rest, weights, names));
    CHECK(weights[0] == doctest::Approx(1.0f));
    CHECK(weights[1] == doctest::Approx(1.0f));

    // Without the mesh's names a masked layer reaches nothing.
    REQUIRE(whole.evaluate_weights(1, rest, weights));
    CHECK(weights[0] == doctest::Approx(0.2f));
    CHECK(weights[1] == doctest::Approx(0.2f));
}

TEST_CASE("animation graph: a clip the rig lacks plays the bind pose, and set_state jumps straight in")
{
    graph_instance instance{parse(locomotion_graph), make_skeleton(), clip_list{hold("walk", 2.0f)}};
    REQUIRE(instance.is_valid());
    instance.set_float("speed", 3.0f);
    CHECK(root_x(instance) == doctest::Approx(0.0f));
    instance.set_float("speed", 1.0f);
    CHECK(root_x(instance) == doctest::Approx(2.0f));

    CHECK_FALSE(instance.set_state(0, 4));
    CHECK_FALSE(instance.set_state(2, 0));
    CHECK(instance.state_name(3).empty());

    graph_instance empty;
    CHECK_FALSE(empty.is_valid());
    CHECK(empty.layer_count() == 0);
    empty.advance(1.0f);
}

TEST_CASE("animation graph: a graph file is an asset, loaded by its path or by the GUID its meta gives it")
{
    tests::temporary_directory directory;
    directory.write_file("anims/hero.animgraph.json", locomotion_graph);
    REQUIRE(core::default_vfs().mount_count() == 0);
    core::default_vfs().mount_directory(directory.path());
    assets::asset_database database{directory.path()};
    database.scan();
    const std::optional<core::guid> id = database.guid_of("anims/hero.animgraph.json");

    std::string error;
    const auto by_path = runtime::animation::load_animation_graph_reference("anims/hero.animgraph.json", &database);
    const auto by_guid =
        id ? runtime::animation::load_animation_graph_reference(id->to_string(), &database, &error) : nullptr;
    const auto unknown =
        runtime::animation::load_animation_graph_reference(core::guid::generate().to_string(), &database, &error);
    const std::string unknown_error = error;
    const auto no_database =
        id ? runtime::animation::load_animation_graph_reference(id->to_string(), nullptr, &error) : nullptr;
    const std::string no_database_error = error;
    const auto missing = runtime::animation::load_animation_graph_reference("anims/none.animgraph.json", &database);
    core::default_vfs().unmount_all();

    REQUIRE(id.has_value());
    CHECK(std::filesystem::exists(directory.path() / "anims/hero.animgraph.json.meta"));
    REQUIRE(by_path != nullptr);
    REQUIRE(by_guid != nullptr);
    CHECK(by_guid->layers.size() == 1);
    CHECK(unknown == nullptr);
    CHECK(unknown_error.find("no asset") != std::string::npos);
    CHECK(no_database == nullptr);
    CHECK(no_database_error.find("no asset database") != std::string::npos);
    CHECK(missing == nullptr);
}
