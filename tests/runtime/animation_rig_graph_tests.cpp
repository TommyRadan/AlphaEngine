// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include <core/math/math.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/ik.hpp>
#include <runtime/animation/rig_graph.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>

namespace
{
    namespace math = core::math;
    using runtime::animation::rig_instance;
    using runtime::animation::skeleton;
    using runtime::animation::skeleton_joint;

    constexpr float pi = 3.14159265f;

    enum joint : std::size_t
    {
        root,
        spine,
        neck,
        head,
        arm,
        forearm,
        hand,
        tail,
    };

    // A figure facing +Z: a spine of three bones up from its root, an arm of
    // two bones out to the side (+X) from the neck, and a tail behind.
    std::shared_ptr<const skeleton> figure()
    {
        const auto at = [](const char* name, std::size_t parent, const math::vec3& translation)
        {
            skeleton_joint made;
            made.name = name;
            made.parent = parent;
            made.bind_pose.translation = translation;
            return made;
        };
        const std::size_t none = runtime::animation::no_joint;
        return std::make_shared<const skeleton>(std::vector<skeleton_joint>{
            at("root", none, {0.0f, 1.0f, 0.0f}),
            at("spine", root, {0.0f, 0.5f, 0.0f}),
            at("neck", spine, {0.0f, 0.5f, 0.0f}),
            at("head", neck, {0.0f, 0.2f, 0.0f}),
            at("arm", neck, {0.2f, 0.0f, 0.0f}),
            at("forearm", arm, {0.3f, 0.0f, 0.0f}),
            at("hand", forearm, {0.3f, 0.0f, 0.0f}),
            at("tail", root, {0.0f, 0.0f, -0.3f}),
        });
    }

    rig_instance rig(const std::string& text)
    {
        std::string error;
        auto graph = runtime::animation::parse_rig_graph(text, &error);
        INFO(error);
        REQUIRE(graph != nullptr);
        rig_instance made{graph, figure()};
        REQUIRE(made.is_valid());
        return made;
    }

    std::vector<math::trs> model_after(rig_instance& instance,
                                       const runtime::animation::graph_instance* graph = nullptr)
    {
        const auto body = figure();
        std::vector<math::trs> pose = body->bind_pose();
        instance.evaluate(pose, graph);
        std::vector<math::trs> model;
        runtime::animation::model_pose(*body, pose, model);
        return model;
    }

    void check_near(const math::vec3& a, const math::vec3& b, float tolerance = 1e-3f)
    {
        CHECK(a.x == doctest::Approx(b.x).epsilon(tolerance));
        CHECK(a.y == doctest::Approx(b.y).epsilon(tolerance));
        CHECK(a.z == doctest::Approx(b.z).epsilon(tolerance));
    }
} // namespace

TEST_CASE("rig graph: the data form reads inputs, nodes and operands, and refuses what is malformed")
{
    std::string error;
    auto graph = runtime::animation::parse_rig_graph(R"({
        "version": 1,
        "inputs": [ { "name": "look", "type": "point" }, { "name": "amount", "default": 0.5 } ],
        "nodes": [
            { "type": "get_position", "joint": "head", "output": "head_at" },
            { "type": "math", "op": "sub", "a": "$look", "b": "$head_at", "output": "to_look" },
            { "type": "look_at", "joint": "head", "target": "$look", "weight": "$amount", "max_angle": 45 }
        ]
    })",
                                                     &error);
    INFO(error);
    REQUIRE(graph != nullptr);
    REQUIRE(graph->inputs.size() == 2);
    CHECK(graph->inputs[0].type == runtime::animation::rig_input_type::point);
    CHECK(graph->inputs[1].default_value.scalar == doctest::Approx(0.5f));
    CHECK(graph->slot_names == std::vector<std::string>{"look", "amount", "head_at", "to_look"});
    CHECK(graph->nodes[1].kind == runtime::animation::rig_node_kind::math);
    CHECK(graph->nodes[2].max_angle == doctest::Approx(45.0f * pi / 180.0f));

    const auto refused = [&error](const std::string& nodes, const char* reason)
    {
        CHECK(runtime::animation::parse_rig_graph(R"({ "inputs": [ { "name": "s" } ], "nodes": [ )" + nodes + " ] }",
                                                  &error) == nullptr);
        INFO(error);
        CHECK(error.find(reason) != std::string::npos);
    };
    refused(R"({ "type": "wiggle", "joint": "head" })", "unknown type");
    refused(R"({ "type": "math", "op": "pow", "a": 1, "b": 2, "output": "x" })", "unknown op");
    refused(R"({ "type": "look_at", "joint": "head", "target": "$nowhere" })", "no input or earlier output");
    refused(R"({ "type": "look_at", "joint": "head", "target": "$s" })", "not a vector");
    refused(R"({ "type": "look_at", "target": [0, 0, 1] })", "no 'joint'");
    refused(R"({ "type": "math", "op": "dot", "a": 1, "b": [0, 1, 0], "output": "x" })", "two vectors");
    refused(R"({ "type": "math", "op": "add", "a": 1, "b": 2, "output": "s" })", "already");
}

TEST_CASE("rig graph: maths on scalars and vectors writes its outputs in order")
{
    rig_instance instance = rig(R"({
        "inputs": [ { "name": "v", "type": "vector", "default": [3, 0, 4] } ],
        "nodes": [
            { "type": "math", "op": "length", "a": "$v", "output": "length" },
            { "type": "math", "op": "normalize", "a": "$v", "output": "unit" },
            { "type": "math", "op": "mul", "a": "$unit", "b": 2, "output": "twice" },
            { "type": "math", "op": "cross", "a": [1, 0, 0], "b": [0, 1, 0], "output": "z" },
            { "type": "math", "op": "dot", "a": "$z", "b": "$v", "output": "along" },
            { "type": "math", "op": "lerp", "a": 10, "b": 20, "c": 0.25, "output": "between" },
            { "type": "math", "op": "clamp", "a": "$length", "b": 0, "c": 2, "output": "held" },
            { "type": "math", "op": "sin", "a": 30, "output": "half" },
            { "type": "math", "op": "div", "a": "$v", "b": 0, "output": "safe" }
        ]
    })");
    model_after(instance);
    CHECK(instance.value("length")->scalar == doctest::Approx(5.0f));
    check_near(instance.value("unit")->vector, math::vec3{0.6f, 0.0f, 0.8f});
    check_near(instance.value("twice")->vector, math::vec3{1.2f, 0.0f, 1.6f});
    check_near(instance.value("z")->vector, math::vec3{0.0f, 0.0f, 1.0f});
    CHECK(instance.value("along")->scalar == doctest::Approx(4.0f));
    CHECK(instance.value("between")->scalar == doctest::Approx(12.5f));
    CHECK(instance.value("held")->scalar == doctest::Approx(2.0f));
    CHECK(instance.value("half")->scalar == doctest::Approx(0.5f));
    check_near(instance.value("safe")->vector, math::vec3{0.0f, 0.0f, 0.0f});
    CHECK(instance.value("nothing") == nullptr);
}

TEST_CASE("rig graph: forward kinematics gets, sets and turns joints in either space, by weight")
{
    rig_instance instance = rig(R"({
        "inputs": [ { "name": "at", "type": "vector", "default": [0.5, 2.0, 0.5] } ],
        "nodes": [
            { "type": "set_position", "joint": "tail", "value": "$at" },
            { "type": "get_position", "joint": "tail", "output": "tail_at" },
            { "type": "add_rotation", "joint": "spine", "axis": [0, 0, 1], "angle": 90, "weight": 0.5 },
            { "type": "get_rotation", "joint": "spine", "space": "local", "output": "spine_turn" },
            { "type": "set_rotation", "joint": "head", "value": [0.7071068, 0, 0.7071068, 0] }
        ]
    })");
    const std::vector<math::trs> model = model_after(instance);
    check_near(model[tail].translation, math::vec3{0.5f, 2.0f, 0.5f});
    check_near(instance.value("tail_at")->vector, math::vec3{0.5f, 2.0f, 0.5f});
    // Half of a quarter turn about Z.
    const math::quat turn = instance.value("spine_turn")->rotation;
    CHECK(2.0f * std::acos(std::abs(turn.w)) == doctest::Approx(pi / 4.0f).epsilon(1e-3));
    // The head faces +X in model space whatever its parents turned.
    const math::vec3 facing = model[head].rotation * math::vec3{0.0f, 0.0f, 1.0f};
    check_near(facing, math::vec3{1.0f, 0.0f, 0.0f});
}

TEST_CASE("rig graph: the solvers reach their targets")
{
    rig_instance instance = rig(R"({
        "inputs": [ { "name": "reach", "type": "vector", "default": [0.4, 1.6, 0.3] },
                    { "name": "look", "type": "vector", "default": [0, 2.2, 5] } ],
        "nodes": [
            { "type": "two_bone", "joint": "hand", "target": "$reach", "bend": [0, 0, -1] },
            { "type": "look_at", "joint": "head", "target": "$look", "forward": [0, 0, 1] }
        ]
    })");
    std::vector<math::trs> model = model_after(instance);
    check_near(model[hand].translation, math::vec3{0.4f, 1.6f, 0.3f});
    const math::vec3 facing = math::normalize(model[head].rotation * math::vec3{0.0f, 0.0f, 1.0f});
    const math::vec3 wanted = math::normalize(math::vec3{0.0f, 2.2f, 5.0f} - model[head].translation);
    CHECK(math::dot(facing, wanted) == doctest::Approx(1.0f).epsilon(1e-4));

    rig_instance chain = rig(R"({ "nodes": [
        { "type": "fabrik", "joint": "head", "root": "spine", "target": [0.3, 2.0, 0.2], "iterations": 30 } ] })");
    model = model_after(chain);
    check_near(model[head].translation, math::vec3{0.3f, 2.0f, 0.2f}, 1e-2f);

    rig_instance body = rig(R"({ "nodes": [
        { "type": "full_body", "root": "root", "iterations": 20,
          "effectors": [ { "joint": "hand", "target": [0.6, 1.4, 0.4] } ] } ] })");
    model = model_after(body);
    check_near(model[hand].translation, math::vec3{0.6f, 1.4f, 0.4f}, 2e-2f);
}

TEST_CASE("rig graph: constraints aim, parent, copy and limit joints")
{
    rig_instance aimed = rig(R"({ "nodes": [
        { "type": "aim", "joint": "head", "target": [3, 2.2, 0], "forward": [0, 0, 1], "up": [0, 1, 0],
          "up_target": [0, 1, 0] } ] })");
    std::vector<math::trs> model = model_after(aimed);
    check_near(math::normalize(model[head].rotation * math::vec3{0.0f, 0.0f, 1.0f}), math::vec3{1.0f, 0.0f, 0.0f});
    check_near(model[head].rotation * math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{0.0f, 1.0f, 0.0f});

    // The tail follows the head turned and moved, as it stands to it in the bind pose.
    rig_instance parented = rig(R"({ "nodes": [
        { "type": "set_position", "joint": "head", "value": [1, 2.2, 0] },
        { "type": "set_rotation", "joint": "head", "value": [0.7071068, 0, 0.7071068, 0] },
        { "type": "parent", "joint": "tail", "source": "head" } ] })");
    model = model_after(parented);
    // In the bind pose the tail stands 1.2 m below and 0.3 m behind the head; turned a quarter about +Y,
    // behind (-Z) becomes -X.
    check_near(model[tail].translation, math::vec3{0.7f, 1.0f, 0.0f});

    rig_instance copied = rig(R"({ "nodes": [
        { "type": "set_position", "joint": "head", "value": [0.25, 2.5, 0.5] },
        { "type": "copy_position", "joint": "tail", "source": "head", "weight": 0.5 },
        { "type": "copy_scale", "joint": "hand", "source": "root" } ] })");
    model = model_after(copied);
    // Half way from the tail's bind place to the head's.
    check_near(model[tail].translation, math::vec3{0.125f, 1.75f, 0.1f});

    rig_instance limited = rig(R"({ "nodes": [
        { "type": "add_rotation", "joint": "spine", "axis": [1, 0, 0], "angle": 80 },
        { "type": "set_position", "joint": "tail", "value": [0, 1, -2], "space": "local" },
        { "type": "limit", "joint": "spine", "max_angle": 30 },
        { "type": "limit", "joint": "tail", "max_distance": 0.5 },
        { "type": "get_rotation", "joint": "spine", "space": "local", "output": "spine_turn" },
        { "type": "get_position", "joint": "tail", "space": "local", "output": "tail_at" } ] })");
    model_after(limited);
    const math::quat turn = limited.value("spine_turn")->rotation;
    CHECK(2.0f * std::acos(std::abs(turn.w)) == doctest::Approx(30.0f * pi / 180.0f).epsilon(1e-3));
    // Half a metre from its bind place (0, 0, -0.3), towards (0, 1, -2).
    const math::vec3 tail_at = limited.value("tail_at")->vector;
    CHECK(math::length(tail_at - math::vec3{0.0f, 0.0f, -0.3f}) == doctest::Approx(0.5f).epsilon(1e-3));
}

TEST_CASE("rig graph: operands read the animation graph's parameters, and the same inputs give the same pose")
{
    std::string error;
    auto animation = runtime::animation::parse_animation_graph(R"({
        "parameters": [ { "name": "lean", "default": 45 } ],
        "layers": [ { "name": "base", "entry": "still", "states": [ { "name": "still", "motion": "none" } ] } ] })",
                                                               &error);
    INFO(error);
    REQUIRE(animation != nullptr);
    const runtime::animation::graph_instance playing{animation, figure(), {}};
    rig_instance instance = rig(R"({ "nodes": [
        { "type": "add_rotation", "joint": "spine", "axis": [0, 0, 1], "angle": "@lean" },
        { "type": "get_rotation", "joint": "spine", "space": "local", "output": "turn" } ] })");
    model_after(instance, &playing);
    CHECK(2.0f * std::acos(std::abs(instance.value("turn")->rotation.w)) ==
          doctest::Approx(45.0f * pi / 180.0f).epsilon(1e-3));
    // Without a graph a parameter reads 0.
    model_after(instance);
    CHECK(std::abs(instance.value("turn")->rotation.w) == doctest::Approx(1.0f));

    rig_instance first = rig(R"({ "inputs": [ { "name": "to", "type": "vector", "default": [0.4, 1.7, 0.2] } ],
        "nodes": [ { "type": "two_bone", "joint": "hand", "target": "$to" },
                   { "type": "look_at", "joint": "head", "target": "$to" } ] })");
    rig_instance second = first;
    const std::vector<math::trs> a = model_after(first);
    const std::vector<math::trs> b = model_after(second);
    const std::vector<math::trs> again = model_after(first);
    for (std::size_t j = 0; j < a.size(); ++j)
    {
        CHECK(a[j].translation == b[j].translation);
        CHECK(a[j].rotation.x == b[j].rotation.x);
        CHECK(a[j].rotation.y == b[j].rotation.y);
        CHECK(a[j].rotation.z == b[j].rotation.z);
        CHECK(a[j].rotation.w == b[j].rotation.w);
        CHECK(a[j].translation == again[j].translation);
    }
}

TEST_CASE("rig graph: an animator runs its rig over its graph's pose, its point inputs taken from the world")
{
    std::string error;
    auto animation = runtime::animation::parse_animation_graph(R"({
        "layers": [ { "name": "base", "entry": "still", "states": [ { "name": "still", "motion": "none" } ] } ] })",
                                                               &error);
    REQUIRE(animation != nullptr);
    auto graph = runtime::animation::parse_rig_graph(R"({
        "inputs": [ { "name": "look", "type": "point" } ],
        "nodes": [ { "type": "look_at", "joint": "head", "target": "$look", "forward": [0, 0, 1] } ] })",
                                                     &error);
    REQUIRE(graph != nullptr);

    runtime::animator_component animator{figure(), {}};
    REQUIRE(animator.set_graph(animation));
    CHECK(animator.rig() == nullptr);
    REQUIRE(animator.set_rig(graph));
    REQUIRE(animator.rig() != nullptr);
    CHECK_FALSE(animator.set_rig_input("look", 1.0f));
    CHECK_FALSE(animator.set_rig_input("nowhere", math::dvec3{0.0, 0.0, 0.0}));
    // On no node, the skeleton's model space is the world.
    REQUIRE(animator.set_rig_input("look", math::dvec3{4.0, 2.2, 0.0}));
    animator.prepare_rig();
    animator.advance(1.0 / 60.0);
    std::vector<math::mat4> model;
    animator.animated_model_pose(model);
    const math::trs head_pose = math::to_trs(model[head]);
    check_near(math::normalize(head_pose.rotation * math::vec3{0.0f, 0.0f, 1.0f}), math::vec3{1.0f, 0.0f, 0.0f});

    REQUIRE(animator.set_rig(nullptr));
    CHECK(animator.rig() == nullptr);
}
