// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/animation/ik.hpp>

#include <algorithm>
#include <cmath>

namespace runtime::animation
{
    namespace
    {
        namespace math = core::math;

        constexpr float epsilon = 1e-6f;

        // The model-space transform of a parent composed with a child's local one.
        math::trs compose(const math::trs& parent, const math::trs& local)
        {
            math::trs out;
            out.translation = parent.translation + parent.rotation * (parent.scale * local.translation);
            out.rotation = math::normalize(parent.rotation * local.rotation);
            out.scale = parent.scale * local.scale;
            return out;
        }

        // The model-space rotation of @p joint's parent (identity for a root).
        math::quat parent_rotation(const skeleton& skeleton, const std::vector<math::trs>& model, std::size_t joint)
        {
            const std::size_t parent = skeleton.joints()[joint].parent;
            return parent == no_joint ? math::quat{} : model[parent].rotation;
        }

        // Blends @p joint's local rotation from the pose towards the one that
        // gives it the model-space rotation @p model_rotation under a parent
        // turned to @p parent_model.
        void set_model_rotation(std::vector<math::trs>& pose,
                                std::size_t joint,
                                const math::quat& parent_model,
                                const math::quat& model_rotation,
                                float weight)
        {
            const math::quat local = math::normalize(math::inverse(parent_model) * model_rotation);
            pose[joint].rotation = weight >= 1.0f ? local : math::slerp(pose[joint].rotation, local, weight);
        }

        // Any unit vector square to @p v.
        math::vec3 perpendicular(const math::vec3& v)
        {
            const math::vec3 axis = std::abs(v.x) < 0.9f ? math::vec3{1.0f, 0.0f, 0.0f} : math::vec3{0.0f, 1.0f, 0.0f};
            return math::normalize(math::cross(v, axis));
        }
    } // namespace

    void model_pose(const skeleton& skeleton, std::span<const math::trs> pose, std::vector<math::trs>& out)
    {
        const std::vector<skeleton_joint>& joints = skeleton.joints();
        const std::size_t count = joints.size();
        out.assign(count, math::trs{});
        std::vector<bool> done(count, false);
        std::vector<std::size_t> path;
        for (std::size_t j = 0; j < count; ++j)
        {
            // Settle the joint's ancestors first, root down.
            path.clear();
            for (std::size_t at = j; at != no_joint && !done[at] && path.size() <= count; at = joints[at].parent)
            {
                path.push_back(at);
            }
            for (auto it = path.rbegin(); it != path.rend(); ++it)
            {
                const std::size_t joint = *it;
                const math::trs& local = joint < pose.size() ? pose[joint] : joints[joint].bind_pose;
                const std::size_t parent = joints[joint].parent;
                out[joint] = parent == no_joint || !done[parent] ? local : compose(out[parent], local);
                done[joint] = true;
            }
        }
    }

    math::quat rotation_between(const math::vec3& from, const math::vec3& to)
    {
        const float from_length = math::length(from);
        const float to_length = math::length(to);
        if (from_length <= epsilon || to_length <= epsilon)
        {
            return math::quat{};
        }
        const math::vec3 a = from / from_length;
        const math::vec3 b = to / to_length;
        const float cosine = math::dot(a, b);
        if (cosine >= 1.0f - epsilon)
        {
            return math::quat{};
        }
        if (cosine <= -1.0f + epsilon)
        {
            const math::vec3 axis = perpendicular(a);
            return math::quat{0.0f, axis.x, axis.y, axis.z};
        }
        const math::vec3 axis = math::cross(a, b);
        return math::normalize(math::quat{1.0f + cosine, axis.x, axis.y, axis.z});
    }

    bool solve_two_bone(const skeleton& skeleton,
                        std::vector<math::trs>& pose,
                        std::size_t tip,
                        const math::vec3& target,
                        const math::vec3* bend,
                        float weight)
    {
        const std::vector<skeleton_joint>& joints = skeleton.joints();
        if (tip >= joints.size() || weight <= 0.0f)
        {
            return false;
        }
        const std::size_t middle = joints[tip].parent;
        const std::size_t root = middle != no_joint ? joints[middle].parent : no_joint;
        if (root == no_joint)
        {
            return false;
        }
        std::vector<math::trs> model;
        model_pose(skeleton, pose, model);
        const math::vec3 a = model[root].translation;
        const math::vec3 b = model[middle].translation;
        const math::vec3 c = model[tip].translation;
        const float upper = math::length(b - a);
        const float lower = math::length(c - b);
        const math::vec3 to_target = target - a;
        const float distance = math::length(to_target);
        if (upper <= epsilon || lower <= epsilon || distance <= epsilon)
        {
            return false;
        }
        const math::vec3 direction = to_target / distance;
        // Out of reach (too far, or too close to fold to) the chain reaches
        // as near as it can along the line to the target.
        const float reach = std::clamp(distance, std::abs(upper - lower) + 1e-4f, upper + lower - 1e-4f);

        // The way the chain bends: square to the line to the target.
        math::vec3 hint = bend != nullptr ? *bend : b - a;
        math::vec3 side = hint - direction * math::dot(hint, direction);
        if (math::length(side) <= epsilon)
        {
            const math::vec3 current = b - a;
            side = current - direction * math::dot(current, direction);
        }
        side = math::length(side) <= epsilon ? perpendicular(direction) : math::normalize(side);

        // Where the middle joint goes, by the law of cosines.
        const float cosine =
            std::clamp((upper * upper + reach * reach - lower * lower) / (2.0f * upper * reach), -1.0f, 1.0f);
        const float sine = std::sqrt(std::max(0.0f, 1.0f - cosine * cosine));
        const math::vec3 middle_target = a + direction * (upper * cosine) + side * (upper * sine);

        const math::quat turn_root = rotation_between(b - a, middle_target - a);
        const math::quat root_rotation = math::normalize(turn_root * model[root].rotation);
        const math::vec3 turned_tip = a + turn_root * (c - a);
        const math::quat turn_middle =
            rotation_between(turned_tip - middle_target, a + direction * reach - middle_target);
        const math::quat middle_rotation = math::normalize(turn_middle * turn_root * model[middle].rotation);

        set_model_rotation(pose, root, parent_rotation(skeleton, model, root), root_rotation, weight);
        set_model_rotation(pose, middle, root_rotation, middle_rotation, weight);
        return true;
    }

    bool solve_look_at(const skeleton& skeleton,
                       std::vector<math::trs>& pose,
                       std::size_t joint,
                       const math::vec3& target,
                       const math::vec3& forward,
                       float max_angle,
                       float weight)
    {
        if (joint >= skeleton.joint_count() || weight <= 0.0f)
        {
            return false;
        }
        std::vector<math::trs> model;
        model_pose(skeleton, pose, model);
        const math::vec3 to_target = target - model[joint].translation;
        if (math::length(to_target) <= epsilon)
        {
            return false;
        }
        const math::quat current = model[joint].rotation;
        math::quat turn = rotation_between(current * forward, to_target);
        const float angle = 2.0f * std::acos(std::clamp(std::abs(turn.w), 0.0f, 1.0f));
        if (angle > max_angle && angle > epsilon)
        {
            turn = math::slerp(math::quat{}, turn, std::max(max_angle, 0.0f) / angle);
        }
        set_model_rotation(
            pose, joint, parent_rotation(skeleton, model, joint), math::normalize(turn * current), weight);
        return true;
    }

    bool solve_fabrik(const skeleton& skeleton,
                      std::vector<math::trs>& pose,
                      std::size_t root,
                      std::size_t tip,
                      const math::vec3& target,
                      int iterations,
                      float tolerance,
                      float weight)
    {
        const std::vector<skeleton_joint>& joints = skeleton.joints();
        if (root >= joints.size() || tip >= joints.size() || root == tip || weight <= 0.0f)
        {
            return false;
        }
        // The chain, root first.
        std::vector<std::size_t> chain;
        for (std::size_t at = tip; at != no_joint && chain.size() <= joints.size(); at = joints[at].parent)
        {
            chain.push_back(at);
            if (at == root)
            {
                break;
            }
        }
        if (chain.empty() || chain.back() != root)
        {
            return false;
        }
        std::reverse(chain.begin(), chain.end());
        const std::size_t count = chain.size();

        std::vector<math::trs> model;
        model_pose(skeleton, pose, model);
        std::vector<math::vec3> points(count);
        std::vector<float> lengths(count - 1);
        float total = 0.0f;
        for (std::size_t i = 0; i < count; ++i)
        {
            points[i] = model[chain[i]].translation;
            if (i > 0)
            {
                lengths[i - 1] = math::length(points[i] - points[i - 1]);
                if (lengths[i - 1] <= epsilon)
                {
                    return false;
                }
                total += lengths[i - 1];
            }
        }

        const math::vec3 origin = points[0];
        if (math::length(target - origin) >= total)
        {
            // Out of reach: straight at the target.
            const math::vec3 direction = math::normalize(target - origin);
            for (std::size_t i = 1; i < count; ++i)
            {
                points[i] = points[i - 1] + direction * lengths[i - 1];
            }
        }
        else
        {
            for (int pass = 0; pass < std::max(iterations, 1); ++pass)
            {
                points[count - 1] = target;
                for (std::size_t i = count - 1; i-- > 0;)
                {
                    points[i] = points[i + 1] + math::normalize(points[i] - points[i + 1]) * lengths[i];
                }
                points[0] = origin;
                for (std::size_t i = 1; i < count; ++i)
                {
                    points[i] = points[i - 1] + math::normalize(points[i] - points[i - 1]) * lengths[i - 1];
                }
                if (math::length(points[count - 1] - target) <= tolerance)
                {
                    break;
                }
            }
        }

        // Turn each joint, root first, so its bone points where the chain
        // now runs; a joint's turn carries everything below it.
        math::quat carried{};
        math::quat parent_model = parent_rotation(skeleton, model, root);
        for (std::size_t i = 0; i + 1 < count; ++i)
        {
            const std::size_t joint = chain[i];
            const math::vec3 bone = carried * (model[chain[i + 1]].translation - model[joint].translation);
            const math::quat turn = rotation_between(bone, points[i + 1] - points[i]);
            const math::quat rotation = math::normalize(turn * carried * model[joint].rotation);
            set_model_rotation(pose, joint, parent_model, rotation, weight);
            carried = math::normalize(rotation * math::inverse(model[joint].rotation));
            parent_model = rotation;
        }
        return true;
    }
} // namespace runtime::animation
