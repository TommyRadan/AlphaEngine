// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/animation/warping.hpp>

#include <algorithm>
#include <cmath>

#include <runtime/animation/ik.hpp>

namespace math = core::math;

namespace runtime::animation
{
    namespace
    {
        // Below this speed, in metres per second, a character counts as standing still.
        constexpr float standing_speed = 0.05f;

        math::quat about(const math::vec3& axis, float angle) noexcept
        {
            const float s = std::sin(angle * 0.5f);
            return math::quat{std::cos(angle * 0.5f), axis.x * s, axis.y * s, axis.z * s};
        }

        std::size_t parent_of(const skeleton& skeleton, std::size_t joint) noexcept
        {
            return joint < skeleton.joint_count() ? skeleton.joints()[joint].parent : no_joint;
        }
    } // namespace

    float stride_scale(float speed, float animated_speed, float min_scale, float max_scale) noexcept
    {
        if (!(speed > standing_speed) || !(animated_speed > standing_speed))
        {
            return 1.0f;
        }
        return std::clamp(speed / animated_speed, min_scale, max_scale);
    }

    void warp_orientation(const skeleton& skeleton, std::vector<math::trs>& pose, const warp_rig& rig, float angle)
    {
        const std::size_t count = pose.size();
        if (rig.pelvis >= count || std::abs(angle) <= 1e-6f)
        {
            return;
        }
        std::vector<math::trs> model;
        model_pose(skeleton, pose, model);

        // The pelvis, and the legs under it, turn towards the direction of motion.
        const std::size_t pelvis_parent = parent_of(skeleton, rig.pelvis);
        const math::quat above = pelvis_parent < count ? model[pelvis_parent].rotation : math::quat{};
        pose[rig.pelvis].rotation =
            math::normalize(math::inverse(above) * about(rig.up, angle) * model[rig.pelvis].rotation);

        // Each spine joint turns back by its share, about the up axis as its
        // parent stood: the joints above the last one face as they did.
        if (rig.spine.empty())
        {
            return;
        }
        const math::quat back = about(rig.up, -angle / static_cast<float>(rig.spine.size()));
        for (const std::size_t joint : rig.spine)
        {
            if (joint >= count)
            {
                continue;
            }
            const std::size_t parent = parent_of(skeleton, joint);
            const math::quat frame = parent < count ? model[parent].rotation : math::quat{};
            pose[joint].rotation = math::normalize(math::inverse(frame) * back * frame * pose[joint].rotation);
        }
    }

    float warp_stride(
        const skeleton& skeleton, std::vector<math::trs>& pose, const warp_rig& rig, float scale, float direction)
    {
        const std::size_t count = pose.size();
        if (rig.pelvis >= count || std::abs(scale - 1.0f) <= 1e-4f)
        {
            return 0.0f;
        }
        std::vector<math::trs> model;
        model_pose(skeleton, pose, model);
        const math::vec3 motion = about(rig.up, direction) * rig.forward;
        const math::vec3 pelvis = model[rig.pelvis].translation;

        // Where each foot goes, and how far the pelvis must come down for the legs to reach.
        struct placed
        {
            std::size_t foot{no_joint};
            math::vec3 target{0.0f, 0.0f, 0.0f};
            math::quat turn{};
        };
        std::vector<placed> feet;
        float drop = 0.0f;
        for (const std::size_t foot : rig.feet)
        {
            const std::size_t knee = parent_of(skeleton, foot);
            const std::size_t hip = parent_of(skeleton, knee);
            if (foot >= count || knee >= count || hip >= count)
            {
                continue;
            }
            const math::vec3 at = model[foot].translation;
            const float along = math::dot(at - pelvis, motion);
            const math::vec3 target = at + motion * (along * (scale - 1.0f));
            feet.push_back(placed{foot, target, model[foot].rotation});

            const float reach = 0.995f * (math::length(model[knee].translation - model[hip].translation) +
                                          math::length(at - model[knee].translation));
            const math::vec3 span = target - model[hip].translation;
            const float depth = -math::dot(span, rig.up);
            const float across = math::length(span) * math::length(span) - depth * depth;
            if (across >= reach * reach)
            {
                drop = rig.max_drop;
                continue;
            }
            drop = std::max(drop, depth - std::sqrt(reach * reach - across));
        }
        drop = std::clamp(drop, 0.0f, rig.max_drop);
        if (drop > 0.0f)
        {
            const std::size_t parent = parent_of(skeleton, rig.pelvis);
            const math::trs above = parent < count ? model[parent] : math::trs{};
            pose[rig.pelvis].translation -= (math::inverse(above.rotation) * (rig.up * drop)) / above.scale;
        }

        // Each leg onto its foot, the foot keeping its turn.
        for (const placed& foot : feet)
        {
            solve_two_bone(skeleton, pose, foot.foot, foot.target, nullptr, 1.0f);
        }
        model_pose(skeleton, pose, model);
        for (const placed& foot : feet)
        {
            const std::size_t parent = parent_of(skeleton, foot.foot);
            pose[foot.foot].rotation = math::normalize(math::inverse(model[parent].rotation) * foot.turn);
        }
        return drop;
    }
} // namespace runtime::animation
