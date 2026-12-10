// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include <assets/ragdoll.hpp>
#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/ragdoll_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/physics/ragdoll.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

// A figure with an animator and a ragdoll on a floor, in a scene whose
// services hold a physics world, stepped by hand as the engine's stages are:
// the ragdolls take their targets, the world steps, the animators advance,
// then the ragdolls lay their poses over the animators', which write them.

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

    // A small figure standing on +Z with its feet at its model's origin: the hips, a spine, a head, an arm with a
    // hand out along +Y, and a leg with a foot.
    std::shared_ptr<const runtime::animation::skeleton> figure_skeleton()
    {
        return std::make_shared<const runtime::animation::skeleton>(std::vector<skeleton_joint>{
            joint("hips", no_joint, math::vec3{0.0f, 0.0f, 1.0f}),
            joint("spine", 0, math::vec3{0.0f, 0.0f, 0.3f}),
            joint("head", 1, math::vec3{0.0f, 0.0f, 0.4f}),
            joint("arm", 1, math::vec3{0.0f, 0.2f, 0.25f}),
            joint("hand", 3, math::vec3{0.0f, 0.4f, 0.0f}),
            joint("leg", 0, math::vec3{0.0f, 0.1f, -0.1f}),
            joint("foot", 5, math::vec3{0.0f, 0.0f, -0.9f}),
        });
    }

    // A part on every joint but the hand and the foot.
    assets::ragdoll figure_ragdoll()
    {
        assets::ragdoll asset;
        asset.forward = math::vec3{1.0f, 0.0f, 0.0f};
        asset.up = math::vec3{0.0f, 0.0f, 1.0f};
        asset.angular_damping = 0.2f;
        assets::ragdoll_part& hips = asset.parts.emplace_back();
        hips.joint = "hips";
        hips.shape = assets::ragdoll_shape::box;
        hips.half_extents = math::vec3{0.12f, 0.15f, 0.1f};
        hips.mass = 10.0f;
        assets::ragdoll_part& spine = asset.parts.emplace_back();
        spine.joint = "spine";
        spine.radius = 0.1f;
        spine.mass = 8.0f;
        assets::ragdoll_part& head = asset.parts.emplace_back();
        head.joint = "head";
        head.shape = assets::ragdoll_shape::sphere;
        head.radius = 0.1f;
        head.center = math::vec3{0.0f, 0.0f, 0.1f};
        head.mass = 4.0f;
        assets::ragdoll_part& arm = asset.parts.emplace_back();
        arm.joint = "arm";
        arm.radius = 0.05f;
        arm.mass = 2.0f;
        assets::ragdoll_part& leg = asset.parts.emplace_back();
        leg.joint = "leg";
        leg.radius = 0.07f;
        leg.mass = 6.0f;
        leg.constraint = assets::ragdoll_constraint::hinge;
        leg.axis = math::vec3{0.0f, 1.0f, 0.0f};
        leg.limit_min = -10.0f;
        leg.limit_max = 120.0f;
        return asset;
    }

    struct figure_fixture
    {
        explicit figure_fixture(const assets::ragdoll& asset = figure_ragdoll())
        {
            physics.init(&events, jobs);
            services.physics = &physics;
            scenes.init();

            runtime::node& floor = scene().create_node(core::string_id{"floor"});
            floor.transform.set_position(math::vec3{0.0f, 0.0f, -0.5f});
            floor.add_component(runtime::collider_component::box(math::vec3{40.0f, 40.0f, 0.5f}));

            const std::shared_ptr<const runtime::animation::skeleton> skeleton = figure_skeleton();
            frame = &scene().create_node(core::string_id{"figure"});
            const std::vector<skeleton_joint>& joints = skeleton->joints();
            for (std::size_t i = 0; i < joints.size(); ++i)
            {
                runtime::node* parent = joints[i].parent == no_joint ? frame : nodes[joints[i].parent];
                runtime::node& made = scene().create_node(core::string_id{joints[i].name}, parent);
                made.transform.set_trs(joints[i].bind_pose);
                nodes.push_back(&made);
            }
            runtime::animator_component animator{skeleton, {}};
            for (std::size_t i = 0; i < nodes.size(); ++i)
            {
                animator.bind_node(i, *nodes[i]);
            }
            nodes[0]->add_component(std::move(animator));
            nodes[0]->add_component(runtime::ragdoll_component{physics::make_ragdoll(asset)});
        }

        ~figure_fixture()
        {
            scenes.quit();
            physics.quit();
        }

        figure_fixture(const figure_fixture&) = delete;
        figure_fixture& operator=(const figure_fixture&) = delete;

        runtime::scene& scene()
        {
            return scenes.persistent_scene();
        }

        runtime::ragdoll_component& ragdoll()
        {
            return *nodes[0]->get_component<runtime::ragdoll_component>();
        }

        runtime::animator_component& animator()
        {
            return *nodes[0]->get_component<runtime::animator_component>();
        }

        runtime::node& node(const char* name)
        {
            for (runtime::node* candidate : nodes)
            {
                if (candidate->name() == core::string_id{name})
                {
                    return *candidate;
                }
            }
            FAIL("no node named " << name);
            return *frame;
        }

        // The engine's stages over @p seconds of fixed steps, each frame drawn at the latest step.
        void step(double seconds = k_step_seconds)
        {
            const auto count = static_cast<int>(std::lround(seconds / k_step_seconds));
            for (int i = 0; i < count; ++i)
            {
                scenes.apply_deferred();
                runtime::drive_ragdolls(scenes, k_step_seconds);
                physics.step(k_step_seconds);
                runtime::advance_animators(scenes, nullptr, nullptr, k_step_seconds);
                runtime::pose_ragdolls(scenes, 1.0);
                animator().apply(1.0);
                scenes.propagate_transforms();
            }
        }

        // Where the animation alone puts joint @p name in the world.
        math::vec3 animated_position(const char* name)
        {
            std::vector<math::mat4> model;
            animator().animated_model_pose(model);
            const std::size_t index = animator().skeleton()->find_joint(name);
            const math::mat4 world = animator().model_to_world(0) * model[index];
            return math::vec3{world.m[12], world.m[13], world.m[14]};
        }

        // Knocks the figure over backwards, from the head, and lets it lie.
        void knock_down()
        {
            step();
            ragdoll().set_mode(physics::ragdoll_mode::simulated);
            ragdoll().add_impulse_at(math::vec3{-25.0f, 0.0f, 0.0f}, *ragdoll().part_position("head"));
            step(3.0);
        }

        core::event_bus events;
        core::job_pool jobs;
        physics::world physics;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
        runtime::node* frame{nullptr};
        std::vector<runtime::node*> nodes;
    };

    void check_near(const math::vec3& actual, const math::vec3& expected, float tolerance)
    {
        CAPTURE(actual.x);
        CAPTURE(actual.y);
        CAPTURE(actual.z);
        CAPTURE(expected.x);
        CAPTURE(expected.y);
        CAPTURE(expected.z);
        CHECK(math::length(actual - expected) < tolerance);
    }
} // namespace

TEST_CASE("ragdoll component: its bodies follow the animation, then go limp and pose the model where they lie")
{
    figure_fixture fixture;
    fixture.step(0.1);
    runtime::ragdoll_component& ragdoll = fixture.ragdoll();
    REQUIRE(ragdoll.definition() != nullptr);
    CHECK(ragdoll.is_simulated());
    CHECK(ragdoll.blend() == 0.0f);
    CHECK_FALSE(fixture.animator().has_pose_override());
    check_near(*ragdoll.part_position("head"), fixture.node("head").world_position(), 1.0e-3f);
    CHECK_FALSE(ragdoll.part_position("hand").has_value());

    fixture.knock_down();
    CHECK(ragdoll.blend() == 1.0f);
    CHECK(fixture.animator().has_pose_override());
    const math::vec3 head = *ragdoll.part_position("head");
    CHECK(head.z < 0.5f);
    // The joints with parts are where their bodies are, and the hand keeps its place on the arm.
    check_near(fixture.node("head").world_position(), head, 1.0e-3f);
    check_near(fixture.node("arm").world_position(), *ragdoll.part_position("arm"), 1.0e-3f);
    const math::vec3 arm_to_hand = fixture.node("hand").world_position() - fixture.node("arm").world_position();
    CHECK(math::length(arm_to_hand) == doctest::Approx(0.4f).epsilon(0.01));
    // The animation, beneath, still stands where the figure stood.
    CHECK(fixture.animated_position("head").z == doctest::Approx(1.7f).epsilon(0.01));
}

TEST_CASE("ragdoll component: recover stands the model up where the ragdoll lies and blends back to the animation")
{
    figure_fixture fixture;
    fixture.knock_down();
    runtime::ragdoll_component& ragdoll = fixture.ragdoll();
    const math::vec3 lying_hips = *ragdoll.part_position("hips");
    const float lying_head = ragdoll.part_position("head")->z;
    REQUIRE(lying_head < 0.5f);

    REQUIRE(ragdoll.recover(0.5f));
    CHECK(ragdoll.mode() == physics::ragdoll_mode::kinematic);
    CHECK(ragdoll.blend() == 1.0f);
    // The model's frame stands upright on the floor, the hips over where they lie.
    const math::mat4 frame = fixture.frame->world_matrix();
    check_near(math::vec3{frame.m[8], frame.m[9], frame.m[10]}, math::vec3{0.0f, 0.0f, 1.0f}, 1.0e-3f);
    CHECK(frame.m[14] == doctest::Approx(0.0f).epsilon(0.01));
    const math::vec3 standing_hips = fixture.animated_position("hips");
    CHECK(standing_hips.x == doctest::Approx(lying_hips.x).epsilon(0.01));
    CHECK(standing_hips.y == doctest::Approx(lying_hips.y).epsilon(0.01));
    // Lying on its back with its feet towards -X, it gets up facing them.
    CHECK(frame.m[0] < -0.9f);

    fixture.step(0.25);
    CHECK(ragdoll.blend() == doctest::Approx(0.5f).epsilon(0.08));
    const auto rising_head = static_cast<float>(fixture.node("head").world_position().z);
    CHECK(rising_head > lying_head + 0.2f);
    CHECK(rising_head < 1.6f);

    fixture.step(0.35);
    CHECK(ragdoll.blend() == 0.0f);
    CHECK_FALSE(fixture.animator().has_pose_override());
    CHECK(fixture.node("head").world_position().z == doctest::Approx(1.7f).epsilon(0.01));
    // The bodies follow the model again.
    check_near(*ragdoll.part_position("head"), fixture.node("head").world_position(), 0.05f);
}

TEST_CASE("ragdoll component: back to kinematic with no blend, the model and the bodies take the animated pose at once")
{
    figure_fixture fixture;
    fixture.knock_down();
    runtime::ragdoll_component& ragdoll = fixture.ragdoll();
    ragdoll.set_mode(physics::ragdoll_mode::kinematic);
    fixture.step();
    CHECK(ragdoll.blend() == 0.0f);
    CHECK_FALSE(fixture.animator().has_pose_override());
    CHECK(fixture.node("head").world_position().z == doctest::Approx(1.7f).epsilon(0.01));
    check_near(*ragdoll.part_position("head"), fixture.animated_position("head"), 1.0e-3f);
}

TEST_CASE("ragdoll component: powered and pinned, it holds the animated pose and staggers back to it when hit")
{
    figure_fixture fixture;
    runtime::ragdoll_component& ragdoll = fixture.ragdoll();
    ragdoll.set_pinned(true);
    // Motors that hold the pose against gravity, but turn with too little torque to stop a blow at once.
    ragdoll.set_motor_max_torque(80.0f);
    ragdoll.set_mode(physics::ragdoll_mode::powered);
    fixture.step(1.0);
    CHECK(ragdoll.blend() == 1.0f);
    check_near(*ragdoll.part_position("head"), fixture.animated_position("head"), 0.05f);
    check_near(*ragdoll.part_position("hips"), fixture.animated_position("hips"), 1.0e-3f);

    ragdoll.add_impulse_at(math::vec3{20.0f, 0.0f, 0.0f}, *ragdoll.part_position("head"));
    fixture.step(0.1);
    const float sway = math::length(*ragdoll.part_position("head") - fixture.animated_position("head"));
    CAPTURE(sway);
    CHECK(sway > 0.05f);
    fixture.step(2.0);
    check_near(*ragdoll.part_position("head"), fixture.animated_position("head"), 0.05f);
    check_near(fixture.node("head").world_position(), *ragdoll.part_position("head"), 1.0e-3f);
}

TEST_CASE("ragdoll component: an asset that does not fit the skeleton builds no bodies")
{
    assets::ragdoll asset = figure_ragdoll();
    asset.parts.back().joint = "tail";
    figure_fixture fixture{asset};
    fixture.step(0.1);
    CHECK(fixture.ragdoll().definition() == nullptr);
    CHECK_FALSE(fixture.ragdoll().is_simulated());
    CHECK(fixture.physics.ragdoll_count() == 0);
    CHECK_FALSE(fixture.ragdoll().recover(0.5f));
}

namespace
{
    // The figure's ragdoll with a profile that keeps the hips and the leg on the animation while the spine, the head
    // and the arm hold it with their motors, and, with @p balance, feet on the leg's part.
    assets::ragdoll profiled_ragdoll(bool balance)
    {
        assets::ragdoll asset = figure_ragdoll();
        assets::ragdoll_profile& profile = asset.profiles.emplace_back();
        profile.name = "upper_body";
        profile.drive = assets::ragdoll_drive{assets::ragdoll_drive_mode::kinematic, 1.0f, 1.0f, 0.0f};
        profile.regions.push_back(assets::ragdoll_region{
            "spine", true, assets::ragdoll_drive{assets::ragdoll_drive_mode::powered, 1.0f, 1.0f, 1.0f}});
        if (balance)
        {
            asset.balance.feet = {"leg"};
            asset.balance.margin = 0.09f;
            asset.balance.rest_seconds = 0.5f;
            asset.balance.recover_seconds = 0.3f;
        }
        return asset;
    }
} // namespace

TEST_CASE("ragdoll component: a profile keeps the leg on the animation while a hit sways the upper body")
{
    figure_fixture fixture{profiled_ragdoll(false)};
    runtime::ragdoll_component& ragdoll = fixture.ragdoll();
    ragdoll.set_motor_max_torque(80.0f);
    CHECK_FALSE(ragdoll.set_profile("missing"));
    REQUIRE(ragdoll.set_profile("upper_body", 0.2f));
    fixture.step(1.0);
    CHECK(ragdoll.profile() == "upper_body");
    CHECK(ragdoll.blend() == doctest::Approx(1.0f));
    REQUIRE(ragdoll.part_strength("head").has_value());
    CHECK(*ragdoll.part_strength("head") == doctest::Approx(1.0f));
    check_near(*ragdoll.part_position("head"), fixture.animated_position("head"), 0.05f);

    runtime::ragdoll_hit_reaction reaction;
    reaction.drop = 0.9f;
    reaction.spread = 1;
    reaction.recovery_seconds = 1.0f;
    ragdoll.hit(*ragdoll.part_position("head"), math::vec3{20.0f, 0.0f, 0.0f}, reaction);
    fixture.step(0.15);
    // The struck head and its neighbour the spine sag; the leg, kinematic, keeps the animation.
    CHECK(*ragdoll.part_strength("head") < 0.5f);
    CHECK(*ragdoll.part_strength("spine") < 0.8f);
    CHECK(*ragdoll.part_strength("leg") == doctest::Approx(1.0f));
    const float sway = *ragdoll.part_offset("head");
    CAPTURE(sway);
    CHECK(sway > 0.05f);
    CHECK(*ragdoll.part_offset("leg") < 1.0e-3f);
    check_near(fixture.node("leg").world_position(), fixture.animated_position("leg"), 1.0e-3f);
    // The head's body shows: the model follows it.
    check_near(fixture.node("head").world_position(), *ragdoll.part_position("head"), 1.0e-3f);

    fixture.step(2.0);
    CHECK(*ragdoll.part_strength("head") == doctest::Approx(1.0f));
    check_near(*ragdoll.part_position("head"), fixture.animated_position("head"), 0.05f);
    CHECK(ragdoll.balance_state() == runtime::ragdoll_balance_state::standing);

    // A mode drops the profile.
    ragdoll.set_mode(physics::ragdoll_mode::kinematic);
    fixture.step();
    CHECK(ragdoll.profile().empty());
    CHECK_FALSE(ragdoll.part_strength("head").has_value());
}

TEST_CASE("ragdoll component: knocked off balance it falls, rests, gets up and takes its profile up again")
{
    figure_fixture fixture{profiled_ragdoll(true)};
    runtime::ragdoll_component& ragdoll = fixture.ragdoll();
    ragdoll.set_motor_max_torque(80.0f);
    REQUIRE(ragdoll.set_profile("upper_body"));
    fixture.step(1.0);
    CHECK(ragdoll.balance_state() == runtime::ragdoll_balance_state::standing);

    runtime::ragdoll_hit_reaction reaction;
    reaction.drop = 1.0f;
    reaction.spread = 2;
    reaction.recovery_seconds = 2.0f;
    ragdoll.hit(*ragdoll.part_position("head"), math::vec3{-60.0f, 0.0f, 0.0f}, reaction);
    bool fell = false;
    for (int i = 0; i < 120 && !fell; ++i)
    {
        fixture.step();
        fell = ragdoll.balance_state() == runtime::ragdoll_balance_state::fallen;
    }
    REQUIRE(fell);
    CHECK(ragdoll.mode() == physics::ragdoll_mode::simulated);
    CHECK(ragdoll.profile() == "upper_body");

    bool got_up = false;
    bool stood = false;
    for (int i = 0; i < 600 && !stood; ++i)
    {
        fixture.step();
        got_up = got_up || ragdoll.balance_state() == runtime::ragdoll_balance_state::getting_up;
        stood = got_up && ragdoll.balance_state() == runtime::ragdoll_balance_state::standing;
    }
    CHECK(got_up);
    REQUIRE(stood);
    fixture.step(1.0);
    CHECK(ragdoll.mode() == physics::ragdoll_mode::kinematic);
    REQUIRE(ragdoll.part_strength("head").has_value());
    // Upright again where it lay, on its profile.
    CHECK(ragdoll.blend() == doctest::Approx(1.0f));
    check_near(*ragdoll.part_position("head"), fixture.animated_position("head"), 0.05f);
    CHECK(fixture.animated_position("head").z > 1.5f);
}
