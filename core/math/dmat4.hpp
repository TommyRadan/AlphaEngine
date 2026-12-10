// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file dmat4.hpp
 * @brief A 4x4 matrix of doubles, for world-space transforms.
 *
 * A node's world matrix is a @ref dmat4, composed in doubles from its
 * ancestors' (@c runtime::node::world_matrix), so a node far from the origin
 * keeps its position to the double's step. What reaches the GPU is a float
 * matrix relative to an origin near the camera (@ref relative_to), whose
 * translation is a small offset and so as precise as a float allows.
 *
 * It narrows to a @c mat4 implicitly, so code written against float
 * world matrices keeps compiling and behaves as it did, with the float's
 * error far from the origin, and widens from one explicitly
 * (@c dmat4{m}, exact), so a choice between a world matrix and a float
 * matrix (@c parent ? @c parent->world_matrix() : @c mat4{1.0f}) is a
 * float matrix. A product of a @ref dmat4 and a @c mat4 is taken in
 * doubles.
 */

#pragma once

#include <core/math/dvec3.hpp>
#include <core/math/mat4.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec4.hpp>

namespace core::math
{
    /** @brief 4x4 double matrix (column-major). Layout-compatible with @c glm::dmat4. */
    struct dmat4
    {
        // Column-major storage: m[col * 4 + row].
        double m[16]{1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0};

        constexpr dmat4() noexcept = default;
        constexpr explicit dmat4(double diagonal) noexcept
            : m{diagonal, 0.0, 0.0, 0.0, 0.0, diagonal, 0.0, 0.0, 0.0, 0.0, diagonal, 0.0, 0.0, 0.0, 0.0, diagonal}
        {
        }

        /** @brief Widens a float matrix; exact, and explicit (see the file comment). */
        constexpr explicit dmat4(const mat4& source) noexcept
        {
            for (int i = 0; i < 16; ++i)
            {
                m[i] = source.m[i];
            }
        }

        /**
         * @brief Narrows to a float matrix, rounding each element to the
         *        nearest float; implicit (see the file comment).
         */
        constexpr operator mat4() const noexcept
        {
            mat4 out;
            for (int i = 0; i < 16; ++i)
            {
                out.m[i] = static_cast<float>(m[i]);
            }
            return out;
        }

        const double* data() const noexcept
        {
            return m;
        }
        double* data() noexcept
        {
            return m;
        }
    };

    inline dmat4 operator*(const dmat4& a, const dmat4& b) noexcept;
    inline dmat4 operator*(const dmat4& a, const mat4& b) noexcept;
    inline dmat4 operator*(const mat4& a, const dmat4& b) noexcept;
    /** @brief @p m times @p v, taken in doubles and narrowed. */
    inline vec4 operator*(const dmat4& m, const vec4& v) noexcept;
    inline bool operator==(const dmat4& a, const dmat4& b) noexcept;
    inline bool operator!=(const dmat4& a, const dmat4& b) noexcept;
    inline dmat4& operator*=(dmat4& a, const dmat4& b) noexcept;

    inline dmat4 translate(const dvec3& v) noexcept;
    inline dmat4 translate(const dmat4& m, const dvec3& v) noexcept;
    inline dmat4 inverse(const dmat4& m) noexcept;

    /**
     * @brief translate(@p translation) * rotate(@p rotation) * scale(@p scale),
     *        with the rotation and scale composed in floats, as a float local
     *        matrix composes them, and the translation kept in doubles.
     */
    inline dmat4 compose(const dvec3& translation, const quat& rotation, const vec3& scale) noexcept;

    /** @brief The translation column of @p m. */
    inline dvec3 get_translation(const dmat4& m) noexcept;

    /** @brief @p m applied to the point @p p (w = 1), in doubles. */
    inline dvec3 transform_point(const dmat4& m, const dvec3& p) noexcept;
    inline dvec3 transform_point(const dmat4& m, const vec3& p) noexcept;

    /**
     * @brief The affine @p m as a float matrix relative to @p origin: its
     *        translation has @p origin subtracted in doubles before every
     *        element is narrowed, so a matrix far from the origin keeps the
     *        float's precision at its distance from @p origin. A zero
     *        @p origin gives exactly the narrowed @p m.
     */
    inline mat4 relative_to(const dmat4& m, const dvec3& origin) noexcept;
} // namespace core::math

#include <core/math/detail/glm.hpp>

namespace core::math
{
    namespace detail
    {
        inline glm::dmat4 to_glm(const dmat4& m) noexcept
        {
            return glm::make_mat4(m.m);
        }
        inline dmat4 from_glm(const glm::dmat4& m) noexcept
        {
            dmat4 out;
            const double* p = glm::value_ptr(m);
            for (int i = 0; i < 16; ++i)
            {
                out.m[i] = p[i];
            }
            return out;
        }
    } // namespace detail

    inline dmat4 operator*(const dmat4& a, const dmat4& b) noexcept
    {
        return detail::from_glm(detail::to_glm(a) * detail::to_glm(b));
    }

    inline dmat4 operator*(const dmat4& a, const mat4& b) noexcept
    {
        return a * dmat4{b};
    }

    inline dmat4 operator*(const mat4& a, const dmat4& b) noexcept
    {
        return dmat4{a} * b;
    }

    inline vec4 operator*(const dmat4& m, const vec4& v) noexcept
    {
        const glm::dvec4 result = detail::to_glm(m) * glm::dvec4{v.x, v.y, v.z, v.w};
        return vec4{static_cast<float>(result.x),
                    static_cast<float>(result.y),
                    static_cast<float>(result.z),
                    static_cast<float>(result.w)};
    }

    inline bool operator==(const dmat4& a, const dmat4& b) noexcept
    {
        for (int i = 0; i < 16; ++i)
        {
            if (a.m[i] != b.m[i])
            {
                return false;
            }
        }
        return true;
    }

    inline bool operator!=(const dmat4& a, const dmat4& b) noexcept
    {
        return !(a == b);
    }

    inline dmat4& operator*=(dmat4& a, const dmat4& b) noexcept
    {
        a = a * b;
        return a;
    }

    inline dmat4 translate(const dvec3& v) noexcept
    {
        dmat4 out;
        out.m[12] = v.x;
        out.m[13] = v.y;
        out.m[14] = v.z;
        return out;
    }

    inline dmat4 translate(const dmat4& m, const dvec3& v) noexcept
    {
        return m * translate(v);
    }

    inline dmat4 inverse(const dmat4& m) noexcept
    {
        return detail::from_glm(glm::inverse(detail::to_glm(m)));
    }

    inline dmat4 compose(const dvec3& translation, const quat& rotation, const vec3& scale) noexcept
    {
        dmat4 out{to_mat4(rotation) * core::math::scale(scale)};
        out.m[12] = translation.x;
        out.m[13] = translation.y;
        out.m[14] = translation.z;
        return out;
    }

    inline dvec3 get_translation(const dmat4& m) noexcept
    {
        return dvec3{m.m[12], m.m[13], m.m[14]};
    }

    inline dvec3 transform_point(const dmat4& m, const dvec3& p) noexcept
    {
        const glm::dvec4 result = detail::to_glm(m) * glm::dvec4{p.x, p.y, p.z, 1.0};
        return dvec3{result.x, result.y, result.z};
    }

    inline dvec3 transform_point(const dmat4& m, const vec3& p) noexcept
    {
        return transform_point(m, dvec3{p});
    }

    inline mat4 relative_to(const dmat4& m, const dvec3& origin) noexcept
    {
        dmat4 shifted = m;
        shifted.m[12] -= origin.x;
        shifted.m[13] -= origin.y;
        shifted.m[14] -= origin.z;
        return mat4{shifted};
    }
} // namespace core::math
