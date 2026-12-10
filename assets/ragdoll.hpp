// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ragdoll.hpp
 * @brief Ragdoll assets: the physics asset of a skeleton, a body per bone
 *        and the joint that ties it to its parent bone's body, as plain
 *        data read from a @c .ragdoll.json file.
 *
 * A ragdoll file is a JSON object naming the skeleton's joints that get a
 * body, each with its shape, its mass and the limits of the joint to the
 * nearest of its ancestors that has a body:
 * @code
 * {
 *     "forward": [1, 0, 0],
 *     "up": [0, 1, 0],
 *     "friction": 0.6,
 *     "angular_damping": 0.4,
 *     "joint_friction": 2.0,
 *     "parts": [
 *         { "joint": "hips", "shape": "box", "half_extents": [0.1, 0.1, 0.16], "mass": 12 },
 *         { "joint": "spine", "radius": 0.14, "to": "head", "mass": 16,
 *           "cone_angle_y": 25, "cone_angle_z": 20, "twist_min": -20, "twist_max": 20 },
 *         { "joint": "lower_leg_l", "radius": 0.06, "mass": 4,
 *           "constraint": "hinge", "axis": [0, 0, 1], "limit_min": 0, "limit_max": 140 }
 *     ]
 * }
 * @endcode
 *
 * Lengths are in the skeleton's model units (metres), masses in kilograms
 * and angles in degrees. Everything about a part is in its joint's own
 * frame as the skeleton's bind pose has it. A part's **bone** runs from its
 * joint to the joint its @c to names, by default the joint's first child:
 * a capsule lies along it, from the joint over @c length (by default the
 * bone's length, caps included), and a box is centred halfway along it,
 * unless @c center places the shape; a sphere sits on the joint. A joint
 * with no child, and no @c to, has its bone go on from the one that ends
 * at it, from its parent joint: in the same direction, over the same
 * length. A part's **constraint** ties its body to the body of the nearest ancestor joint
 * that is a part, at the part's joint: a @c "cone" (the default) swings
 * within @c cone_angle_y about the frame's second axis and @c cone_angle_z
 * about its third and twists between @c twist_min and @c twist_max about
 * its first axis; a @c "hinge" turns about its first axis between
 * @c limit_min (-180 to 0) and @c limit_max (0 to 180). The frame's first
 * axis is @c axis, by default along the bone, and its second @c normal,
 * made perpendicular to @c axis (any perpendicular by default). The bind
 * pose is the joint's rest position: angle 0, no swing, no twist. One part
 * has no ancestor part: the root, whose constraint keys mean nothing.
 *
 * At the top level, @c forward and @c up name the model's forward and up
 * axes in its model space (by default glTF's +Z and +Y), which a ragdoll
 * getting up again reads; @c density (kg/m^3) gives a part with no
 * @c mass its mass from its volume; @c friction, @c restitution and the
 * two dampings are every part's; @c joint_friction is the torque (N m) each
 * joint resists turning with while no motor drives it.
 *
 * A key the format does not list is a warning; a value of the wrong kind or
 * out of range, a part with no @c joint, two parts of one joint or a file
 * with no part an error. The joints the parts name, and that one part is
 * the root, are checked against a skeleton when the ragdoll is resolved
 * (runtime/physics/ragdoll.hpp).
 *
 * **Profiles** say how each part moves while the ragdoll plays one, for
 * physical animation (runtime/components/ragdoll_component.hpp): a
 * profile's @c "mode" (@c "kinematic", following the animation;
 * @c "simulated", limp; @c "powered", its motor driving it towards the
 * animated pose, the default), @c "strength" (0 to 4, what the motor's
 * largest torque is scaled by; 1 by default), @c "damping" (the motor's
 * damping ratio, 0 to 10; 1 by default) and @c "blend" (0 to 1, how much
 * the part's simulated pose shows over its animated one; 1 by default)
 * are every part's, and each of its @c "regions" names a @c "joint" whose
 * part, and with @c "children" (the default) every part under it, takes
 * the region's values in place of the profile's (those it gives; a later
 * region over an earlier):
 * @code
 * "profiles": [
 *     { "name": "upper_body", "mode": "kinematic", "blend": 0,
 *       "regions": [ { "joint": "spine", "mode": "powered", "strength": 0.6, "blend": 1 } ] }
 * ]
 * @endcode
 *
 * **Balance** (@c "balance") says when a character playing a profile
 * falls: its @c "feet" (joint names), the @c "margin" in metres its centre
 * of mass may stray beyond the ground between them (0.15 by default), the
 * @c "max_tilt" in degrees (60 by default) of the up axis of the part on
 * @c "tilt_joint" (by default the root part, the pelvis; the trunk, say,
 * for a character whose pelvis follows its animation) from the world's,
 * and, lying, the @c "rest_speed" below which (0.25 m/s
 * by default) it has lain for @c "rest_seconds" (1 by default) before it
 * gets up over @c "recover_seconds" (0.6 by default; @c "recover": false
 * leaves it lying).
 *
 * The asset database claims the file by its @c .ragdoll.json extension
 * (the @c ragdoll importer, assets/asset_database.hpp), and the cook step
 * checks it with @ref parse_ragdoll and copies it as it is
 * (assets/cook.hpp). Built with the engine's physics only
 * (@c ALPHA_WITH_PHYSICS).
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>

namespace assets
{
    /** @brief The shape of a ragdoll part's body. */
    enum class ragdoll_shape
    {
        /** @brief A capsule along the bone. */
        capsule,
        /** @brief A sphere on the joint. */
        sphere,
        /** @brief A box along the bone. */
        box,
    };

    /** @brief The joint that ties a ragdoll part to its parent part. */
    enum class ragdoll_constraint
    {
        /** @brief Swings within a cone and twists within limits, as a shoulder or a hip does. */
        cone,
        /** @brief Turns about one axis within limits, as a knee or an elbow does. */
        hinge,
    };

    /** @brief One body of a ragdoll, on one joint of the skeleton (see the file comment). */
    struct ragdoll_part
    {
        /** @brief The skeleton joint the body follows. */
        std::string joint;
        /** @brief The joint the bone points to; empty for the joint's first child. */
        std::string to;

        ragdoll_shape shape{ragdoll_shape::capsule};
        /** @brief A capsule's or a sphere's radius. */
        float radius{0.05f};
        /** @brief A capsule's length, caps included; none for the bone's length. */
        std::optional<float> length;
        /** @brief A box's half extents along the joint frame's axes. */
        core::math::vec3 half_extents{0.1f, 0.1f, 0.1f};
        /** @brief The shape's centre in the joint's frame; none for the default placement. */
        std::optional<core::math::vec3> center;
        /** @brief Mass in kilograms; 0 derives it from the shape's volume at the ragdoll's density. */
        float mass{0.0f};

        ragdoll_constraint constraint{ragdoll_constraint::cone};
        /** @brief The constraint's first axis (the twist or hinge axis); none for along the bone. */
        std::optional<core::math::vec3> axis;
        /** @brief Its second axis, made perpendicular to the first; none for any perpendicular. */
        std::optional<core::math::vec3> normal;
        /** @brief A cone's largest swing about the frame's second axis, 0 to 180 degrees. */
        float cone_angle_y{45.0f};
        /** @brief A cone's largest swing about the frame's third axis, 0 to 180 degrees. */
        float cone_angle_z{45.0f};
        /** @brief A cone's twist limits about its first axis, -180 to 180 degrees. */
        float twist_min{-45.0f};
        float twist_max{45.0f};
        /** @brief A hinge's limits, from -180 to 0 and from 0 to 180 degrees: the bind pose lies within them. */
        float limit_min{-90.0f};
        float limit_max{90.0f};

        bool operator==(const ragdoll_part&) const = default;
    };

    /** @brief How a part moves under a profile (see the file comment). */
    enum class ragdoll_drive_mode
    {
        kinematic,
        simulated,
        powered,
    };

    /** @brief One part's mode, motor and blend under a profile (see the file comment). */
    struct ragdoll_drive
    {
        ragdoll_drive_mode mode{ragdoll_drive_mode::powered};
        float strength{1.0f};
        float damping{1.0f};
        float blend{1.0f};

        bool operator==(const ragdoll_drive&) const = default;
    };

    /** @brief A part of the skeleton a profile drives otherwise: a joint's part and, with children, those under it. */
    struct ragdoll_region
    {
        std::string joint;
        bool include_children{true};
        ragdoll_drive drive;

        bool operator==(const ragdoll_region&) const = default;
    };

    /** @brief A named way of driving every part (see the file comment). */
    struct ragdoll_profile
    {
        std::string name;
        ragdoll_drive drive;
        std::vector<ragdoll_region> regions;

        bool operator==(const ragdoll_profile&) const = default;
    };

    /** @brief When a character playing a profile falls and gets up (see the file comment). */
    struct ragdoll_balance
    {
        std::vector<std::string> feet;
        /** @brief The joint whose part's tilt is tested; empty for the root part. */
        std::string tilt_joint;
        float margin{0.15f};
        /** @brief Degrees. */
        float max_tilt{60.0f};
        float rest_speed{0.25f};
        float rest_seconds{1.0f};
        float recover_seconds{0.6f};
        bool recover{true};

        /** @brief Whether the ragdoll keeps its balance at all: it names feet. */
        bool enabled() const noexcept
        {
            return !feet.empty();
        }

        bool operator==(const ragdoll_balance&) const = default;
    };

    /** @brief A ragdoll: its parts and what they share (see the file comment). */
    struct ragdoll
    {
        std::vector<ragdoll_part> parts;
        std::vector<ragdoll_profile> profiles;
        ragdoll_balance balance;
        /** @brief The model's forward axis in its model space. */
        core::math::vec3 forward{0.0f, 0.0f, 1.0f};
        /** @brief The model's up axis in its model space. */
        core::math::vec3 up{0.0f, 1.0f, 0.0f};
        /** @brief kg/m^3, for the parts that give no mass. */
        float density{1000.0f};
        float friction{0.5f};
        float restitution{0.0f};
        /** @brief Fraction of linear velocity each part loses per second. */
        float linear_damping{0.05f};
        /** @brief Fraction of angular velocity each part loses per second. */
        float angular_damping{0.05f};
        /** @brief Torque, in newton metres, each joint resists turning with while no motor drives it. */
        float joint_friction{0.0f};

        bool operator==(const ragdoll&) const = default;
    };

    /** @brief The name a ragdoll file gives @p shape (@c "capsule", ...). */
    ALPHA_API std::string_view ragdoll_shape_name(ragdoll_shape shape) noexcept;

    /** @brief The profile named @p name in @p asset, or null. */
    ALPHA_API const ragdoll_profile* find_ragdoll_profile(const ragdoll& asset, std::string_view name) noexcept;

    /** @brief The name a ragdoll file gives @p constraint (@c "cone", ...). */
    ALPHA_API std::string_view ragdoll_constraint_name(ragdoll_constraint constraint) noexcept;

    /**
     * @brief The ragdoll the text of a ragdoll file describes (see the file
     *        comment), or @c std::nullopt, with the reason in @p error when
     *        it is given, for text that is not one.
     * @param label Names the file in the warnings about unknown keys.
     */
    ALPHA_API std::optional<ragdoll>
    parse_ragdoll(std::string_view text, std::string_view label = {}, std::string* error = nullptr);
} // namespace assets
