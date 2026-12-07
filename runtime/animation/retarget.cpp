// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/animation/retarget.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <tuple>
#include <utility>

#include <runtime/animation/ik.hpp>

namespace runtime::animation
{
    namespace
    {
        namespace math = core::math;
        using assets::humanoid_bone;

        // Lengths below this are taken as none.
        constexpr float k_epsilon = 1e-5f;

        // A skeleton's frame in its bind pose: up from the middle of the
        // ankles to the hips, right from the left upper leg to the right one
        // (square to up), forward square to both, and the hips' height above
        // the ankles. Unset when the skeleton gives no such frame.
        struct body_frame
        {
            math::vec3 forward{1.0f, 0.0f, 0.0f};
            math::vec3 up{0.0f, 0.0f, 1.0f};
            math::vec3 right{0.0f, 1.0f, 0.0f};
            float height{0.0f};
        };

        std::optional<body_frame>
        frame_of(const skeleton& rig, const std::vector<math::trs>& model, const char* which, std::string& error)
        {
            const assets::humanoid_map& bones = rig.humanoid();
            const math::vec3 hips = model[bones[humanoid_bone::hips]].translation;
            const math::vec3 ankles = 0.5f * (model[bones[humanoid_bone::left_foot]].translation +
                                              model[bones[humanoid_bone::right_foot]].translation);
            body_frame frame;
            const math::vec3 rise = hips - ankles;
            frame.height = math::length(rise);
            if (frame.height < k_epsilon)
            {
                error = std::string{"the "} + which + " skeleton's hips are not above its ankles in its bind pose";
                return std::nullopt;
            }
            frame.up = rise / frame.height;
            math::vec3 across = model[bones[humanoid_bone::right_upper_leg]].translation -
                                model[bones[humanoid_bone::left_upper_leg]].translation;
            across = across - math::dot(across, frame.up) * frame.up;
            if (math::length(across) < k_epsilon)
            {
                error = std::string{"the "} + which + " skeleton's legs have no width between them in its bind pose";
                return std::nullopt;
            }
            frame.right = math::normalize(across);
            frame.forward = math::cross(frame.up, frame.right);
            return frame;
        }

        // Joint indices with every parent ahead of its children.
        std::vector<std::size_t> parent_first_order(const skeleton& rig)
        {
            const std::vector<skeleton_joint>& joints = rig.joints();
            std::vector<std::size_t> depth(joints.size(), 0);
            for (std::size_t j = 0; j < joints.size(); ++j)
            {
                for (std::size_t up = joints[j].parent; up != no_joint; up = joints[up].parent)
                {
                    ++depth[j];
                }
            }
            std::vector<std::size_t> order(joints.size());
            std::iota(order.begin(), order.end(), std::size_t{0});
            std::stable_sort(
                order.begin(), order.end(), [&depth](std::size_t a, std::size_t b) { return depth[a] < depth[b]; });
            return order;
        }

        // The key times of every channel of @p clip, with its start and end.
        std::vector<float> key_times(const animation_clip& clip)
        {
            std::vector<float> times{0.0f, clip.duration()};
            for (const joint_track& track : clip.tracks())
            {
                for (const auto& key : track.translation.keys)
                {
                    times.push_back(key.time);
                }
                for (const auto& key : track.rotation.keys)
                {
                    times.push_back(key.time);
                }
                for (const auto& key : track.scale.keys)
                {
                    times.push_back(key.time);
                }
            }
            std::sort(times.begin(), times.end());
            times.erase(std::unique(times.begin(), times.end(), [](float a, float b) { return b - a < 1e-6f; }),
                        times.end());
            times.erase(std::remove_if(
                            times.begin(), times.end(), [&clip](float t) { return t < 0.0f || t > clip.duration(); }),
                        times.end());
            return times;
        }
    } // namespace

    std::optional<retargeter> retargeter::create(std::shared_ptr<const skeleton> source,
                                                 std::shared_ptr<const skeleton> target,
                                                 const retarget_settings& settings,
                                                 std::string& error)
    {
        if (source == nullptr || target == nullptr)
        {
            error = "retargeting needs a source and a target skeleton";
            return std::nullopt;
        }
        for (const auto& [rig, which] : {std::pair{source.get(), "source"}, std::pair{target.get(), "target"}})
        {
            if (const std::optional<humanoid_bone> missing = rig->humanoid().missing_required())
            {
                error = std::string{"the "} + which + " skeleton's humanoid rig has no '" +
                        std::string{assets::humanoid_bone_name(*missing)} + "'";
                return std::nullopt;
            }
        }

        retargeter made;
        made.m_source = std::move(source);
        made.m_target = std::move(target);
        made.m_settings = settings;
        const skeleton& from = *made.m_source;
        const skeleton& onto = *made.m_target;
        const assets::humanoid_map& from_bones = from.humanoid();
        const assets::humanoid_map& onto_bones = onto.humanoid();

        if (settings.plant_feet)
        {
            for (const auto& [upper, lower, foot] :
                 {std::tuple{humanoid_bone::left_upper_leg, humanoid_bone::left_lower_leg, humanoid_bone::left_foot},
                  std::tuple{
                      humanoid_bone::right_upper_leg, humanoid_bone::right_lower_leg, humanoid_bone::right_foot}})
            {
                if (onto.joints()[onto_bones[foot]].parent != onto_bones[lower] ||
                    onto.joints()[onto_bones[lower]].parent != onto_bones[upper])
                {
                    error = "the target skeleton's " + std::string{assets::humanoid_bone_name(foot)} +
                            " does not hang from its lower leg and that from its upper leg, which planting the feet "
                            "needs";
                    return std::nullopt;
                }
            }
        }

        std::vector<math::trs> from_model;
        std::vector<math::trs> onto_model;
        model_pose(from, from.bind_pose(), from_model);
        model_pose(onto, onto.bind_pose(), onto_model);
        const std::optional<body_frame> from_frame = frame_of(from, from_model, "source", error);
        const std::optional<body_frame> onto_frame = frame_of(onto, onto_model, "target", error);
        if (!from_frame.has_value() || !onto_frame.has_value())
        {
            return std::nullopt;
        }
        made.m_scale = onto_frame->height / from_frame->height;
        made.m_alignment = math::normalize(
            math::quat_from_basis(onto_frame->forward, onto_frame->up, onto_frame->right) *
            math::inverse(math::quat_from_basis(from_frame->forward, from_frame->up, from_frame->right)));

        made.m_target_bone.assign(onto.joint_count(), no_joint);
        for (std::size_t b = 0; b < assets::humanoid_bone_count; ++b)
        {
            const std::size_t from_joint = from_bones.joints[b];
            const std::size_t onto_joint = onto_bones.joints[b];
            if (from_joint == assets::humanoid_map::npos || onto_joint == assets::humanoid_map::npos ||
                made.m_target_bone[onto_joint] != no_joint)
            {
                continue;
            }
            made.m_target_bone[onto_joint] = made.m_bones.size();
            made.m_bones.push_back(
                bone_pair{from_joint, onto_joint, from_model[from_joint].rotation, onto_model[onto_joint].rotation});
        }

        made.m_source_hips = from_bones[humanoid_bone::hips];
        made.m_target_hips = onto_bones[humanoid_bone::hips];
        made.m_source_hips_bind = from_model[made.m_source_hips].translation;
        made.m_target_hips_bind = onto_model[made.m_target_hips].translation;
        made.m_target_forward = onto_frame->forward;

        const std::array<std::array<humanoid_bone, 3>, 2> legs{
            std::array{humanoid_bone::left_upper_leg, humanoid_bone::left_lower_leg, humanoid_bone::left_foot},
            std::array{humanoid_bone::right_upper_leg, humanoid_bone::right_lower_leg, humanoid_bone::right_foot}};
        for (std::size_t side = 0; side < legs.size(); ++side)
        {
            leg& out = made.m_legs[side];
            out.source_upper = from_bones[legs[side][0]];
            out.source_lower = from_bones[legs[side][1]];
            out.source_foot = from_bones[legs[side][2]];
            out.target_upper = onto_bones[legs[side][0]];
            out.target_lower = onto_bones[legs[side][1]];
            out.target_foot = onto_bones[legs[side][2]];
            out.source_ankle = from_model[out.source_foot].translation;
            out.target_ankle = onto_model[out.target_foot].translation;
        }

        made.m_target_order = parent_first_order(onto);
        return made;
    }

    const std::shared_ptr<const skeleton>& retargeter::source() const noexcept
    {
        return m_source;
    }

    const std::shared_ptr<const skeleton>& retargeter::target() const noexcept
    {
        return m_target;
    }

    const retarget_settings& retargeter::settings() const noexcept
    {
        return m_settings;
    }

    float retargeter::scale() const noexcept
    {
        return m_scale;
    }

    const core::math::quat& retargeter::alignment() const noexcept
    {
        return m_alignment;
    }

    void retargeter::retarget_pose(std::span<const core::math::trs> source_pose,
                                   std::vector<core::math::trs>& target_pose) const
    {
        const skeleton& from = *m_source;
        const skeleton& onto = *m_target;

        std::vector<math::trs> from_local = from.bind_pose();
        std::copy_n(source_pose.begin(), std::min(source_pose.size(), from_local.size()), from_local.begin());
        std::vector<math::trs> from_model;
        model_pose(from, from_local, from_model);

        // Each shared bone turns, in the target's model space, by the turn
        // its source bone makes from its bind pose, seen through the
        // alignment; every other joint keeps its bind pose against its
        // parent. Parents go first, so each joint's local rotation is taken
        // against its parent's final turn.
        target_pose = onto.bind_pose();
        const math::quat into = m_alignment;
        const math::quat back = math::inverse(m_alignment);
        std::vector<math::quat> turned(onto.joint_count());
        for (const std::size_t joint : m_target_order)
        {
            const std::size_t parent = onto.joints()[joint].parent;
            const math::quat above = parent == no_joint ? math::quat{} : turned[parent];
            const std::size_t bone = m_target_bone[joint];
            if (bone == no_joint)
            {
                turned[joint] = math::normalize(above * target_pose[joint].rotation);
                continue;
            }
            const bone_pair& pair = m_bones[bone];
            const math::quat turn = from_model[pair.source].rotation * math::inverse(pair.source_bind);
            turned[joint] = math::normalize(into * turn * back * pair.target_bind);
            target_pose[joint].rotation = math::normalize(math::inverse(above) * turned[joint]);
        }

        // The hips move from their bind position as the source's do, scaled.
        std::vector<math::trs> onto_model;
        model_pose(onto, target_pose, onto_model);
        const math::vec3 hips =
            m_target_hips_bind + m_scale * (into * (from_model[m_source_hips].translation - m_source_hips_bind));
        const std::size_t hips_parent = onto.joints()[m_target_hips].parent;
        if (hips_parent == no_joint)
        {
            target_pose[m_target_hips].translation = hips;
        }
        else
        {
            const math::trs& above = onto_model[hips_parent];
            const float scale = std::abs(above.scale.x) > k_epsilon ? above.scale.x : 1.0f;
            target_pose[m_target_hips].translation =
                (math::inverse(above.rotation) * (hips - above.translation)) / scale;
        }

        if (!m_settings.plant_feet)
        {
            return;
        }

        // Each ankle goes where the source's goes, moved from the target's
        // bind ankle by the source's movement from its own, scaled; the knee
        // bends the way the source's points, or, on a straight source leg,
        // the way the target's thigh turned its front.
        for (const leg& side : m_legs)
        {
            const math::vec3 ankle = from_model[side.source_foot].translation;
            const math::vec3 goal = side.target_ankle + m_scale * (into * (ankle - side.source_ankle));
            const math::vec3 hip = from_model[side.source_upper].translation;
            const math::vec3 knee = from_model[side.source_lower].translation;
            const math::vec3 reach = ankle - hip;
            const float reach_length = math::length(reach);
            math::vec3 bend = turned[side.target_upper] *
                              math::inverse(m_bones[m_target_bone[side.target_upper]].target_bind) * m_target_forward;
            if (reach_length > k_epsilon)
            {
                const math::vec3 along = reach / reach_length;
                const math::vec3 out = (knee - hip) - math::dot(knee - hip, along) * along;
                if (math::length(out) > 0.01f * reach_length)
                {
                    bend = into * math::normalize(out);
                }
            }
            solve_two_bone(onto, target_pose, side.target_foot, goal, &bend, 1.0f);
        }

        // The legs turned under the feet: give each foot back the turn the
        // rotations gave it, so a planted sole stays as the source's.
        model_pose(onto, target_pose, onto_model);
        for (const leg& side : m_legs)
        {
            target_pose[side.target_foot].rotation =
                math::normalize(math::inverse(onto_model[side.target_lower].rotation) * turned[side.target_foot]);
        }
    }

    std::shared_ptr<const animation_clip> retargeter::retarget(const animation_clip& clip) const
    {
        // The source's keys, and samples between them no further apart than
        // the sample rate asks.
        const std::vector<float> keys = key_times(clip);
        std::vector<float> times;
        const float step = m_settings.sample_rate > 0.0f ? 1.0f / m_settings.sample_rate : 0.0f;
        for (std::size_t k = 0; k < keys.size(); ++k)
        {
            times.push_back(keys[k]);
            if (k + 1 < keys.size() && step > 0.0f)
            {
                const float gap = keys[k + 1] - keys[k];
                const auto between = static_cast<int>(std::ceil(gap / step - 1e-4f)) - 1;
                for (int b = 1; b <= between; ++b)
                {
                    times.push_back(keys[k] + gap * static_cast<float>(b) / static_cast<float>(between + 1));
                }
            }
        }

        std::vector<joint_track> tracks(m_bones.size());
        std::size_t hips_track = 0;
        for (std::size_t b = 0; b < m_bones.size(); ++b)
        {
            tracks[b].joint = m_bones[b].target;
            tracks[b].rotation.mode = math::interpolation::linear;
            tracks[b].rotation.keys.reserve(times.size());
            if (m_bones[b].target == m_target_hips)
            {
                hips_track = b;
                tracks[b].translation.mode = math::interpolation::linear;
                tracks[b].translation.keys.reserve(times.size());
            }
        }

        std::vector<math::trs> source_pose = m_source->bind_pose();
        std::vector<math::trs> target_pose;
        for (const float time : times)
        {
            clip.sample(time, source_pose);
            retarget_pose(source_pose, target_pose);
            for (joint_track& track : tracks)
            {
                math::quat rotation = target_pose[track.joint].rotation;
                // Neighbouring keys on one hemisphere, so each segment blends the short way round.
                if (!track.rotation.keys.empty() && math::dot(track.rotation.keys.back().value, rotation) < 0.0f)
                {
                    rotation = rotation * -1.0f;
                }
                track.rotation.keys.push_back(math::keyframe<math::quat>{time, rotation});
            }
            tracks[hips_track].translation.keys.push_back(
                math::keyframe<math::vec3>{time, target_pose[m_target_hips].translation});
        }

        return std::make_shared<const animation_clip>(
            clip.name(), std::move(tracks), std::vector<clip_event>{clip.events().begin(), clip.events().end()});
    }
} // namespace runtime::animation
