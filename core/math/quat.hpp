// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cmath>

#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>

namespace core::math
{
    /** @brief Float quaternion. Components are exposed in @c (w, x, y, z) order. */
    struct quat
    {
        float w{1.0f};
        float x{0.0f};
        float y{0.0f};
        float z{0.0f};

        constexpr quat() noexcept = default;
        constexpr quat(float in_w, float in_x, float in_y, float in_z) noexcept : w{in_w}, x{in_x}, y{in_y}, z{in_z} {}
    };

    inline quat normalize(const quat& q) noexcept;
    inline quat inverse(const quat& q) noexcept;

    /** @brief Hamilton product: composes two rotations (@p a applied after @p b). */
    inline quat operator*(const quat& a, const quat& b) noexcept;
    /** @brief Rotates @p v by the rotation @p q. */
    inline vec3 operator*(const quat& q, const vec3& v) noexcept;

    /**
     * @name Component-wise arithmetic
     * Treat the quaternion as a 4-vector, as blending and spline code does
     * (a weighted sum of rotations, a Hermite tangent). The result is in
     * general not a unit quaternion; @ref normalize it before using it as a
     * rotation.
     * @{
     */
    inline quat operator+(const quat& a, const quat& b) noexcept;
    inline quat operator-(const quat& a, const quat& b) noexcept;
    inline quat operator-(const quat& q) noexcept;
    inline quat operator*(const quat& q, float s) noexcept;
    inline quat operator*(float s, const quat& q) noexcept;
    /** @} */

    /** @brief Four-component dot product; the cosine of half the angle between two unit rotations. */
    inline float dot(const quat& a, const quat& b) noexcept;

    /**
     * @brief Normalised linear interpolation from @p a (t = 0) to @p b (t = 1).
     *
     * Takes the shortest path: when the inputs lie in opposite hemispheres
     * (negative dot) @p b is negated first, since @c q and @c -q name the
     * same rotation. Cheaper than @ref slerp and commutative under blending,
     * but its angular speed is not constant across @p t.
     */
    inline quat nlerp(const quat& a, const quat& b, float t) noexcept;

    /**
     * @brief Spherical linear interpolation from @p a (t = 0) to @p b (t = 1)
     *        at constant angular speed, along the shortest arc.
     *
     * @p b is negated when the inputs lie in opposite hemispheres so the
     * rotation never goes the long way round. When the two are (nearly)
     * parallel the arc is too short for the @c sin divisor to be stable,
     * and the result falls back to @ref nlerp, which is indistinguishable
     * there. Both inputs should be unit quaternions; the result is one.
     */
    inline quat slerp(const quat& a, const quat& b, float t) noexcept;

    /** @brief Builds a quaternion from intrinsic Tait-Bryan euler angles (radians). */
    inline quat quat_from_euler(const vec3& euler_radians) noexcept;
    /** @brief Extracts intrinsic Tait-Bryan euler angles (radians) from @p q. */
    inline vec3 euler_from_quat(const quat& q) noexcept;
    /**
     * @brief Orientation that maps the local X, Y and Z axes onto @p x_axis,
     *        @p y_axis and @p z_axis, which must form a right-handed
     *        orthonormal basis.
     */
    inline quat quat_from_basis(const vec3& x_axis, const vec3& y_axis, const vec3& z_axis) noexcept;
    /**
     * @brief Orientation whose forward (+X) axis points along @p direction
     *        and whose up (+Z) axis lies in the plane of @p direction and
     *        @p up, in the engine's world convention (see math.hpp).
     *
     * @p direction must be non-zero and not parallel to @p up; callers
     * that cannot guarantee that pass their up through @ref reference_up
     * first. Neither argument needs to be unit length.
     */
    inline quat quat_look_at(const vec3& direction, const vec3& up) noexcept;
    /** @brief Rotation matrix equivalent to @p q. */
    inline mat4 to_mat4(const quat& q) noexcept;
} // namespace core::math

#include <core/math/detail/glm.hpp>

namespace core::math
{
    namespace detail
    {
        inline glm::quat to_glm(const quat& q) noexcept
        {
            return glm::quat{q.w, q.x, q.y, q.z};
        }
        inline quat from_glm(const glm::quat& q) noexcept
        {
            return quat{q.w, q.x, q.y, q.z};
        }
    } // namespace detail

    inline quat normalize(const quat& q) noexcept
    {
        return detail::from_glm(glm::normalize(detail::to_glm(q)));
    }

    inline quat inverse(const quat& q) noexcept
    {
        return detail::from_glm(glm::inverse(detail::to_glm(q)));
    }

    inline quat operator*(const quat& a, const quat& b) noexcept
    {
        return detail::from_glm(detail::to_glm(a) * detail::to_glm(b));
    }

    inline vec3 operator*(const quat& q, const vec3& v) noexcept
    {
        glm::vec3 result = detail::to_glm(q) * glm::vec3{v.x, v.y, v.z};
        return vec3{result.x, result.y, result.z};
    }

    inline quat operator+(const quat& a, const quat& b) noexcept
    {
        return quat{a.w + b.w, a.x + b.x, a.y + b.y, a.z + b.z};
    }

    inline quat operator-(const quat& a, const quat& b) noexcept
    {
        return quat{a.w - b.w, a.x - b.x, a.y - b.y, a.z - b.z};
    }

    inline quat operator-(const quat& q) noexcept
    {
        return quat{-q.w, -q.x, -q.y, -q.z};
    }

    inline quat operator*(const quat& q, float s) noexcept
    {
        return quat{q.w * s, q.x * s, q.y * s, q.z * s};
    }

    inline quat operator*(float s, const quat& q) noexcept
    {
        return q * s;
    }

    inline float dot(const quat& a, const quat& b) noexcept
    {
        return glm::dot(detail::to_glm(a), detail::to_glm(b));
    }

    inline quat nlerp(const quat& a, const quat& b, float t) noexcept
    {
        // q and -q are the same rotation; pick the representative of b in
        // a's hemisphere so the blend takes the short way round.
        const quat target = dot(a, b) < 0.0f ? -b : b;
        const quat blended = a * (1.0f - t) + target * t;
        // Antipodal unit inputs cannot occur after the flip, so the blend
        // only degenerates for non-unit (zero) inputs; keep a zero as the
        // identity rather than dividing by it.
        if (dot(blended, blended) <= 0.0f)
        {
            return quat{};
        }
        return normalize(blended);
    }

    inline quat slerp(const quat& a, const quat& b, float t) noexcept
    {
        // Above this cosine (about 1.8 degrees apart) sin(theta) is small
        // enough that the slerp weights lose precision, while nlerp differs
        // from the true arc by far less than a float can resolve.
        constexpr float nearly_parallel = 0.9995f;

        float cosine = dot(a, b);
        quat target = b;
        if (cosine < 0.0f)
        {
            target = -b;
            cosine = -cosine;
        }
        if (cosine > nearly_parallel)
        {
            return nlerp(a, target, t);
        }

        const float theta = std::acos(cosine);
        const float sine = std::sin(theta);
        const float weight_a = std::sin((1.0f - t) * theta) / sine;
        const float weight_b = std::sin(t * theta) / sine;
        return normalize(a * weight_a + target * weight_b);
    }

    inline quat quat_from_euler(const vec3& euler_radians) noexcept
    {
        return detail::from_glm(glm::quat{glm::vec3{euler_radians.x, euler_radians.y, euler_radians.z}});
    }

    inline vec3 euler_from_quat(const quat& q) noexcept
    {
        glm::vec3 result = glm::eulerAngles(detail::to_glm(q));
        return vec3{result.x, result.y, result.z};
    }

    inline quat quat_from_basis(const vec3& x_axis, const vec3& y_axis, const vec3& z_axis) noexcept
    {
        // glm::mat3's column constructor: each axis is where the matching
        // local axis lands, which is exactly the rotation matrix wanted.
        const glm::mat3 basis{glm::vec3{x_axis.x, x_axis.y, x_axis.z},
                              glm::vec3{y_axis.x, y_axis.y, y_axis.z},
                              glm::vec3{z_axis.x, z_axis.y, z_axis.z}};
        return detail::from_glm(glm::normalize(glm::quat_cast(basis)));
    }

    inline quat quat_look_at(const vec3& direction, const vec3& up) noexcept
    {
        // Engine frame (see math.hpp): forward is +X, up is +Z, and the
        // right-hand side is forward x up (= -Y at identity). The local +Y
        // axis therefore maps onto the left, i.e. minus the right vector.
        const glm::vec3 forward = glm::normalize(glm::vec3{direction.x, direction.y, direction.z});
        const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3{up.x, up.y, up.z}));
        const glm::vec3 true_up = glm::cross(right, forward);
        return quat_from_basis(vec3{forward.x, forward.y, forward.z},
                               vec3{-right.x, -right.y, -right.z},
                               vec3{true_up.x, true_up.y, true_up.z});
    }

    inline mat4 to_mat4(const quat& q) noexcept
    {
        glm::mat4 result = glm::mat4_cast(detail::to_glm(q));
        mat4 out;
        const float* p = glm::value_ptr(result);
        for (int i = 0; i < 16; ++i)
        {
            out.m[i] = p[i];
        }
        return out;
    }
} // namespace core::math
