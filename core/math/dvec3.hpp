// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file dvec3.hpp
 * @brief A 3D vector of doubles, for world-space positions.
 *
 * A float steps in about 8 mm 100 km from the origin, so a position far
 * out jitters; a double steps in about 15 nm there. World positions (a
 * transform's translation, a node's world matrix) are held as @ref dvec3,
 * and code that works on a small neighbourhood (directions, offsets, sizes,
 * what the GPU reads) stays in @c vec3.
 *
 * A @c vec3 widens to a @ref dvec3 implicitly, which loses nothing. A
 * @ref dvec3 also narrows to a @c vec3 implicitly, so code written against
 * float positions keeps compiling and behaves as it did; where a narrowed
 * position is used far from the origin it carries the float's error, and
 * code that needs the precision works in @ref dvec3, or narrows a
 * difference of two positions (@ref relative_to) instead of a position.
 * Mixed operations (a @ref dvec3 and a @c vec3) are carried out in doubles.
 */

#pragma once

#include <type_traits>

#include <core/math/vec3.hpp>

namespace core::math
{
    /** @brief 3D double vector. Layout-compatible with @c glm::dvec3. */
    struct dvec3
    {
        double x{0.0};
        double y{0.0};
        double z{0.0};

        constexpr dvec3() noexcept = default;
        constexpr explicit dvec3(double scalar) noexcept : x{scalar}, y{scalar}, z{scalar} {}
        constexpr dvec3(double in_x, double in_y, double in_z) noexcept : x{in_x}, y{in_y}, z{in_z} {}

        /** @brief Widens a float vector; exact, and implicit (see the file comment). */
        constexpr dvec3(const vec3& v) noexcept : x{v.x}, y{v.y}, z{v.z} {}

        /**
         * @brief Narrows to a float vector, rounding each component to the
         *        nearest float; implicit (see the file comment).
         */
        constexpr operator vec3() const noexcept
        {
            return vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
        }

        const double* data() const noexcept
        {
            return &x;
        }
        double* data() noexcept
        {
            return &x;
        }
    };

    /// An arithmetic scalar a @ref dvec3 scales by (float, double or an integer).
    template<typename T>
    concept dvec3_scalar = std::is_arithmetic_v<T>;

    inline dvec3 operator+(const dvec3& a, const dvec3& b) noexcept;
    inline dvec3 operator+(const dvec3& a, const vec3& b) noexcept;
    inline dvec3 operator+(const vec3& a, const dvec3& b) noexcept;
    inline dvec3 operator-(const dvec3& a, const dvec3& b) noexcept;
    inline dvec3 operator-(const dvec3& a, const vec3& b) noexcept;
    inline dvec3 operator-(const vec3& a, const dvec3& b) noexcept;
    inline dvec3 operator*(const dvec3& a, const dvec3& b) noexcept;
    inline dvec3 operator*(const dvec3& a, const vec3& b) noexcept;
    inline dvec3 operator*(const vec3& a, const dvec3& b) noexcept;
    inline dvec3 operator/(const dvec3& a, const dvec3& b) noexcept;
    inline dvec3 operator-(const dvec3& v) noexcept;
    inline bool operator==(const dvec3& a, const dvec3& b) noexcept;
    inline bool operator!=(const dvec3& a, const dvec3& b) noexcept;
    /** @brief Compares @p b widened, so a float position equals the double that holds its value. */
    inline bool operator==(const dvec3& a, const vec3& b) noexcept;
    inline bool operator!=(const dvec3& a, const vec3& b) noexcept;
    inline bool operator==(const vec3& a, const dvec3& b) noexcept;
    inline bool operator!=(const vec3& a, const dvec3& b) noexcept;
    inline dvec3& operator+=(dvec3& a, const dvec3& b) noexcept;
    inline dvec3& operator-=(dvec3& a, const dvec3& b) noexcept;

    template<dvec3_scalar S>
    dvec3 operator*(const dvec3& v, S s) noexcept
    {
        const double scalar = static_cast<double>(s);
        return dvec3{v.x * scalar, v.y * scalar, v.z * scalar};
    }
    template<dvec3_scalar S>
    dvec3 operator*(S s, const dvec3& v) noexcept
    {
        return v * s;
    }
    template<dvec3_scalar S>
    dvec3 operator/(const dvec3& v, S s) noexcept
    {
        const double scalar = static_cast<double>(s);
        return dvec3{v.x / scalar, v.y / scalar, v.z / scalar};
    }
    template<dvec3_scalar S>
    dvec3& operator*=(dvec3& v, S s) noexcept
    {
        v = v * s;
        return v;
    }
    template<dvec3_scalar S>
    dvec3& operator/=(dvec3& v, S s) noexcept
    {
        v = v / s;
        return v;
    }

    inline double dot(const dvec3& a, const dvec3& b) noexcept;
    inline dvec3 cross(const dvec3& a, const dvec3& b) noexcept;
    inline dvec3 normalize(const dvec3& v) noexcept;
    inline double length(const dvec3& v) noexcept;
    inline double distance(const dvec3& a, const dvec3& b) noexcept;
    inline double distance(const dvec3& a, const vec3& b) noexcept;
    inline double distance(const vec3& a, const dvec3& b) noexcept;
    inline dvec3 lerp(const dvec3& a, const dvec3& b, double t) noexcept;

    /**
     * @brief @p position - @p origin, taken in doubles and then narrowed:
     *        a world position as a float offset from a nearby origin,
     *        precise to the float's step at the offset's size rather than
     *        at the position's.
     */
    inline vec3 relative_to(const dvec3& position, const dvec3& origin) noexcept;
} // namespace core::math

#include <core/math/detail/glm.hpp>

namespace core::math
{
    namespace detail
    {
        inline glm::dvec3 to_glm(const dvec3& v) noexcept
        {
            return glm::dvec3{v.x, v.y, v.z};
        }
        inline dvec3 from_glm(const glm::dvec3& v) noexcept
        {
            return dvec3{v.x, v.y, v.z};
        }
    } // namespace detail

    inline dvec3 operator+(const dvec3& a, const dvec3& b) noexcept
    {
        return dvec3{a.x + b.x, a.y + b.y, a.z + b.z};
    }
    inline dvec3 operator+(const dvec3& a, const vec3& b) noexcept
    {
        return a + dvec3{b};
    }
    inline dvec3 operator+(const vec3& a, const dvec3& b) noexcept
    {
        return dvec3{a} + b;
    }
    inline dvec3 operator-(const dvec3& a, const dvec3& b) noexcept
    {
        return dvec3{a.x - b.x, a.y - b.y, a.z - b.z};
    }
    inline dvec3 operator-(const dvec3& a, const vec3& b) noexcept
    {
        return a - dvec3{b};
    }
    inline dvec3 operator-(const vec3& a, const dvec3& b) noexcept
    {
        return dvec3{a} - b;
    }
    inline dvec3 operator*(const dvec3& a, const dvec3& b) noexcept
    {
        return dvec3{a.x * b.x, a.y * b.y, a.z * b.z};
    }
    inline dvec3 operator*(const dvec3& a, const vec3& b) noexcept
    {
        return a * dvec3{b};
    }
    inline dvec3 operator*(const vec3& a, const dvec3& b) noexcept
    {
        return dvec3{a} * b;
    }
    inline dvec3 operator/(const dvec3& a, const dvec3& b) noexcept
    {
        return dvec3{a.x / b.x, a.y / b.y, a.z / b.z};
    }
    inline dvec3 operator-(const dvec3& v) noexcept
    {
        return dvec3{-v.x, -v.y, -v.z};
    }
    inline bool operator==(const dvec3& a, const dvec3& b) noexcept
    {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    }
    inline bool operator!=(const dvec3& a, const dvec3& b) noexcept
    {
        return !(a == b);
    }
    inline bool operator==(const dvec3& a, const vec3& b) noexcept
    {
        return a == dvec3{b};
    }
    inline bool operator!=(const dvec3& a, const vec3& b) noexcept
    {
        return !(a == b);
    }
    inline bool operator==(const vec3& a, const dvec3& b) noexcept
    {
        return dvec3{a} == b;
    }
    inline bool operator!=(const vec3& a, const dvec3& b) noexcept
    {
        return !(a == b);
    }
    inline dvec3& operator+=(dvec3& a, const dvec3& b) noexcept
    {
        a = a + b;
        return a;
    }
    inline dvec3& operator-=(dvec3& a, const dvec3& b) noexcept
    {
        a = a - b;
        return a;
    }

    inline double dot(const dvec3& a, const dvec3& b) noexcept
    {
        return glm::dot(detail::to_glm(a), detail::to_glm(b));
    }

    inline dvec3 cross(const dvec3& a, const dvec3& b) noexcept
    {
        return detail::from_glm(glm::cross(detail::to_glm(a), detail::to_glm(b)));
    }

    inline dvec3 normalize(const dvec3& v) noexcept
    {
        return detail::from_glm(glm::normalize(detail::to_glm(v)));
    }

    inline double length(const dvec3& v) noexcept
    {
        return glm::length(detail::to_glm(v));
    }

    inline double distance(const dvec3& a, const dvec3& b) noexcept
    {
        return glm::distance(detail::to_glm(a), detail::to_glm(b));
    }
    inline double distance(const dvec3& a, const vec3& b) noexcept
    {
        return distance(a, dvec3{b});
    }
    inline double distance(const vec3& a, const dvec3& b) noexcept
    {
        return distance(dvec3{a}, b);
    }

    inline dvec3 lerp(const dvec3& a, const dvec3& b, double t) noexcept
    {
        return detail::from_glm(glm::mix(detail::to_glm(a), detail::to_glm(b), t));
    }

    inline vec3 relative_to(const dvec3& position, const dvec3& origin) noexcept
    {
        return vec3{position - origin};
    }
} // namespace core::math
