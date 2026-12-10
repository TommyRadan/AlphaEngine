// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>

#include <core/export.hpp>
#include <core/math/math.hpp>

namespace core
{
    struct ALPHA_API transform
    {
        transform();

        // The local position, in doubles, so a node far from the origin
        // keeps its place to well under a millimetre. A float position
        // widens to it implicitly.
        void set_position(const core::math::dvec3& position);
        // Sets the orientation from intrinsic Tait-Bryan euler angles
        // (radians); @ref get_rotation then returns @p rotation as given.
        void set_rotation(const core::math::vec3& rotation);
        void set_quaternion(const core::math::quat& rotation);
        void set_scale(const core::math::vec3& scale);

        core::math::dvec3 get_position() const;
        // The orientation as euler angles (radians): the angles last given
        // to @ref set_rotation, or, after any other orientation change, the
        // ones @c core::math::euler_from_quat derives from the quaternion,
        // computed on the first call after the change rather than on every
        // write, since animation and physics write the quaternion each
        // frame and next to nothing reads the angles back.
        core::math::vec3 get_rotation() const;
        core::math::quat get_quaternion() const;
        core::math::vec3 get_scale() const;

        // The local position, orientation and scale as one pose, and the
        // setter that replaces all three at once (the rotation normalised,
        // as @ref set_quaternion does). Two transforms blend as
        // @c core::math::lerp(a.get_trs(), b.get_trs(), t): position and
        // scale linearly, orientation by shortest-arc slerp. The pose holds
        // its translation as a float (an animation's local pose), so
        // @ref get_trs narrows the position and @ref set_trs widens it.
        core::math::trs get_trs() const;
        void set_trs(const core::math::trs& pose);

        // Sets the orientation to @p rotation bit for bit, skipping the
        // normalisation @ref set_quaternion applies. For restoring a pose
        // read back from @ref get_quaternion (a scene file), where
        // normalising an already unit quaternion again can move its last
        // bit and the restored transform would not match the saved one.
        // @p rotation must already be of unit length.
        void set_quaternion_exact(const core::math::quat& rotation);

        // Orients the transform so its forward (+X) axis points from the
        // current position towards @p target, with @p up as the reference for
        // its up (+Z) axis — the engine convention (core/math/math.hpp). A
        // target on the axis of @p up (looking straight up or down) takes the
        // fallback up of core::math::reference_up; a target at the current
        // position leaves the orientation unchanged. Local space: under a
        // parent, @p target and @p up are read in the parent's frame.
        void look_at(const core::math::dvec3& target, const core::math::vec3& up = core::math::world_up);

        // Basis vectors of the current orientation in the parent's frame
        // (world space for an unparented transform): the local +X, -Y and +Z
        // axes rotated by the quaternion. An identity transform faces +X
        // with +Z up and -Y on its right.
        core::math::vec3 get_forward() const;
        core::math::vec3 get_right() const;
        core::math::vec3 get_up() const;

        // Local transform matrix: translate * rotate * scale, in doubles,
        // with the rotation and scale composed in floats
        // (core::math::compose). A transform knows no parent: the scene
        // graph's nodes compose the world matrix (runtime::node::world_matrix).
        core::math::dmat4 get_transform_matrix() const;

        // A stamp of the local pose, which changes whenever any setter
        // runs. Stamps come from one process-wide counter, so a stamp names
        // one pose on whichever transform holds it (a copied transform
        // carries its stamp along), and a caller may key data derived from
        // the pose on the stamp alone.
        uint64_t get_version() const;

        // The latest stamp any transform in the process has taken: when it
        // has not moved, no local pose anywhere has changed. What a
        // hierarchy that caches world matrices checks before it re-reads
        // the local poses its cache was built from.
        static uint64_t latest_version() noexcept;

    private:
        // Takes a fresh version stamp and marks the local matrix dirty.
        void mark_local_dirty();

        mutable core::math::dmat4 m_transform_matrix;
        mutable bool m_is_transform_matrix_dirty;

        core::math::dvec3 m_position;
        // The euler angles of @ref get_rotation, valid while
        // @ref m_is_rotation_valid is set.
        mutable core::math::vec3 m_rotation;
        mutable bool m_is_rotation_valid;
        core::math::quat m_quaternion;
        core::math::vec3 m_scale;

        // See get_version.
        uint64_t m_version;
    };
} // namespace core
