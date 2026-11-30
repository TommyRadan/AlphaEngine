// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

namespace core::math
{
    /** @brief 2D float vector. Layout-compatible with @c glm::vec2. */
    struct vec2
    {
        float x{0.0f};
        float y{0.0f};

        constexpr vec2() noexcept = default;
        constexpr explicit vec2(float scalar) noexcept : x{scalar}, y{scalar} {}
        constexpr vec2(float in_x, float in_y) noexcept : x{in_x}, y{in_y} {}

        const float* data() const noexcept
        {
            return &x;
        }
        float* data() noexcept
        {
            return &x;
        }
    };

    inline vec2 operator+(const vec2& a, const vec2& b) noexcept;
    inline vec2 operator-(const vec2& a, const vec2& b) noexcept;
    inline vec2 operator*(const vec2& a, const vec2& b) noexcept;
    inline vec2 operator/(const vec2& a, const vec2& b) noexcept;
    inline vec2 operator*(const vec2& v, float s) noexcept;
    inline vec2 operator*(float s, const vec2& v) noexcept;
    inline vec2 operator/(const vec2& v, float s) noexcept;
    inline vec2 operator-(const vec2& v) noexcept;
    inline bool operator==(const vec2& a, const vec2& b) noexcept;
    inline bool operator!=(const vec2& a, const vec2& b) noexcept;
    inline vec2& operator+=(vec2& a, const vec2& b) noexcept;
    inline vec2& operator-=(vec2& a, const vec2& b) noexcept;
    inline vec2& operator*=(vec2& a, float s) noexcept;
    inline vec2& operator/=(vec2& a, float s) noexcept;

    inline float dot(const vec2& a, const vec2& b) noexcept;
    inline vec2 normalize(const vec2& v) noexcept;
    inline float length(const vec2& v) noexcept;
    inline float distance(const vec2& a, const vec2& b) noexcept;
    inline vec2 lerp(const vec2& a, const vec2& b, float t) noexcept;
} // namespace core::math

#include <core/math/detail/glm.hpp>

namespace core::math
{
    namespace detail
    {
        inline glm::vec2 to_glm(const vec2& v) noexcept
        {
            return glm::vec2{v.x, v.y};
        }
        inline vec2 from_glm(const glm::vec2& v) noexcept
        {
            return vec2{v.x, v.y};
        }
    } // namespace detail

    inline vec2 operator+(const vec2& a, const vec2& b) noexcept
    {
        glm::vec2 result = glm::vec2{a.x, a.y} + glm::vec2{b.x, b.y};
        return vec2{result.x, result.y};
    }
    inline vec2 operator-(const vec2& a, const vec2& b) noexcept
    {
        glm::vec2 result = glm::vec2{a.x, a.y} - glm::vec2{b.x, b.y};
        return vec2{result.x, result.y};
    }
    inline vec2 operator*(const vec2& a, const vec2& b) noexcept
    {
        glm::vec2 result = glm::vec2{a.x, a.y} * glm::vec2{b.x, b.y};
        return vec2{result.x, result.y};
    }
    inline vec2 operator/(const vec2& a, const vec2& b) noexcept
    {
        glm::vec2 result = glm::vec2{a.x, a.y} / glm::vec2{b.x, b.y};
        return vec2{result.x, result.y};
    }
    inline vec2 operator*(const vec2& v, float s) noexcept
    {
        glm::vec2 result = glm::vec2{v.x, v.y} * s;
        return vec2{result.x, result.y};
    }
    inline vec2 operator*(float s, const vec2& v) noexcept
    {
        glm::vec2 result = s * glm::vec2{v.x, v.y};
        return vec2{result.x, result.y};
    }
    inline vec2 operator/(const vec2& v, float s) noexcept
    {
        glm::vec2 result = glm::vec2{v.x, v.y} / s;
        return vec2{result.x, result.y};
    }
    inline vec2 operator-(const vec2& v) noexcept
    {
        glm::vec2 result = -glm::vec2{v.x, v.y};
        return vec2{result.x, result.y};
    }
    inline bool operator==(const vec2& a, const vec2& b) noexcept
    {
        return glm::vec2{a.x, a.y} == glm::vec2{b.x, b.y};
    }
    inline bool operator!=(const vec2& a, const vec2& b) noexcept
    {
        return glm::vec2{a.x, a.y} != glm::vec2{b.x, b.y};
    }
    inline vec2& operator+=(vec2& a, const vec2& b) noexcept
    {
        glm::vec2 result = glm::vec2{a.x, a.y} + glm::vec2{b.x, b.y};
        a.x = result.x;
        a.y = result.y;
        return a;
    }
    inline vec2& operator-=(vec2& a, const vec2& b) noexcept
    {
        glm::vec2 result = glm::vec2{a.x, a.y} - glm::vec2{b.x, b.y};
        a.x = result.x;
        a.y = result.y;
        return a;
    }
    inline vec2& operator*=(vec2& a, float s) noexcept
    {
        glm::vec2 result = glm::vec2{a.x, a.y} * s;
        a.x = result.x;
        a.y = result.y;
        return a;
    }
    inline vec2& operator/=(vec2& a, float s) noexcept
    {
        glm::vec2 result = glm::vec2{a.x, a.y} / s;
        a.x = result.x;
        a.y = result.y;
        return a;
    }

    inline float dot(const vec2& a, const vec2& b) noexcept
    {
        return glm::dot(glm::vec2{a.x, a.y}, glm::vec2{b.x, b.y});
    }

    inline vec2 normalize(const vec2& v) noexcept
    {
        glm::vec2 result = glm::normalize(glm::vec2{v.x, v.y});
        return vec2{result.x, result.y};
    }

    inline float length(const vec2& v) noexcept
    {
        return glm::length(glm::vec2{v.x, v.y});
    }

    inline float distance(const vec2& a, const vec2& b) noexcept
    {
        return glm::distance(glm::vec2{a.x, a.y}, glm::vec2{b.x, b.y});
    }

    inline vec2 lerp(const vec2& a, const vec2& b, float t) noexcept
    {
        glm::vec2 result = glm::mix(glm::vec2{a.x, a.y}, glm::vec2{b.x, b.y}, t);
        return vec2{result.x, result.y};
    }
} // namespace core::math
