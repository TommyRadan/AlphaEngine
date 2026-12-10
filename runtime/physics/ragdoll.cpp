// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "physics"

#include <runtime/physics/ragdoll.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <utility>

#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/animation/skeleton.hpp>

namespace runtime::physics
{
    namespace
    {
        namespace math = core::math;
        using animation::no_joint;

        constexpr float k_degenerate = 1.0e-6f;

        // The assets loaded from files, by canonical key, while held.
        std::unordered_map<std::string, std::weak_ptr<const ragdoll_asset>>& loaded_ragdolls()
        {
            static std::unordered_map<std::string, std::weak_ptr<const ragdoll_asset>> loaded;
            return loaded;
        }

        bool fail(std::string* error, std::string message)
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
            return false;
        }

        float radians(float degrees, float low, float high)
        {
            return std::clamp(degrees * (math::pi / 180.0f), low, high);
        }

        math::vec3 unit_or(const math::vec3& v, const math::vec3& fallback)
        {
            const float length = math::length(v);
            return length > k_degenerate ? v / length : fallback;
        }

        // The shortest rotation taking the unit vector @p from to the unit vector @p to.
        math::quat rotation_between(const math::vec3& from, const math::vec3& to)
        {
            const float cosine = math::dot(from, to);
            if (cosine < -1.0f + 1.0e-6f)
            {
                // Opposite: half a turn about any axis perpendicular to both.
                const math::vec3 other =
                    std::fabs(from.x) < 0.9f ? math::vec3{1.0f, 0.0f, 0.0f} : math::vec3{0.0f, 1.0f, 0.0f};
                const math::vec3 axis = math::normalize(math::cross(from, other));
                return math::quat{0.0f, axis.x, axis.y, axis.z};
            }
            const math::vec3 axis = math::cross(from, to);
            return math::normalize(math::quat{1.0f + cosine, axis.x, axis.y, axis.z});
        }

        // @p normal made a unit vector perpendicular to the unit @p axis; any
        // perpendicular when it is missing or along the axis.
        math::vec3 perpendicular(const math::vec3& axis, const std::optional<math::vec3>& normal)
        {
            math::vec3 y = normal.has_value() ? *normal - axis * math::dot(*normal, axis) : math::vec3{};
            if (math::length(y) < 1.0e-4f)
            {
                const math::vec3 other =
                    std::fabs(axis.x) < 0.9f ? math::vec3{1.0f, 0.0f, 0.0f} : math::vec3{0.0f, 1.0f, 0.0f};
                y = other - axis * math::dot(other, axis);
            }
            return math::normalize(y);
        }

        float volume_of(const ragdoll_part_definition& part)
        {
            switch (part.shape)
            {
            case assets::ragdoll_shape::capsule:
                return math::pi * part.radius * part.radius * (2.0f * part.half_height) +
                       4.0f / 3.0f * math::pi * part.radius * part.radius * part.radius;
            case assets::ragdoll_shape::sphere:
                return 4.0f / 3.0f * math::pi * part.radius * part.radius * part.radius;
            case assets::ragdoll_shape::box:
                return 8.0f * part.half_extents.x * part.half_extents.y * part.half_extents.z;
            }
            return 0.0f;
        }
    } // namespace

    std::shared_ptr<const ragdoll_asset> load_ragdoll(const std::filesystem::path& path)
    {
        const core::vfs& files = core::default_vfs();
        std::string key = files.canonical_key(path);
        auto& loaded = loaded_ragdolls();
        if (const auto it = loaded.find(key); it != loaded.end())
        {
            if (std::shared_ptr<const ragdoll_asset> held = it->second.lock())
            {
                return held;
            }
        }
        const std::string label = path.generic_string();
        std::string text;
        std::string error;
        if (!files.read_text_file(path, text, &error))
        {
            LOG_WRN("Physics: cannot read the ragdoll %s: %s", label.c_str(), error.c_str());
            return nullptr;
        }
        const std::optional<assets::ragdoll> settings = assets::parse_ragdoll(text, label, &error);
        if (!settings.has_value())
        {
            LOG_WRN("Physics: %s is not a ragdoll: %s", label.c_str(), error.c_str());
            return nullptr;
        }
        // Drop the entries whose assets have all gone, so the map holds no
        // more than the files loaded at once.
        std::erase_if(loaded, [](const auto& entry) { return entry.second.expired(); });
        auto made = std::make_shared<const ragdoll_asset>(ragdoll_asset{key, *settings});
        loaded[std::move(key)] = made;
        return made;
    }

    std::optional<ragdoll_definition>
    resolve_ragdoll(const assets::ragdoll& asset, const animation::skeleton& skeleton, std::string* error)
    {
        const std::vector<animation::skeleton_joint>& joints = skeleton.joints();
        std::vector<math::mat4> model;
        skeleton.model_matrices(skeleton.bind_pose(), model);
        std::vector<math::trs> frames(model.size());
        for (std::size_t j = 0; j < model.size(); ++j)
        {
            frames[j] = math::to_trs(model[j]);
        }

        // Each joint's first child in the skeleton's order, and how many
        // ancestors it has (bounded, should the hierarchy be broken).
        std::vector<std::size_t> first_child(joints.size(), no_joint);
        std::vector<std::size_t> depth(joints.size(), 0);
        for (std::size_t j = 0; j < joints.size(); ++j)
        {
            const std::size_t parent = joints[j].parent;
            if (parent < joints.size() && first_child[parent] == no_joint)
            {
                first_child[parent] = j;
            }
            for (std::size_t up = parent; up < joints.size() && depth[j] < joints.size(); up = joints[up].parent)
            {
                ++depth[j];
            }
        }

        struct ordered
        {
            const assets::ragdoll_part* source;
            std::size_t joint;
        };
        std::vector<ordered> order;
        order.reserve(asset.parts.size());
        for (const assets::ragdoll_part& part : asset.parts)
        {
            const std::size_t joint = skeleton.find_joint(part.joint);
            if (joint == no_joint)
            {
                fail(error, "part '" + part.joint + "': the skeleton has no joint of that name");
                return std::nullopt;
            }
            if (std::any_of(order.begin(), order.end(), [joint](const ordered& other) { return other.joint == joint; }))
            {
                fail(error, "two parts name the joint '" + part.joint + "'");
                return std::nullopt;
            }
            order.push_back(ordered{&part, joint});
        }
        if (order.empty())
        {
            fail(error, "the ragdoll has no part");
            return std::nullopt;
        }
        // Parents first: an ancestor has fewer ancestors than its descendants.
        std::stable_sort(order.begin(),
                         order.end(),
                         [&depth](const ordered& a, const ordered& b) { return depth[a.joint] < depth[b.joint]; });

        ragdoll_definition definition;
        definition.joint_count = joints.size();
        definition.forward = math::normalize(asset.forward);
        definition.up = math::normalize(asset.up);
        definition.friction = asset.friction;
        definition.restitution = asset.restitution;
        definition.linear_damping = asset.linear_damping;
        definition.angular_damping = asset.angular_damping;
        definition.joint_friction = asset.joint_friction;
        std::vector<int> part_on_joint(joints.size(), -1);

        for (const ordered& entry : order)
        {
            const assets::ragdoll_part& source = *entry.source;
            const std::string where = "part '" + source.joint + "': ";
            const std::size_t joint = entry.joint;
            const math::vec3& position = frames[joint].translation;
            const math::quat& rotation = frames[joint].rotation;
            const math::quat to_body = math::inverse(rotation);

            ragdoll_part_definition part;
            part.joint_name = source.joint;
            part.joint = joint;
            part.bind_position = position;
            part.bind_rotation = rotation;
            for (std::size_t up = joints[joint].parent; up < joints.size(); up = joints[up].parent)
            {
                if (part_on_joint[up] >= 0)
                {
                    part.parent = part_on_joint[up];
                    break;
                }
            }
            if (part.parent < 0 && !definition.parts.empty())
            {
                fail(error,
                     where + "neither it nor '" + definition.parts.front().joint_name +
                         "' has an ancestor that is a part: a ragdoll is one tree");
                return std::nullopt;
            }

            // The bone, in the body frame: to the joint `to` names or the
            // first child, else on from the bone that ends at the joint.
            std::size_t to = first_child[joint];
            if (!source.to.empty())
            {
                to = skeleton.find_joint(source.to);
                if (to == no_joint || to == joint)
                {
                    fail(error, where + "'to' names '" + source.to + "', no other joint of the skeleton");
                    return std::nullopt;
                }
            }
            math::vec3 bone{};
            if (to != no_joint)
            {
                bone = frames[to].translation - position;
            }
            else if (const std::size_t parent = joints[joint].parent; parent < joints.size())
            {
                bone = position - frames[parent].translation;
            }
            bone = to_body * bone;
            const float bone_length = math::length(bone);
            const bool has_bone = bone_length > k_degenerate;
            const math::vec3 direction = has_bone ? bone / bone_length : math::vec3{};

            part.shape = source.shape;
            part.radius = source.radius;
            part.half_extents = source.half_extents;
            switch (source.shape)
            {
            case assets::ragdoll_shape::capsule:
            {
                if (!has_bone)
                {
                    fail(error, where + "a capsule needs a bone to lie along, and the joint has none");
                    return std::nullopt;
                }
                const float length = source.length.value_or(bone_length);
                part.half_height = std::max(length * 0.5f - source.radius, 0.0f);
                part.center = source.center.value_or(direction * (length * 0.5f));
                part.shape_rotation = rotation_between(math::vec3{0.0f, 0.0f, 1.0f}, direction);
                break;
            }
            case assets::ragdoll_shape::sphere:
                part.center = source.center.value_or(math::vec3{});
                break;
            case assets::ragdoll_shape::box:
                part.center = source.center.value_or(direction * (bone_length * 0.5f));
                break;
            }
            part.mass = source.mass > 0.0f ? source.mass : volume_of(part) * asset.density;

            part.constraint = source.constraint;
            part.axis = unit_or(source.axis.value_or(direction), math::vec3{1.0f, 0.0f, 0.0f});
            part.normal = perpendicular(part.axis, source.normal);
            part.cone_angle_y = radians(source.cone_angle_y, 0.0f, math::pi);
            part.cone_angle_z = radians(source.cone_angle_z, 0.0f, math::pi);
            part.twist_min = radians(source.twist_min, -math::pi, math::pi);
            part.twist_max = radians(source.twist_max, part.twist_min, math::pi);
            part.limit_min = radians(source.limit_min, -math::pi, 0.0f);
            part.limit_max = radians(source.limit_max, 0.0f, math::pi);
            if (part.parent >= 0)
            {
                const ragdoll_part_definition& parent = definition.parts[static_cast<std::size_t>(part.parent)];
                const math::quat to_parent = math::inverse(parent.bind_rotation);
                part.parent_anchor = to_parent * (position - parent.bind_position);
                part.parent_axis = math::normalize(to_parent * (rotation * part.axis));
                part.parent_normal = math::normalize(to_parent * (rotation * part.normal));
            }

            part_on_joint[joint] = static_cast<int>(definition.parts.size());
            definition.parts.push_back(std::move(part));
        }
        return definition;
    }

    namespace
    {
        ragdoll_mode mode_of(assets::ragdoll_drive_mode mode) noexcept
        {
            switch (mode)
            {
            case assets::ragdoll_drive_mode::kinematic:
                return ragdoll_mode::kinematic;
            case assets::ragdoll_drive_mode::simulated:
                return ragdoll_mode::simulated;
            case assets::ragdoll_drive_mode::powered:
                break;
            }
            return ragdoll_mode::powered;
        }

        ragdoll_part_drive drive_of(const assets::ragdoll_drive& drive) noexcept
        {
            return ragdoll_part_drive{mode_of(drive.mode), drive.strength, drive.damping, drive.blend};
        }

        // Whether joint @p joint is @p ancestor or lies under it.
        bool under(const animation::skeleton& skeleton, std::size_t joint, std::size_t ancestor) noexcept
        {
            const std::vector<animation::skeleton_joint>& joints = skeleton.joints();
            for (std::size_t at = joint, depth = 0; at < joints.size() && depth <= joints.size();
                 at = joints[at].parent, ++depth)
            {
                if (at == ancestor)
                {
                    return true;
                }
            }
            return false;
        }

        struct ground_point
        {
            double x{0.0};
            double y{0.0};
        };

        double cross(const ground_point& o, const ground_point& a, const ground_point& b) noexcept
        {
            return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
        }

        double distance_to_segment(const ground_point& p, const ground_point& a, const ground_point& b) noexcept
        {
            const double dx = b.x - a.x;
            const double dy = b.y - a.y;
            const double length_squared = dx * dx + dy * dy;
            double t = length_squared > 0.0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / length_squared : 0.0;
            t = std::clamp(t, 0.0, 1.0);
            const double ex = a.x + dx * t - p.x;
            const double ey = a.y + dy * t - p.y;
            return std::sqrt(ex * ex + ey * ey);
        }
    } // namespace

    std::vector<ragdoll_part_drive> resolve_ragdoll_profile(const ragdoll_definition& definition,
                                                            const animation::skeleton& skeleton,
                                                            const assets::ragdoll_profile& profile)
    {
        std::vector<ragdoll_part_drive> drives(definition.parts.size(), drive_of(profile.drive));
        for (const assets::ragdoll_region& region : profile.regions)
        {
            const std::size_t joint = skeleton.find_joint(region.joint);
            if (joint == no_joint)
            {
                continue;
            }
            for (std::size_t i = 0; i < definition.parts.size(); ++i)
            {
                const std::size_t part_joint = definition.parts[i].joint;
                if (part_joint == joint || (region.include_children && under(skeleton, part_joint, joint)))
                {
                    drives[i] = drive_of(region.drive);
                }
            }
        }
        return drives;
    }

    float hit_weakness(float drop, float elapsed, float recovery_seconds) noexcept
    {
        const float share = std::clamp(drop, 0.0f, 1.0f);
        if (!(recovery_seconds > 0.0f) || elapsed >= recovery_seconds)
        {
            return 0.0f;
        }
        const float t = std::clamp(elapsed / recovery_seconds, 0.0f, 1.0f);
        return share * (1.0f - t * t * (3.0f - 2.0f * t));
    }

    double support_distance(const math::dvec3& center_of_mass,
                            std::span<const math::dvec3> feet,
                            const math::vec3& up) noexcept
    {
        if (feet.empty())
        {
            return 0.0;
        }
        // Two axes across the ground.
        const math::vec3 normal = math::length(up) > k_degenerate ? math::normalize(up) : math::vec3{0.0f, 0.0f, 1.0f};
        const math::vec3 other =
            std::abs(normal.x) < 0.9f ? math::vec3{1.0f, 0.0f, 0.0f} : math::vec3{0.0f, 1.0f, 0.0f};
        const math::vec3 first = math::normalize(math::cross(normal, other));
        const math::vec3 second = math::cross(normal, first);
        const auto flat = [&first, &second](const math::dvec3& p)
        {
            return ground_point{p.x * first.x + p.y * first.y + p.z * first.z,
                                p.x * second.x + p.y * second.y + p.z * second.z};
        };

        // The feet's convex hull, counter-clockwise (Andrew's monotone chain).
        std::vector<ground_point> points;
        points.reserve(feet.size());
        for (const math::dvec3& foot : feet)
        {
            points.push_back(flat(foot));
        }
        std::sort(points.begin(),
                  points.end(),
                  [](const ground_point& a, const ground_point& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
        std::vector<ground_point> hull(2 * points.size());
        std::size_t k = 0;
        for (const ground_point& p : points)
        {
            while (k >= 2 && cross(hull[k - 2], hull[k - 1], p) <= 0.0)
            {
                --k;
            }
            hull[k++] = p;
        }
        for (std::size_t i = points.size() - 1, lower = k + 1; i-- > 0;)
        {
            while (k >= lower && cross(hull[k - 2], hull[k - 1], points[i]) <= 0.0)
            {
                --k;
            }
            hull[k++] = points[i];
        }
        hull.resize(k > 1 ? k - 1 : k);

        const ground_point c = flat(center_of_mass);
        if (hull.size() == 1)
        {
            return distance_to_segment(c, hull[0], hull[0]);
        }
        bool inside = hull.size() >= 3;
        double nearest = distance_to_segment(c, hull.back(), hull.front());
        for (std::size_t i = 0; i < hull.size(); ++i)
        {
            const ground_point& a = hull[i];
            const ground_point& b = hull[(i + 1) % hull.size()];
            inside = inside && cross(a, b, c) >= 0.0;
            nearest = std::min(nearest, distance_to_segment(c, a, b));
        }
        return inside ? 0.0 : nearest;
    }

    bool balance_lost(const math::dvec3& center_of_mass,
                      std::span<const math::dvec3> feet,
                      const math::vec3& up,
                      const math::vec3& pelvis_up,
                      float margin,
                      float max_tilt) noexcept
    {
        if (support_distance(center_of_mass, feet, up) > static_cast<double>(margin))
        {
            return true;
        }
        const float lengths = math::length(up) * math::length(pelvis_up);
        if (!(lengths > k_degenerate))
        {
            return false;
        }
        const float cosine = std::clamp(math::dot(up, pelvis_up) / lengths, -1.0f, 1.0f);
        return std::acos(cosine) > max_tilt;
    }
} // namespace runtime::physics
