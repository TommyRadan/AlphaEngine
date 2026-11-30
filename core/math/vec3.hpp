// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

namespace core::math
{
    /** @brief 3D float vector. Layout-compatible with @c glm::vec3. */
    struct vec3
    {
        float x{0.0f};
        float y{0.0f};
        float z{0.0f};

        constexpr vec3() noexcept = default;
        constexpr explicit vec3(float scalar) noexcept : x{scalar}, y{scalar}, z{scalar} {}
        constexpr vec3(float in_x, float in_y, float in_z) noexcept : x{in_x}, y{in_y}, z{in_z} {}

        const float* data() const noexcept
        {
            return &x;
        }
        float* data() noexcept
        {
            return &x;
        }
    };

    inline vec3 operator+(const vec3& a, const vec3& b) noexcept;
    inline vec3 operator-(const vec3& a, const vec3& b) noexcept;
    inline vec3 operator*(const vec3& a, const vec3& b) noexcept;
    inline vec3 operator/(const vec3& a, const vec3& b) noexcept;
    inline vec3 operator*(const vec3& v, float s) noexcept;
    inline vec3 operator*(float s, const vec3& v) noexcept;
    inline vec3 operator/(const vec3& v, float s) noexcept;
    inline vec3 operator-(const vec3& v) noexcept;
    inline bool operator==(const vec3& a, const vec3& b) noexcept;
    inline bool operator!=(const vec3& a, const vec3& b) noexcept;
    inline vec3& operator+=(vec3& a, const vec3& b) noexcept;
    inline vec3& operator-=(vec3& a, const vec3& b) noexcept;
    inline vec3& operator*=(vec3& a, float s) noexcept;
    inline vec3& operator/=(vec3& a, float s) noexcept;

    inline float dot(const vec3& a, const vec3& b) noexcept;
    inline vec3 cross(const vec3& a, const vec3& b) noexcept;
    inline vec3 normalize(const vec3& v) noexcept;
    inline float length(const vec3& v) noexcept;
    inline float distance(const vec3& a, const vec3& b) noexcept;
    inline vec3 lerp(const vec3& a, const vec3& b, float t) noexcept;
} // namespace core::math

#include <core/math/detail/glm.hpp>

namespace core::math
{
    namespace detail
    {
        inline glm::vec3 to_glm(const vec3& v) noexcept
        {
            return glm::vec3{v.x, v.y, v.z};
        }
        inline vec3 from_glm(const glm::vec3& v) noexcept
        {
            return vec3{v.x, v.y, v.z};
        }
    } // namespace detail

    inline vec3 operator+(const vec3& a, const vec3& b) noexcept
    {
        glm::vec3 result = glm::vec3{a.x, a.y, a.z} + glm::vec3{b.x, b.y, b.z};
        return vec3{result.x, result.y, result.z};
    }
    inline vec3 operator-(const vec3& a, const vec3& b) noexcept
    {
        glm::vec3 result = glm::vec3{a.x, a.y, a.z} - glm::vec3{b.x, b.y, b.z};
        return vec3{result.x, result.y, result.z};
    }
    inline vec3 operator*(const vec3& a, const vec3& b) noexcept
    {
        glm::vec3 result = glm::vec3{a.x, a.y, a.z} * glm::vec3{b.x, b.y, b.z};
        return vec3{result.x, result.y, result.z};
    }
    inline vec3 operator/(const vec3& a, const vec3& b) noexcept
    {
        glm::vec3 result = glm::vec3{a.x, a.y, a.z} / glm::vec3{b.x, b.y, b.z};
        return vec3{result.x, result.y, result.z};
    }
    inline vec3 operator*(const vec3& v, float s) noexcept
    {
        glm::vec3 result = glm::vec3{v.x, v.y, v.z} * s;
        return vec3{result.x, result.y, result.z};
    }
    inline vec3 operator*(float s, const vec3& v) noexcept
    {
        glm::vec3 result = s * glm::vec3{v.x, v.y, v.z};
        return vec3{result.x, result.y, result.z};
    }
    inline vec3 operator/(const vec3& v, float s) noexcept
    {
        glm::vec3 result = glm::vec3{v.x, v.y, v.z} / s;
        return vec3{result.x, result.y, result.z};
    }
    inline vec3 operator-(const vec3& v) noexcept
    {
        glm::vec3 result = -glm::vec3{v.x, v.y, v.z};
        return vec3{result.x, result.y, result.z};
    }
    inline bool operator==(const vec3& a, const vec3& b) noexcept
    {
        return glm::vec3{a.x, a.y, a.z} == glm::vec3{b.x, b.y, b.z};
    }
    inline bool operator!=(const vec3& a, const vec3& b) noexcept
    {
        return glm::vec3{a.x, a.y, a.z} != glm::vec3{b.x, b.y, b.z};
    }
    inline vec3& operator+=(vec3& a, const vec3& b) noexcept
    {
        glm::vec3 result = glm::vec3{a.x, a.y, a.z} + glm::vec3{b.x, b.y, b.z};
        a.x = result.x;
        a.y = result.y;
        a.z = result.z;
        return a;
    }
    inline vec3& operator-=(vec3& a, const vec3& b) noexcept
    {
        glm::vec3 result = glm::vec3{a.x, a.y, a.z} - glm::vec3{b.x, b.y, b.z};
        a.x = result.x;
        a.y = result.y;
        a.z = result.z;
        return a;
    }
    inline vec3& operator*=(vec3& a, float s) noexcept
    {
        glm::vec3 result = glm::vec3{a.x, a.y, a.z} * s;
        a.x = result.x;
        a.y = result.y;
        a.z = result.z;
        return a;
    }
    inline vec3& operator/=(vec3& a, float s) noexcept
    {
        glm::vec3 result = glm::vec3{a.x, a.y, a.z} / s;
        a.x = result.x;
        a.y = result.y;
        a.z = result.z;
        return a;
    }

    inline float dot(const vec3& a, const vec3& b) noexcept
    {
        return glm::dot(glm::vec3{a.x, a.y, a.z}, glm::vec3{b.x, b.y, b.z});
    }

    inline vec3 cross(const vec3& a, const vec3& b) noexcept
    {
        glm::vec3 result = glm::cross(glm::vec3{a.x, a.y, a.z}, glm::vec3{b.x, b.y, b.z});
        return vec3{result.x, result.y, result.z};
    }

    inline vec3 normalize(const vec3& v) noexcept
    {
        glm::vec3 result = glm::normalize(glm::vec3{v.x, v.y, v.z});
        return vec3{result.x, result.y, result.z};
    }

    inline float length(const vec3& v) noexcept
    {
        return glm::length(glm::vec3{v.x, v.y, v.z});
    }

    inline float distance(const vec3& a, const vec3& b) noexcept
    {
        return glm::distance(glm::vec3{a.x, a.y, a.z}, glm::vec3{b.x, b.y, b.z});
    }

    inline vec3 lerp(const vec3& a, const vec3& b, float t) noexcept
    {
        glm::vec3 result = glm::mix(glm::vec3{a.x, a.y, a.z}, glm::vec3{b.x, b.y, b.z}, t);
        return vec3{result.x, result.y, result.z};
    }
} // namespace core::math
