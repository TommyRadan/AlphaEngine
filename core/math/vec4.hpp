// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <core/math/vec3.hpp>

namespace core::math
{
    /** @brief 4D float vector. Layout-compatible with @c glm::vec4. */
    struct vec4
    {
        float x{0.0f};
        float y{0.0f};
        float z{0.0f};
        float w{0.0f};

        constexpr vec4() noexcept = default;
        constexpr explicit vec4(float scalar) noexcept : x{scalar}, y{scalar}, z{scalar}, w{scalar} {}
        constexpr vec4(float in_x, float in_y, float in_z, float in_w) noexcept : x{in_x}, y{in_y}, z{in_z}, w{in_w} {}
        constexpr vec4(const vec3& xyz, float in_w) noexcept : x{xyz.x}, y{xyz.y}, z{xyz.z}, w{in_w} {}

        const float* data() const noexcept
        {
            return &x;
        }
        float* data() noexcept
        {
            return &x;
        }
    };

    inline vec4 operator+(const vec4& a, const vec4& b) noexcept;
    inline vec4 operator-(const vec4& a, const vec4& b) noexcept;
    inline vec4 operator*(const vec4& a, const vec4& b) noexcept;
    inline vec4 operator/(const vec4& a, const vec4& b) noexcept;
    inline vec4 operator*(const vec4& v, float s) noexcept;
    inline vec4 operator*(float s, const vec4& v) noexcept;
    inline vec4 operator/(const vec4& v, float s) noexcept;
    inline vec4 operator-(const vec4& v) noexcept;
    inline bool operator==(const vec4& a, const vec4& b) noexcept;
    inline bool operator!=(const vec4& a, const vec4& b) noexcept;
    inline vec4& operator+=(vec4& a, const vec4& b) noexcept;
    inline vec4& operator-=(vec4& a, const vec4& b) noexcept;
    inline vec4& operator*=(vec4& a, float s) noexcept;
    inline vec4& operator/=(vec4& a, float s) noexcept;

    inline float dot(const vec4& a, const vec4& b) noexcept;
    inline vec4 normalize(const vec4& v) noexcept;
    inline float length(const vec4& v) noexcept;
    inline float distance(const vec4& a, const vec4& b) noexcept;
    inline vec4 lerp(const vec4& a, const vec4& b, float t) noexcept;
} // namespace core::math

#include <core/math/detail/glm.hpp>

namespace core::math
{
    namespace detail
    {
        inline glm::vec4 to_glm(const vec4& v) noexcept
        {
            return glm::vec4{v.x, v.y, v.z, v.w};
        }
        inline vec4 from_glm(const glm::vec4& v) noexcept
        {
            return vec4{v.x, v.y, v.z, v.w};
        }
    } // namespace detail

    inline vec4 operator+(const vec4& a, const vec4& b) noexcept
    {
        glm::vec4 result = glm::vec4{a.x, a.y, a.z, a.w} + glm::vec4{b.x, b.y, b.z, b.w};
        return vec4{result.x, result.y, result.z, result.w};
    }
    inline vec4 operator-(const vec4& a, const vec4& b) noexcept
    {
        glm::vec4 result = glm::vec4{a.x, a.y, a.z, a.w} - glm::vec4{b.x, b.y, b.z, b.w};
        return vec4{result.x, result.y, result.z, result.w};
    }
    inline vec4 operator*(const vec4& a, const vec4& b) noexcept
    {
        glm::vec4 result = glm::vec4{a.x, a.y, a.z, a.w} * glm::vec4{b.x, b.y, b.z, b.w};
        return vec4{result.x, result.y, result.z, result.w};
    }
    inline vec4 operator/(const vec4& a, const vec4& b) noexcept
    {
        glm::vec4 result = glm::vec4{a.x, a.y, a.z, a.w} / glm::vec4{b.x, b.y, b.z, b.w};
        return vec4{result.x, result.y, result.z, result.w};
    }
    inline vec4 operator*(const vec4& v, float s) noexcept
    {
        glm::vec4 result = glm::vec4{v.x, v.y, v.z, v.w} * s;
        return vec4{result.x, result.y, result.z, result.w};
    }
    inline vec4 operator*(float s, const vec4& v) noexcept
    {
        glm::vec4 result = s * glm::vec4{v.x, v.y, v.z, v.w};
        return vec4{result.x, result.y, result.z, result.w};
    }
    inline vec4 operator/(const vec4& v, float s) noexcept
    {
        glm::vec4 result = glm::vec4{v.x, v.y, v.z, v.w} / s;
        return vec4{result.x, result.y, result.z, result.w};
    }
    inline vec4 operator-(const vec4& v) noexcept
    {
        glm::vec4 result = -glm::vec4{v.x, v.y, v.z, v.w};
        return vec4{result.x, result.y, result.z, result.w};
    }
    inline bool operator==(const vec4& a, const vec4& b) noexcept
    {
        return glm::vec4{a.x, a.y, a.z, a.w} == glm::vec4{b.x, b.y, b.z, b.w};
    }
    inline bool operator!=(const vec4& a, const vec4& b) noexcept
    {
        return glm::vec4{a.x, a.y, a.z, a.w} != glm::vec4{b.x, b.y, b.z, b.w};
    }
    inline vec4& operator+=(vec4& a, const vec4& b) noexcept
    {
        glm::vec4 result = glm::vec4{a.x, a.y, a.z, a.w} + glm::vec4{b.x, b.y, b.z, b.w};
        a.x = result.x;
        a.y = result.y;
        a.z = result.z;
        a.w = result.w;
        return a;
    }
    inline vec4& operator-=(vec4& a, const vec4& b) noexcept
    {
        glm::vec4 result = glm::vec4{a.x, a.y, a.z, a.w} - glm::vec4{b.x, b.y, b.z, b.w};
        a.x = result.x;
        a.y = result.y;
        a.z = result.z;
        a.w = result.w;
        return a;
    }
    inline vec4& operator*=(vec4& a, float s) noexcept
    {
        glm::vec4 result = glm::vec4{a.x, a.y, a.z, a.w} * s;
        a.x = result.x;
        a.y = result.y;
        a.z = result.z;
        a.w = result.w;
        return a;
    }
    inline vec4& operator/=(vec4& a, float s) noexcept
    {
        glm::vec4 result = glm::vec4{a.x, a.y, a.z, a.w} / s;
        a.x = result.x;
        a.y = result.y;
        a.z = result.z;
        a.w = result.w;
        return a;
    }

    inline float dot(const vec4& a, const vec4& b) noexcept
    {
        return glm::dot(glm::vec4{a.x, a.y, a.z, a.w}, glm::vec4{b.x, b.y, b.z, b.w});
    }

    inline vec4 normalize(const vec4& v) noexcept
    {
        glm::vec4 result = glm::normalize(glm::vec4{v.x, v.y, v.z, v.w});
        return vec4{result.x, result.y, result.z, result.w};
    }

    inline float length(const vec4& v) noexcept
    {
        return glm::length(glm::vec4{v.x, v.y, v.z, v.w});
    }

    inline float distance(const vec4& a, const vec4& b) noexcept
    {
        return glm::distance(glm::vec4{a.x, a.y, a.z, a.w}, glm::vec4{b.x, b.y, b.z, b.w});
    }

    inline vec4 lerp(const vec4& a, const vec4& b, float t) noexcept
    {
        glm::vec4 result = glm::mix(glm::vec4{a.x, a.y, a.z, a.w}, glm::vec4{b.x, b.y, b.z, b.w}, t);
        return vec4{result.x, result.y, result.z, result.w};
    }
} // namespace core::math
