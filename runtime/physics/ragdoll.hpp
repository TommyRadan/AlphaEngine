// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ragdoll.hpp
 * @brief Ragdolls resolved against a skeleton: the bodies and joints a
 *        ragdoll asset describes, placed on the skeleton's bind pose.
 *
 * A ragdoll asset (assets/ragdoll.hpp has the format) names joints by
 * name and says how each part's shape and constraint sit along its bone;
 * @ref resolve_ragdoll checks it against a skeleton and works out what the
 * physics world builds from it (runtime/physics/physics_world.hpp): every
 * part's body in its joint's frame — the joint's model-space position and
 * rotation in the bind pose, unscaled — its shape and mass there, and the
 * frame of its constraint both in its own body's frame and in its parent
 * part's, so the constraint's rest position is the bind pose. The parts
 * come parents first.
 *
 * Assets are loaded with @ref load_ragdoll and shared by every component
 * that names the same file, as physics materials are
 * (runtime/physics/physics_material.hpp).
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <assets/ragdoll.hpp>
#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <runtime/physics/physics_body.hpp>

namespace runtime::animation
{
    struct skeleton;
} // namespace runtime::animation

namespace runtime::physics
{
    /** @brief A ragdoll asset, shared by the components that name it. Immutable once made. */
    struct ragdoll_asset
    {
        /**
         * @brief The VFS canonical key of the file it was loaded from
         *        (@c core::vfs::canonical_key), or empty for one made in code,
         *        which a scene file cannot name.
         */
        std::string key;
        assets::ragdoll settings;
    };

    /** @brief A ragdoll asset made in code, with no file behind it. */
    inline std::shared_ptr<const ragdoll_asset> make_ragdoll(const assets::ragdoll& settings)
    {
        return std::make_shared<const ragdoll_asset>(ragdoll_asset{{}, settings});
    }

    /**
     * @brief The ragdoll the asset at @p path describes, read through the
     *        process VFS, or @c nullptr, with a warning, when it cannot be
     *        read or is not one.
     *
     * Loads of the same file share one asset while any component holds it;
     * a load after the last one went reads the file again.
     * Main-thread-only.
     */
    ALPHA_API std::shared_ptr<const ragdoll_asset> load_ragdoll(const std::filesystem::path& path);

    /**
     * @brief One part of a @ref ragdoll_definition: a body on one joint of
     *        the skeleton and the constraint that ties it to its parent part.
     *
     * Everything but @ref bind_position and @ref bind_rotation is in the
     * part's **body frame**: the joint's frame without its scale, which is
     * where the body sits. Lengths are in model units, masses in kilograms
     * and angles in radians.
     */
    struct ragdoll_part_definition
    {
        /** @brief The joint's name, as the asset gives it. */
        std::string joint_name;
        /** @brief The joint's index in the skeleton. */
        std::size_t joint{0};
        /** @brief The index in @ref ragdoll_definition::parts of the part the constraint ties this one to; -1 for the
         * root. */
        int parent{-1};

        assets::ragdoll_shape shape{assets::ragdoll_shape::capsule};
        /** @brief A capsule's or a sphere's radius. */
        float radius{0.05f};
        /** @brief Half the length of a capsule's cylinder, between the centres of its caps. */
        float half_height{0.0f};
        /** @brief A box's half extents along its own axes. */
        core::math::vec3 half_extents{0.1f, 0.1f, 0.1f};
        /** @brief Where the shape's centre is in the body frame. */
        core::math::vec3 center{};
        /** @brief How the shape is turned in the body frame: a capsule runs along its +Z, a box along its axes. */
        core::math::quat shape_rotation{};
        /** @brief Mass in kilograms, given or from the shape's volume at the ragdoll's density. */
        float mass{1.0f};

        assets::ragdoll_constraint constraint{assets::ragdoll_constraint::cone};
        /** @brief The constraint's point, first axis and second axis in this part's body frame. */
        core::math::vec3 anchor{};
        core::math::vec3 axis{1.0f, 0.0f, 0.0f};
        core::math::vec3 normal{0.0f, 1.0f, 0.0f};
        /** @brief The same point and axes in the parent part's body frame, as the bind pose places them. */
        core::math::vec3 parent_anchor{};
        core::math::vec3 parent_axis{1.0f, 0.0f, 0.0f};
        core::math::vec3 parent_normal{0.0f, 1.0f, 0.0f};
        /** @brief A cone's largest swing about the frame's second and third axes, 0 to pi. */
        float cone_angle_y{0.0f};
        float cone_angle_z{0.0f};
        /** @brief A cone's twist limits about the frame's first axis, -pi to pi. */
        float twist_min{0.0f};
        float twist_max{0.0f};
        /** @brief A hinge's limits, -pi to 0 and 0 to pi. */
        float limit_min{0.0f};
        float limit_max{0.0f};

        /** @brief The body frame in the skeleton's model space in the bind pose. */
        core::math::vec3 bind_position{};
        core::math::quat bind_rotation{};
    };

    /** @brief A ragdoll asset resolved against one skeleton (see the file comment). */
    struct ragdoll_definition
    {
        /** @brief The parts, every parent ahead of its children; the first is the root. */
        std::vector<ragdoll_part_definition> parts;
        /** @brief The skeleton's joint count: the definition fits only a skeleton of as many joints. */
        std::size_t joint_count{0};
        /** @brief The model's forward and up axes in its model space, of unit length. */
        core::math::vec3 forward{0.0f, 0.0f, 1.0f};
        core::math::vec3 up{0.0f, 1.0f, 0.0f};
        float friction{0.5f};
        float restitution{0.0f};
        float linear_damping{0.05f};
        float angular_damping{0.05f};
        /** @brief Torque, in newton metres, each constraint resists turning with while no motor drives it. */
        float joint_friction{0.0f};

        /** @brief The index of the part on joint @p joint, or -1 when the joint has none. */
        int part_of(std::size_t joint) const noexcept
        {
            for (std::size_t i = 0; i < parts.size(); ++i)
            {
                if (parts[i].joint == joint)
                {
                    return static_cast<int>(i);
                }
            }
            return -1;
        }
    };

    /**
     * @brief Works out the ragdoll @p asset describes on @p skeleton (see
     *        the file comment), or @c std::nullopt, with the reason in
     *        @p error when it is given, when the asset does not fit it: a
     *        part names a joint the skeleton lacks, or a @c to that is no
     *        other joint, a capsule has no bone to lie along, or the parts
     *        are not one tree (none, or more than one, has no ancestor part).
     */
    ALPHA_API std::optional<ragdoll_definition>
    resolve_ragdoll(const assets::ragdoll& asset, const animation::skeleton& skeleton, std::string* error = nullptr);

    /**
     * @brief Every part's drive under @p profile (index-aligned with
     *        @p definition's parts): the profile's own values, then each of
     *        its regions in order over the part on its joint and, with
     *        children, every part on a joint under it in @p skeleton. A
     *        region whose joint the skeleton lacks reaches no part.
     */
    ALPHA_API std::vector<ragdoll_part_drive> resolve_ragdoll_profile(const ragdoll_definition& definition,
                                                                      const animation::skeleton& skeleton,
                                                                      const assets::ragdoll_profile& profile);

    /**
     * @brief What is left, @p elapsed seconds after a hit, of the share
     *        @p drop (0 to 1) it took off a part's strength: all of it at
     *        the hit, none after @p recovery_seconds, easing back in and
     *        out between (a smoothstep), so a struck limb sags at once and
     *        firms up again without a jolt. None for a recovery of 0.
     */
    ALPHA_API float hit_weakness(float drop, float elapsed, float recovery_seconds) noexcept;

    /**
     * @brief How far, across the ground square to @p up, @p center_of_mass
     *        lies outside the ground the feet stand on: the convex hull of
     *        @p feet seen from above (a segment for two, a point for one);
     *        0 inside it, and 0 with no feet.
     */
    ALPHA_API double support_distance(const core::math::dvec3& center_of_mass,
                                      std::span<const core::math::dvec3> feet,
                                      const core::math::vec3& up) noexcept;

    /**
     * @brief Whether a character has lost its balance: its centre of mass
     *        lies more than @p margin outside the ground its feet stand on
     *        (@ref support_distance), or its pelvis's up axis @p pelvis_up
     *        leans more than @p max_tilt radians from @p up.
     */
    ALPHA_API bool balance_lost(const core::math::dvec3& center_of_mass,
                                std::span<const core::math::dvec3> feet,
                                const core::math::vec3& up,
                                const core::math::vec3& pelvis_up,
                                float margin,
                                float max_tilt) noexcept;
} // namespace runtime::physics
