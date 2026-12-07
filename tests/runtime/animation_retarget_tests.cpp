// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <assets/gltf_importer.hpp>
#include <assets/humanoid_rig.hpp>
#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/ik.hpp>
#include <runtime/animation/retarget.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/gltf_instantiate.hpp>

namespace
{
    namespace math = core::math;
    using assets::humanoid_bone;
    using runtime::animation::animation_clip;
    using runtime::animation::joint_track;
    using runtime::animation::retarget_settings;
    using runtime::animation::retargeter;
    using runtime::animation::skeleton;
    using runtime::animation::skeleton_joint;

    math::quat turn(const math::vec3& axis, float radians)
    {
        const math::vec3 unit = math::normalize(axis);
        const float s = std::sin(radians / 2.0f);
        return math::quat{std::cos(radians / 2.0f), unit.x * s, unit.y * s, unit.z * s};
    }

    // A swing forwards of a limb of the source, which faces +X with +Y up: a turn about +Z.
    math::quat pitch(float degrees)
    {
        return turn(math::vec3{0.0f, 0.0f, 1.0f}, degrees * math::pi / 180.0f);
    }

    // The source: the samples' robot, facing +X with +Y up, its joints unturned at rest.
    constexpr std::size_t r_hips = 0;
    constexpr std::size_t r_upper_l = 3;
    constexpr std::size_t r_lower_l = 4;
    constexpr std::size_t r_foot_l = 5;
    constexpr std::size_t r_upper_r = 6;
    constexpr std::size_t r_lower_r = 7;
    constexpr std::size_t r_foot_r = 8;

    constexpr float thigh = 0.42f;
    constexpr float shin = 0.42f;
    constexpr float leg_below_hips = 0.05f;
    constexpr float ankle_height = 0.06f;

    std::shared_ptr<const skeleton> make_robot(bool rigged = true)
    {
        const auto joint = [](const char* name, std::size_t parent, math::vec3 at)
        {
            skeleton_joint out{.name = name, .parent = parent};
            out.bind_pose.translation = at;
            return out;
        };
        const std::size_t none = runtime::animation::no_joint;
        std::vector<skeleton_joint> joints{
            joint("hips", none, {0.0f, 0.95f, 0.0f}),
            joint("spine", r_hips, {0.0f, 0.15f, 0.0f}),
            joint("head", 1, {0.0f, 0.5f, 0.0f}),
            joint("upper_leg_l", r_hips, {0.0f, -leg_below_hips, -0.11f}),
            joint("lower_leg_l", r_upper_l, {0.0f, -thigh, 0.0f}),
            joint("foot_l", r_lower_l, {0.0f, -shin, 0.0f}),
            joint("upper_leg_r", r_hips, {0.0f, -leg_below_hips, 0.11f}),
            joint("lower_leg_r", r_upper_r, {0.0f, -thigh, 0.0f}),
            joint("foot_r", r_lower_r, {0.0f, -shin, 0.0f}),
        };
        assets::humanoid_map rig;
        if (rigged)
        {
            rig[humanoid_bone::hips] = r_hips;
            rig[humanoid_bone::spine] = 1;
            rig[humanoid_bone::head] = 2;
            rig[humanoid_bone::left_upper_leg] = r_upper_l;
            rig[humanoid_bone::left_lower_leg] = r_lower_l;
            rig[humanoid_bone::left_foot] = r_foot_l;
            rig[humanoid_bone::right_upper_leg] = r_upper_r;
            rig[humanoid_bone::right_lower_leg] = r_lower_r;
            rig[humanoid_bone::right_foot] = r_foot_r;
        }
        return std::make_shared<const skeleton>(
            std::move(joints), std::vector<runtime::animation::skeleton_skin>{}, rig);
    }

    // The swing angles (degrees) of one leg of the robot that put its ankle
    // forward metres ahead of the hips and its sole height above the
    // ground, the knee bending forwards and the foot kept level.
    struct leg_angles
    {
        float upper{0.0f};
        float lower{0.0f};
        float foot{0.0f};
    };

    leg_angles solve_leg(float forward, float height, float hips_y)
    {
        const float dx = forward;
        const float dy = ankle_height + height - (hips_y - leg_below_hips);
        const float reach = std::min(std::hypot(dx, dy), 0.999f * (thigh + shin));
        const float toward = std::atan2(dx, -dy);
        const float hip_bend = std::acos((thigh * thigh + reach * reach - shin * shin) / (2.0f * thigh * reach));
        const float knee_bend = std::acos((shin * shin + reach * reach - thigh * thigh) / (2.0f * shin * reach));
        const float upper = (toward + hip_bend) * 180.0f / math::pi;
        const float lower = -(hip_bend + knee_bend) * 180.0f / math::pi;
        return leg_angles{upper, lower, -(upper + lower)};
    }

    // The robot's walk: the hips carried forwards at 1.5 m/s over a cycle of
    // 0.8 s, each foot standing still on the ground for 60% of the cycle
    // (the left from the cycle's start, the right from its middle) and
    // swinging ahead, lifted, for the rest; 32 keys.
    constexpr float walk_speed = 1.5f;
    constexpr float walk_duration = 0.8f;
    constexpr float walk_duty = 0.6f;

    std::shared_ptr<const animation_clip> make_walk()
    {
        const float stance = walk_speed * walk_duration * walk_duty;
        const float reach = 0.97f * (thigh + shin);
        const float slope = -stance * (1.0f - walk_duty) / walk_duty;
        const auto foot = [&](float phase) -> std::pair<float, float>
        {
            if (phase < walk_duty)
            {
                return {stance / 2.0f - stance * phase / walk_duty, 0.0f};
            }
            const float f = (phase - walk_duty) / (1.0f - walk_duty);
            const float h00 = 2.0f * f * f * f - 3.0f * f * f + 1.0f;
            const float h10 = f * f * f - 2.0f * f * f + f;
            const float h01 = -2.0f * f * f * f + 3.0f * f * f;
            const float h11 = f * f * f - f * f;
            return {h00 * (-stance / 2.0f) + h10 * slope + h01 * (stance / 2.0f) + h11 * slope,
                    0.08f * std::sin(math::pi * f)};
        };
        const float hips_y = ankle_height + leg_below_hips + std::sqrt(reach * reach - stance * stance / 4.0f);

        std::vector<joint_track> tracks(9);
        for (std::size_t j = 0; j < tracks.size(); ++j)
        {
            tracks[j].joint = j;
        }
        constexpr int keys = 32;
        for (int k = 0; k <= keys; ++k)
        {
            const float phase = static_cast<float>(k) / keys;
            const float time = walk_duration * phase;
            tracks[r_hips].translation.keys.push_back(
                {time, math::vec3{walk_speed * walk_duration * phase, hips_y, 0.0f}});
            tracks[r_hips].rotation.keys.push_back({time, math::quat{}});
            tracks[1].rotation.keys.push_back({time, pitch(-3.0f)});
            tracks[2].rotation.keys.push_back({time, pitch(3.0f)});
            const std::pair<float, float> left = foot(phase);
            const std::pair<float, float> right = foot(std::fmod(phase + 0.5f, 1.0f));
            const leg_angles l = solve_leg(left.first, left.second, hips_y);
            const leg_angles r = solve_leg(right.first, right.second, hips_y);
            tracks[r_upper_l].rotation.keys.push_back({time, pitch(l.upper)});
            tracks[r_lower_l].rotation.keys.push_back({time, pitch(l.lower)});
            tracks[r_foot_l].rotation.keys.push_back({time, pitch(l.foot)});
            tracks[r_upper_r].rotation.keys.push_back({time, pitch(r.upper)});
            tracks[r_lower_r].rotation.keys.push_back({time, pitch(r.lower)});
            tracks[r_foot_r].rotation.keys.push_back({time, pitch(r.foot)});
        }
        std::vector<runtime::animation::clip_event> events{{0.0f, "footstep", "left"}, {0.4f, "footstep", "right"}};
        return std::make_shared<const animation_clip>("walk", std::move(tracks), std::move(events));
    }

    // The target: a strider of other proportions (hips 1.2 m above its
    // ankles, not 0.89; a thigh of 0.6 m over a shin of 0.5 m, not two of
    // 0.42 m), joint names and joint axes (its leg bones lie along their
    // own +Y, rolled a quarter turn, as an authoring tool exports them),
    // facing +Z, glTF's front, rather than +X, under an armature root, with
    // a tail no humanoid bone names. Built from model-space rest positions
    // and turns.
    struct strider_joint
    {
        const char* name;
        std::size_t parent;
        math::vec3 at;
        math::quat turned;
    };

    constexpr std::size_t s_armature = 0;
    constexpr std::size_t s_pelvis = 1;
    constexpr std::size_t s_tail = 4;
    constexpr std::size_t s_thigh_l = 5;
    constexpr std::size_t s_shin_l = 6;
    constexpr std::size_t s_ankle_l = 7;
    constexpr std::size_t s_thigh_r = 8;
    constexpr std::size_t s_shin_r = 9;
    constexpr std::size_t s_ankle_r = 10;
    constexpr float strider_thigh = 0.6f;
    constexpr float strider_shin = 0.5f;

    std::shared_ptr<const skeleton> make_strider(bool twisted_knee = false)
    {
        const std::size_t none = runtime::animation::no_joint;
        const math::quat down_bone = turn({0.0f, 0.0f, 1.0f}, math::pi) * turn({0.0f, 1.0f, 0.0f}, math::half_pi);
        std::vector<strider_joint> layout{
            {"armature", none, {0.0f, 0.0f, 0.0f}, math::quat{}},
            {"pelvis", s_armature, {0.0f, 1.25f, 0.0f}, turn({1.0f, 0.0f, 0.0f}, math::half_pi)},
            {"torso",
             s_pelvis,
             {0.0f, 1.45f, 0.0f},
             turn({1.0f, 0.0f, 0.0f}, math::half_pi) * turn({0.0f, 1.0f, 0.0f}, 0.4f)},
            {"skull", 2, {0.0f, 2.0f, 0.0f}, math::quat{}},
            {"tail", s_pelvis, {0.0f, 1.2f, -0.3f}, turn({1.0f, 0.0f, 0.0f}, 1.0f)},
            {"thigh.L", s_pelvis, {0.15f, 1.15f, 0.0f}, down_bone},
            {"shin.L", s_thigh_l, {0.15f, 0.55f, 0.0f}, down_bone},
            {"ankle.L", s_shin_l, {0.15f, 0.05f, 0.0f}, turn({1.0f, 0.0f, 0.0f}, -math::half_pi)},
            {"thigh.R", s_pelvis, {-0.15f, 1.15f, 0.0f}, down_bone},
            {"shin.R", s_thigh_r, {-0.15f, 0.55f, 0.0f}, down_bone},
            {"ankle.R", s_shin_r, {-0.15f, 0.05f, 0.0f}, turn({1.0f, 0.0f, 0.0f}, -math::half_pi)},
        };
        if (twisted_knee)
        {
            // A twist joint between the left shin and the ankle.
            layout.push_back({"twist.L", s_shin_l, {0.15f, 0.3f, 0.0f}, down_bone});
            layout[s_ankle_l].parent = layout.size() - 1;
        }
        std::vector<skeleton_joint> joints;
        for (const strider_joint& entry : layout)
        {
            skeleton_joint out{.name = entry.name, .parent = entry.parent};
            const math::vec3 above_at = entry.parent == none ? math::vec3{0.0f, 0.0f, 0.0f} : layout[entry.parent].at;
            const math::quat above_turned = entry.parent == none ? math::quat{} : layout[entry.parent].turned;
            out.bind_pose.translation = math::inverse(above_turned) * (entry.at - above_at);
            out.bind_pose.rotation = math::normalize(math::inverse(above_turned) * entry.turned);
            joints.push_back(out);
        }
        assets::humanoid_map rig;
        rig[humanoid_bone::hips] = s_pelvis;
        rig[humanoid_bone::spine] = 2;
        rig[humanoid_bone::head] = 3;
        rig[humanoid_bone::left_upper_leg] = s_thigh_l;
        rig[humanoid_bone::left_lower_leg] = s_shin_l;
        rig[humanoid_bone::left_foot] = s_ankle_l;
        rig[humanoid_bone::right_upper_leg] = s_thigh_r;
        rig[humanoid_bone::right_lower_leg] = s_shin_r;
        rig[humanoid_bone::right_foot] = s_ankle_r;
        return std::make_shared<const skeleton>(
            std::move(joints), std::vector<runtime::animation::skeleton_skin>{}, rig);
    }

    std::vector<math::trs> model_at(const skeleton& rig, const animation_clip& clip, float time)
    {
        std::vector<math::trs> pose = rig.bind_pose();
        clip.sample(time, pose);
        std::vector<math::trs> model;
        runtime::animation::model_pose(rig, pose, model);
        return model;
    }

    bool same_turn(const math::quat& a, const math::quat& b, float tolerance)
    {
        return std::abs(math::dot(a, b)) >= 1.0f - tolerance;
    }

    retargeter make_retargeter(std::shared_ptr<const skeleton> source,
                               std::shared_ptr<const skeleton> target,
                               retarget_settings settings = {})
    {
        std::string error;
        std::optional<retargeter> made = retargeter::create(std::move(source), std::move(target), settings, error);
        INFO(error);
        REQUIRE(made.has_value());
        return std::move(*made);
    }

    // Every 5 ms of the left foot's stance from @p start to 20 ms before it
    // lifts.
    std::vector<float> stance_times(float start)
    {
        std::vector<float> times;
        for (int k = 0; start + 0.005f * static_cast<float>(k) < walk_duration * walk_duty - 0.02f; ++k)
        {
            times.push_back(start + 0.005f * static_cast<float>(k));
        }
        return times;
    }

    // How far the strider's left ankle moves, at most, from where it stands
    // early in the left foot's stance, over the rest of the stance: what a
    // planted foot slides by.
    float left_stance_slide(const skeleton& strider, const animation_clip& clip)
    {
        const float start = 0.02f;
        const math::vec3 planted = model_at(strider, clip, start)[s_ankle_l].translation;
        float slide = 0.0f;
        for (const float time : stance_times(start))
        {
            slide = std::max(slide, math::distance(model_at(strider, clip, time)[s_ankle_l].translation, planted));
        }
        return slide;
    }
} // namespace

TEST_CASE("retarget: a skeleton finds a joint by its humanoid bone, its own names first")
{
    const std::shared_ptr<const skeleton> strider = make_strider();
    CHECK(strider->find_joint("left_foot") == s_ankle_l);
    CHECK(strider->find_joint("hips") == s_pelvis);
    CHECK(strider->find_joint("ankle.L") == s_ankle_l);
    CHECK(strider->find_joint("chest") == runtime::animation::no_joint);
    CHECK(strider->find_joint("tail") == s_tail);

    const std::shared_ptr<const skeleton> robot = make_robot();
    CHECK(robot->find_joint("hips") == r_hips);
    CHECK(robot->find_joint("right_lower_leg") == r_lower_r);
    CHECK(make_robot(false)->find_joint("right_lower_leg") == runtime::animation::no_joint);
}

TEST_CASE("retarget: a skeleton without the bones retargeting needs, or a leg that is not a chain, is refused")
{
    std::string error;
    CHECK_FALSE(retargeter::create(make_robot(false), make_strider(), {}, error).has_value());
    CHECK(error.find("source") != std::string::npos);
    CHECK(error.find("hips") != std::string::npos);
    error.clear();
    CHECK_FALSE(retargeter::create(make_robot(), nullptr, {}, error).has_value());
    CHECK_FALSE(error.empty());

    // A twist joint between the shin and the ankle: no two-bone leg to plant the foot with.
    error.clear();
    CHECK_FALSE(retargeter::create(make_robot(), make_strider(true), {}, error).has_value());
    CHECK(error.find("left_foot") != std::string::npos);
    CHECK(retargeter::create(make_robot(), make_strider(true), {.plant_feet = false}, error).has_value());
}

TEST_CASE("retarget: the frames align the skeletons' fronts and ups, and the scale is the hips' heights' ratio")
{
    const retargeter retarget = make_retargeter(make_robot(), make_strider());
    CHECK(retarget.scale() == doctest::Approx(1.2f / 0.89f).epsilon(1e-4));
    const math::vec3 front = retarget.alignment() * math::vec3{1.0f, 0.0f, 0.0f};
    const math::vec3 up = retarget.alignment() * math::vec3{0.0f, 1.0f, 0.0f};
    CHECK(math::distance(front, math::vec3{0.0f, 0.0f, 1.0f}) < 1e-5f);
    CHECK(math::distance(up, math::vec3{0.0f, 1.0f, 0.0f}) < 1e-5f);
}

TEST_CASE("retarget: the source at rest gives the target at rest")
{
    const std::shared_ptr<const skeleton> robot = make_robot();
    const std::shared_ptr<const skeleton> strider = make_strider();
    const retargeter retarget = make_retargeter(robot, strider);
    std::vector<math::trs> pose;
    retarget.retarget_pose(robot->bind_pose(), pose);
    REQUIRE(pose.size() == strider->joint_count());
    const std::vector<math::trs> rest = strider->bind_pose();
    for (std::size_t j = 0; j < pose.size(); ++j)
    {
        const std::string& name = strider->joints()[j].name;
        CAPTURE(name);
        CHECK(math::distance(pose[j].translation, rest[j].translation) < 1e-5f);
        // The legs, which planting the feet turns by two-bone IK, stop a
        // degree or two short of straight: the solver keeps a straight leg
        // a hair short of its full length.
        const bool leg = name.starts_with("thigh") || name.starts_with("shin") || name.starts_with("ankle");
        CHECK(same_turn(pose[j].rotation, rest[j].rotation, leg ? 2e-4f : 1e-6f));
    }
}

TEST_CASE("retarget: a walk keeps the target's planted foot still, its bones whole and its knees bending forwards")
{
    const std::shared_ptr<const skeleton> robot = make_robot();
    const std::shared_ptr<const skeleton> strider = make_strider();
    const std::shared_ptr<const animation_clip> walk = make_walk();

    // The source's own planted foot, for scale: still to within the keys' blending.
    float source_slide = 0.0f;
    const math::vec3 source_planted = model_at(*robot, *walk, 0.02f)[r_foot_l].translation;
    for (const float time : stance_times(0.02f))
    {
        source_slide =
            std::max(source_slide, math::distance(model_at(*robot, *walk, time)[r_foot_l].translation, source_planted));
    }

    const retargeter planted = make_retargeter(robot, strider);
    const std::shared_ptr<const animation_clip> clip = planted.retarget(*walk);
    const float slide = left_stance_slide(*strider, *clip);

    // Without planting the feet, the legs' other proportions slide the foot.
    const retargeter rotations_only = make_retargeter(robot, strider, {.plant_feet = false});
    const float loose_slide = left_stance_slide(*strider, *rotations_only.retarget(*walk));

    MESSAGE("planted foot slide over the stance: source ",
            source_slide,
            " m, retargeted ",
            slide,
            " m, retargeted by rotations alone ",
            loose_slide,
            " m");
    CHECK(slide < 0.002f);
    CHECK(slide <= planted.scale() * source_slide + 0.001f);
    CHECK(loose_slide > 0.02f);

    // Every sampled pose: the bones keep their lengths, the knees bend the
    // way the strider faces (+Z), the feet stay level while planted, and the
    // joints no bone names keep their rest pose.
    const std::vector<math::trs> rest = strider->bind_pose();
    std::vector<math::trs> rest_model;
    runtime::animation::model_pose(*strider, rest, rest_model);
    for (int k = 0; 0.01f * static_cast<float>(k) <= walk_duration; ++k)
    {
        const float time = 0.01f * static_cast<float>(k);
        CAPTURE(time);
        std::vector<math::trs> pose = rest;
        clip->sample(time, pose);
        std::vector<math::trs> model;
        runtime::animation::model_pose(*strider, pose, model);
        for (const auto& [upper, lower, ankle] :
             {std::tuple{s_thigh_l, s_shin_l, s_ankle_l}, std::tuple{s_thigh_r, s_shin_r, s_ankle_r}})
        {
            const math::vec3 hip = model[upper].translation;
            const math::vec3 knee = model[lower].translation;
            const math::vec3 foot = model[ankle].translation;
            CHECK(math::distance(hip, knee) == doctest::Approx(strider_thigh).epsilon(1e-4));
            CHECK(math::distance(knee, foot) == doctest::Approx(strider_shin).epsilon(1e-4));
            const math::vec3 along = math::normalize(foot - hip);
            const math::vec3 out = (knee - hip) - math::dot(knee - hip, along) * along;
            CHECK(out.z >= -1e-4f);
            CHECK(std::isfinite(foot.x));
        }
        CHECK(pose[s_tail].rotation.w == doctest::Approx(rest[s_tail].rotation.w));
        CHECK(math::distance(pose[s_tail].translation, rest[s_tail].translation) < 1e-6f);
        CHECK(same_turn(pose[s_armature].rotation, rest[s_armature].rotation, 1e-6f));
        if (time > 0.02f && time < walk_duration * walk_duty - 0.02f)
        {
            CHECK(same_turn(model[s_ankle_l].rotation, rest_model[s_ankle_l].rotation, 1e-5f));
        }
    }

    // The hips cover the source's ground scaled, along the strider's front.
    const math::vec3 start = model_at(*strider, *clip, 0.0f)[s_pelvis].translation;
    const math::vec3 end = model_at(*strider, *clip, walk_duration)[s_pelvis].translation;
    CHECK((end - start).z == doctest::Approx(planted.scale() * walk_speed * walk_duration).epsilon(1e-3));
    CHECK(std::abs((end - start).x) < 1e-4f);
}

TEST_CASE("retarget: a retargeted clip keeps the source's name, duration and events")
{
    const retargeter retarget = make_retargeter(make_robot(), make_strider());
    const std::shared_ptr<const animation_clip> walk = make_walk();
    const std::shared_ptr<const animation_clip> clip = retarget.retarget(*walk);
    CHECK(clip->name() == "walk");
    CHECK(clip->duration() == doctest::Approx(walk->duration()));
    REQUIRE(clip->events().size() == 2);
    CHECK(clip->events()[0].data == "left");
    CHECK(clip->events()[1].time == doctest::Approx(0.4f));

    // A track per bone the two rigs share, and a translation for the hips only.
    for (const joint_track& track : clip->tracks())
    {
        CHECK(track.joint != s_tail);
        CHECK(track.joint != s_armature);
        CHECK(track.rotation.keys.size() >= 33);
        CHECK(track.translation.empty() == (track.joint != s_pelvis));
    }
    CHECK(clip->tracks().size() == 9);
}

TEST_CASE("retarget: an animator takes another skeleton's clips through retargeting")
{
    const std::shared_ptr<const skeleton> robot = make_robot();
    runtime::animator_component strider{make_strider(), {}};
    const std::vector<std::shared_ptr<const animation_clip>> library{make_walk()};
    std::string error;
    REQUIRE(strider.retarget_clips(robot, library, error));
    REQUIRE(strider.clips().size() == 1);
    const std::size_t walk = strider.find_clip("walk");
    REQUIRE(walk != runtime::no_clip);
    CHECK(strider.clips()[walk]->tracks().front().joint < strider.skeleton()->joint_count());
    CHECK(strider.play(walk));

    // A skeleton with no humanoid rig cannot be retargeted onto.
    runtime::animator_component plain{make_robot(false), {}};
    CHECK_FALSE(plain.retarget_clips(robot, library, error));
    CHECK(error.find("target") != std::string::npos);
    CHECK(plain.clips().empty());
}

TEST_CASE("retarget: a glTF document's skeleton carries its humanoid rig")
{
    assets::gltf_document document;
    for (const char* name : {"pelvis", "thigh.L"})
    {
        assets::gltf_node node;
        node.name = name;
        document.nodes.push_back(node);
    }
    document.nodes[1].parent = 0;
    document.nodes[0].children = {1};
    assets::gltf_skin skin;
    skin.joints = {0, 1};
    document.skins.push_back(skin);
    document.humanoid[humanoid_bone::hips] = 0;
    document.humanoid[humanoid_bone::left_upper_leg] = 1;
    const std::shared_ptr<const skeleton> rig = runtime::gltf_skeleton(document);
    REQUIRE(rig != nullptr);
    CHECK(rig->humanoid() == document.humanoid);
    CHECK(rig->find_joint("left_upper_leg") == 1);
}
