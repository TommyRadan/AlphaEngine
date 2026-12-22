// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/animation/full_body_ik.hpp>

#include <algorithm>
#include <cmath>

#include <runtime/animation/ik.hpp>

#if ALPHA_WITH_PHYSICS
#include <assets/ragdoll.hpp>
#endif

namespace runtime::animation
{
    namespace
    {
        namespace math = core::math;

        constexpr float epsilon = 1e-6f;
#if ALPHA_WITH_PHYSICS
        constexpr float degrees = 0.017453292f;
#endif

        math::trs compose(const math::trs& parent, const math::trs& local)
        {
            math::trs out;
            out.translation = parent.translation + parent.rotation * (parent.scale * local.translation);
            out.rotation = math::normalize(parent.rotation * local.rotation);
            out.scale = parent.scale * local.scale;
            return out;
        }

        // The angle of a rotation about the x axis whose vector part lies along x.
        float angle_about_x(const math::quat& q)
        {
            const math::quat r = q.w < 0.0f ? -q : q;
            return 2.0f * std::atan2(r.x, r.w);
        }

        math::quat turn_about_x(float angle)
        {
            return math::quat{std::cos(angle * 0.5f), std::sin(angle * 0.5f), 0.0f, 0.0f};
        }

        // The rotation vector of a swing (a turn about an axis square to x).
        math::vec3 swing_vector(const math::quat& swing)
        {
            const math::quat r = swing.w < 0.0f ? -swing : swing;
            const math::vec3 axis{r.x, r.y, r.z};
            const float s = math::length(axis);
            if (s < epsilon)
            {
                return axis * 2.0f;
            }
            return axis * (2.0f * std::atan2(s, r.w) / s);
        }

        math::quat from_vector(const math::vec3& v)
        {
            const float angle = math::length(v);
            if (angle < epsilon)
            {
                return math::normalize(math::quat{1.0f, v.x * 0.5f, v.y * 0.5f, v.z * 0.5f});
            }
            const math::vec3 axis = v / angle;
            const float s = std::sin(angle * 0.5f);
            return math::quat{std::cos(angle * 0.5f), axis.x * s, axis.y * s, axis.z * s};
        }

        float stiffness_of(const full_body_settings& settings, std::size_t joint)
        {
            return joint < settings.stiffness.size() ? std::clamp(settings.stiffness[joint], 0.0f, 1.0f) : 0.0f;
        }

        // A weighted sum of rotations, each added in the hemisphere of the sum so far.
        void accumulate(math::quat& sum, const math::quat& q, float weight)
        {
            const math::quat aligned = math::dot(sum, q) < 0.0f ? -q : q;
            sum = sum + aligned * weight;
        }
    } // namespace

    math::quat clamp_to_limit(const joint_limit& limit, const math::quat& bind, const math::quat& local) noexcept
    {
        if (limit.kind == joint_limit_kind::none)
        {
            return local;
        }
        // The turn from the bind pose, in the limit's frame (x the twist or hinge axis).
        const math::quat relative =
            math::normalize(math::inverse(limit.frame) * math::inverse(bind) * local * limit.frame);
        const math::quat r = relative.w < 0.0f ? -relative : relative;
        const float twist_length = std::sqrt(r.w * r.w + r.x * r.x);
        const math::quat twist =
            twist_length > epsilon ? math::quat{r.w / twist_length, r.x / twist_length, 0.0f, 0.0f} : math::quat{};
        const float angle = angle_about_x(twist);
        const float held_angle = std::clamp(angle, limit.min_angle, limit.max_angle);

        math::quat held;
        if (limit.kind == joint_limit_kind::hinge)
        {
            if (held_angle == angle && twist_length > 1.0f - epsilon)
            {
                return local;
            }
            held = turn_about_x(held_angle);
        }
        else
        {
            const math::quat swing = math::normalize(r * math::inverse(twist));
            math::vec3 s = swing_vector(swing);
            // Within the ellipse of the two swing limits; scaled back onto its edge.
            const float ry = std::max(limit.swing_y, 0.0f);
            const float rz = std::max(limit.swing_z, 0.0f);
            const float ey = ry > epsilon ? s.y / ry : (std::abs(s.y) > epsilon ? 1e6f : 0.0f);
            const float ez = rz > epsilon ? s.z / rz : (std::abs(s.z) > epsilon ? 1e6f : 0.0f);
            const float extent = ey * ey + ez * ez;
            const bool swing_within = extent <= 1.0f;
            if (swing_within && held_angle == angle)
            {
                return local;
            }
            if (!swing_within)
            {
                const float scale = 1.0f / std::sqrt(extent);
                s = math::vec3{0.0f, ry > epsilon ? s.y * scale : 0.0f, rz > epsilon ? s.z * scale : 0.0f};
            }
            held = from_vector(s) * turn_about_x(held_angle);
        }
        return math::normalize(bind * limit.frame * held * math::inverse(limit.frame));
    }

    bool solve_full_body(const skeleton& skeleton,
                         std::vector<math::trs>& pose,
                         std::span<const full_body_effector> effectors,
                         const full_body_settings& settings)
    {
        const std::vector<skeleton_joint>& joints = skeleton.joints();
        const std::size_t count = joints.size();
        if (pose.size() != count)
        {
            return false;
        }

        // The chains: every joint from an effector up to the root, with the
        // weight of the effectors under it.
        std::vector<float> under(count, 0.0f);
        std::vector<std::size_t> effector_of(count, static_cast<std::size_t>(-1));
        bool any = false;
        for (std::size_t e = 0; e < effectors.size(); ++e)
        {
            const full_body_effector& effector = effectors[e];
            const float weight = std::clamp(effector.weight, 0.0f, 1.0f);
            if (!(weight > 0.0f) || effector.joint >= count)
            {
                continue;
            }
            any = true;
            effector_of[effector.joint] = e;
            for (std::size_t at = effector.joint, depth = 0; at != no_joint && depth <= count;
                 at = joints[at].parent, ++depth)
            {
                under[at] += weight;
                if (at == settings.root)
                {
                    break;
                }
            }
        }
        if (!any)
        {
            return false;
        }
        const auto on_chain = [&under](std::size_t joint) { return joint != no_joint && under[joint] > 0.0f; };
        // A chain's top: on a chain, its parent not (or the root).
        const auto is_top = [&](std::size_t joint)
        { return joint == settings.root || !on_chain(joints[joint].parent); };

        const std::vector<std::size_t>& order = skeleton.evaluation_order();
        std::vector<math::trs> model;
        model_pose(skeleton, pose, model);
        // Where the pose had each joint, and each bone's length.
        std::vector<math::vec3> start(count);
        std::vector<float> length(count, 0.0f);
        for (std::size_t j = 0; j < count; ++j)
        {
            start[j] = model[j].translation;
            const std::size_t parent = joints[j].parent;
            if (parent != no_joint)
            {
                length[j] = math::length(model[j].translation - model[parent].translation);
            }
        }

        // An effector's end point, where it has an offset, and its distance from the joint.
        std::vector<float> end_length(count, 0.0f);
        std::vector<math::vec3> offset_of(count, math::vec3{0.0f, 0.0f, 0.0f});
        const auto end_point = [&](std::size_t joint)
        { return model[joint].translation + model[joint].rotation * (model[joint].scale * offset_of[joint]); };
        std::vector<math::vec3> start_end(count);
        std::vector<math::vec3> wanted_end(count);
        std::vector<math::vec3> placed_end(count);
        for (std::size_t j = 0; j < count; ++j)
        {
            if (effector_of[j] < effectors.size())
            {
                offset_of[j] = effectors[effector_of[j]].offset;
                end_length[j] = math::length(model[j].scale * offset_of[j]);
                start_end[j] = end_point(j);
            }
        }

        std::vector<math::vec3> wanted(count);
        std::vector<math::vec3> placed(count);
        std::vector<math::vec3> pull(count);
        std::vector<math::vec3> carry(count);
        std::vector<float> pull_weight(count, 0.0f);
        const int passes = std::max(settings.iterations, 1);
        for (int pass = 0; pass < passes; ++pass)
        {
            // Up the chains, from the effectors: where each joint is wanted.
            std::fill(pull_weight.begin(), pull_weight.end(), 0.0f);
            std::fill(pull.begin(), pull.end(), math::vec3{0.0f, 0.0f, 0.0f});
            std::fill(carry.begin(), carry.end(), math::vec3{0.0f, 0.0f, 0.0f});
            for (auto it = order.rbegin(); it != order.rend(); ++it)
            {
                const std::size_t j = *it;
                if (!on_chain(j))
                {
                    continue;
                }
                const math::vec3 current = model[j].translation;
                if (effector_of[j] < effectors.size())
                {
                    const full_body_effector& effector = effectors[effector_of[j]];
                    const float weight = std::clamp(effector.weight, 0.0f, 1.0f);
                    if (end_length[j] > epsilon)
                    {
                        // The end point reaches; the joint stands its offset back from it.
                        wanted_end[j] = math::lerp(start_end[j], effector.position, weight);
                        const math::vec3 back = current - wanted_end[j];
                        const float distance = math::length(back);
                        const math::vec3 direction =
                            distance > epsilon ? back / distance : math::normalize(current - end_point(j));
                        wanted[j] = wanted_end[j] + direction * end_length[j];
                    }
                    else
                    {
                        wanted[j] = math::lerp(start[j], effector.position, weight);
                    }
                }
                else if (pull_weight[j] > 0.0f)
                {
                    // A stiff joint follows its chains as if its bones were
                    // rigid, so their pull passes on to the joints above.
                    wanted[j] =
                        math::lerp(pull[j] / pull_weight[j], carry[j] / pull_weight[j], stiffness_of(settings, j));
                }
                else
                {
                    wanted[j] = current;
                }
                const std::size_t parent = joints[j].parent;
                if (is_top(j) || parent == no_joint)
                {
                    continue;
                }
                // Where the parent stands at the bone's length from here.
                const math::vec3 away = model[parent].translation - wanted[j];
                const float distance = math::length(away);
                const math::vec3 direction =
                    distance > epsilon ? away / distance : math::normalize(model[parent].translation - current);
                pull[parent] += (wanted[j] + direction * length[j]) * under[j];
                carry[parent] += (wanted[j] + (model[parent].translation - current)) * under[j];
                pull_weight[parent] += under[j];
            }

            // Down the chains, from the tops: each joint at its bone's length.
            for (const std::size_t j : order)
            {
                if (!on_chain(j))
                {
                    continue;
                }
                if (is_top(j))
                {
                    placed[j] = j == settings.root
                                    ? math::lerp(wanted[j], model[j].translation, stiffness_of(settings, j))
                                    : model[j].translation;
                    continue;
                }
                const math::vec3 from = placed[joints[j].parent];
                const math::vec3 towards = wanted[j] - from;
                const float distance = math::length(towards);
                const math::vec3 direction =
                    distance > epsilon ? towards / distance : math::normalize(model[j].translation - from);
                placed[j] = from + direction * length[j];
            }
            for (const std::size_t j : order)
            {
                if (end_length[j] > epsilon && on_chain(j))
                {
                    const math::vec3 towards = wanted_end[j] - placed[j];
                    const float distance = math::length(towards);
                    const math::vec3 direction =
                        distance > epsilon ? towards / distance : math::normalize(end_point(j) - placed[j]);
                    placed_end[j] = placed[j] + direction * end_length[j];
                }
            }

            // Turn each joint on the chains to point its bones at the joints
            // placed below it, held to its limit; the root moved as placed.
            for (const std::size_t j : order)
            {
                const std::size_t parent = joints[j].parent;
                const math::trs above = parent == no_joint ? math::trs{} : model[parent];
                if (j == settings.root && on_chain(j))
                {
                    const math::vec3 local = math::inverse(above.rotation) * (placed[j] - above.translation);
                    pose[j].translation = local / above.scale;
                }
                model[j] = parent == no_joint ? pose[j] : compose(above, pose[j]);
                const bool has_end = end_length[j] > epsilon;
                if (!on_chain(j) || (effector_of[j] < effectors.size() && !has_end))
                {
                    continue;
                }
                math::quat turn{0.0f, 0.0f, 0.0f, 0.0f};
                float total = 0.0f;
                if (has_end)
                {
                    const math::vec3 bone = model[j].rotation * (model[j].scale * offset_of[j]);
                    const math::vec3 to = placed_end[j] - model[j].translation;
                    if (math::length(to) > epsilon)
                    {
                        accumulate(turn, rotation_between(bone, to), under[j]);
                        total += under[j];
                    }
                }
                for (std::size_t c = 0; c < count; ++c)
                {
                    if (joints[c].parent != j || !on_chain(c) || c == settings.root)
                    {
                        continue;
                    }
                    const math::vec3 bone = model[j].rotation * (model[j].scale * pose[c].translation);
                    const math::vec3 to = placed[c] - model[j].translation;
                    if (math::length(bone) <= epsilon || math::length(to) <= epsilon)
                    {
                        continue;
                    }
                    accumulate(turn, rotation_between(bone, to), under[c]);
                    total += under[c];
                }
                if (!(total > 0.0f) || math::dot(turn, turn) <= epsilon)
                {
                    continue;
                }
                // A stiff joint turns only part of the way each pass.
                const math::quat delta =
                    math::slerp(math::quat{}, math::normalize(turn), 1.0f - stiffness_of(settings, j));
                const math::quat local = math::normalize(math::inverse(above.rotation) * delta * model[j].rotation);
                pose[j].rotation = j < settings.limits.size()
                                       ? clamp_to_limit(settings.limits[j], joints[j].bind_pose.rotation, local)
                                       : local;
                model[j] = parent == no_joint ? pose[j] : compose(above, pose[j]);
            }
        }

        // Each effector with a rotation turned towards it, by its weight.
        for (const full_body_effector& effector : effectors)
        {
            const float weight = std::clamp(effector.weight, 0.0f, 1.0f);
            if (!effector.has_rotation || !(weight > 0.0f) || effector.joint >= count)
            {
                continue;
            }
            const std::size_t j = effector.joint;
            const std::size_t parent = joints[j].parent;
            const math::quat above = parent == no_joint ? math::quat{} : model[parent].rotation;
            const math::quat turned = math::slerp(model[j].rotation, math::normalize(effector.rotation), weight);
            const math::quat local = math::normalize(math::inverse(above) * turned);
            pose[j].rotation = j < settings.limits.size()
                                   ? clamp_to_limit(settings.limits[j], joints[j].bind_pose.rotation, local)
                                   : local;
        }
        return true;
    }

#if ALPHA_WITH_PHYSICS
    std::vector<joint_limit> joint_limits_from_ragdoll(const skeleton& skeleton, const assets::ragdoll& ragdoll)
    {
        const std::vector<skeleton_joint>& joints = skeleton.joints();
        const std::size_t count = joints.size();
        std::vector<joint_limit> limits(count);
        std::vector<bool> is_part(count, false);
        for (const assets::ragdoll_part& part : ragdoll.parts)
        {
            const std::size_t joint = skeleton.find_joint(part.joint);
            if (joint < count)
            {
                is_part[joint] = true;
            }
        }
        std::vector<math::trs> bind;
        model_pose(skeleton, skeleton.bind_pose(), bind);

        for (const assets::ragdoll_part& part : ragdoll.parts)
        {
            const std::size_t joint = skeleton.find_joint(part.joint);
            if (joint >= count)
            {
                continue;
            }
            // The part with no ancestor part is the root, which nothing limits.
            bool has_ancestor = false;
            for (std::size_t at = joints[joint].parent, depth = 0; at != no_joint && depth < count;
                 at = joints[at].parent, ++depth)
            {
                if (is_part[at])
                {
                    has_ancestor = true;
                    break;
                }
            }
            if (!has_ancestor)
            {
                continue;
            }

            // The bone's direction in the joint's own frame: towards the joint
            // part.to names, else its first child, else on from its parent.
            std::size_t to = part.to.empty() ? no_joint : skeleton.find_joint(part.to);
            if (to == no_joint)
            {
                for (std::size_t c = 0; c < count; ++c)
                {
                    if (joints[c].parent == joint)
                    {
                        to = c;
                        break;
                    }
                }
            }
            math::vec3 along = to != no_joint ? bind[to].translation - bind[joint].translation
                                              : bind[joint].translation - bind[joints[joint].parent].translation;
            along = math::inverse(bind[joint].rotation) * along;
            math::vec3 axis = part.axis.value_or(along);
            if (math::length(axis) <= epsilon)
            {
                axis = math::vec3{1.0f, 0.0f, 0.0f};
            }
            axis = math::normalize(axis);
            math::vec3 normal = part.normal.value_or(std::abs(axis.x) < 0.9f ? math::vec3{1.0f, 0.0f, 0.0f}
                                                                             : math::vec3{0.0f, 1.0f, 0.0f});
            normal = normal - axis * math::dot(normal, axis);
            if (math::length(normal) <= epsilon)
            {
                normal = std::abs(axis.x) < 0.9f ? math::vec3{1.0f, 0.0f, 0.0f} : math::vec3{0.0f, 1.0f, 0.0f};
                normal = normal - axis * math::dot(normal, axis);
            }
            normal = math::normalize(normal);

            joint_limit& limit = limits[joint];
            limit.frame = math::quat_from_basis(axis, normal, math::cross(axis, normal));
            if (part.constraint == assets::ragdoll_constraint::hinge)
            {
                limit.kind = joint_limit_kind::hinge;
                limit.min_angle = part.limit_min * degrees;
                limit.max_angle = part.limit_max * degrees;
            }
            else
            {
                limit.kind = joint_limit_kind::cone;
                limit.swing_y = part.cone_angle_y * degrees;
                limit.swing_z = part.cone_angle_z * degrees;
                limit.min_angle = part.twist_min * degrees;
                limit.max_angle = part.twist_max * degrees;
            }
        }
        return limits;
    }
#endif
} // namespace runtime::animation
