// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <core/math/vec3.hpp>

namespace core::math
{
    /** @brief 3x3 float matrix (column-major). Layout-compatible with @c glm::mat3. */
    struct mat3
    {
        // Column-major storage: m[col * 3 + row].
        float m[9]{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};

        constexpr mat3() noexcept = default;
        constexpr explicit mat3(float diagonal) noexcept
            : m{diagonal, 0.0f, 0.0f, 0.0f, diagonal, 0.0f, 0.0f, 0.0f, diagonal}
        {
        }

        const float* data() const noexcept
        {
            return m;
        }
        float* data() noexcept
        {
            return m;
        }
    };

    inline mat3 operator*(const mat3& a, const mat3& b) noexcept;
    inline vec3 operator*(const mat3& m, const vec3& v) noexcept;
    inline bool operator==(const mat3& a, const mat3& b) noexcept;
    inline bool operator!=(const mat3& a, const mat3& b) noexcept;

    inline mat3 inverse(const mat3& m) noexcept;
    inline mat3 transpose(const mat3& m) noexcept;
} // namespace core::math

#include <core/math/detail/glm.hpp>

namespace core::math
{
    namespace detail
    {
        inline glm::mat3 to_glm(const mat3& m) noexcept
        {
            return glm::make_mat3(m.m);
        }
        inline mat3 from_glm(const glm::mat3& m) noexcept
        {
            mat3 out;
            const float* p = glm::value_ptr(m);
            for (int i = 0; i < 9; ++i)
            {
                out.m[i] = p[i];
            }
            return out;
        }
    } // namespace detail

    inline mat3 operator*(const mat3& a, const mat3& b) noexcept
    {
        glm::mat3 result = glm::make_mat3(a.m) * glm::make_mat3(b.m);
        mat3 out;
        const float* p = glm::value_ptr(result);
        for (int i = 0; i < 9; ++i)
        {
            out.m[i] = p[i];
        }
        return out;
    }

    inline vec3 operator*(const mat3& m, const vec3& v) noexcept
    {
        glm::vec3 result = glm::make_mat3(m.m) * glm::vec3{v.x, v.y, v.z};
        return vec3{result.x, result.y, result.z};
    }

    inline bool operator==(const mat3& a, const mat3& b) noexcept
    {
        return glm::make_mat3(a.m) == glm::make_mat3(b.m);
    }

    inline bool operator!=(const mat3& a, const mat3& b) noexcept
    {
        return glm::make_mat3(a.m) != glm::make_mat3(b.m);
    }

    inline mat3 inverse(const mat3& m) noexcept
    {
        glm::mat3 result = glm::inverse(glm::make_mat3(m.m));
        mat3 out;
        const float* p = glm::value_ptr(result);
        for (int i = 0; i < 9; ++i)
        {
            out.m[i] = p[i];
        }
        return out;
    }

    inline mat3 transpose(const mat3& m) noexcept
    {
        glm::mat3 result = glm::transpose(glm::make_mat3(m.m));
        mat3 out;
        const float* p = glm::value_ptr(result);
        for (int i = 0; i < 9; ++i)
        {
            out.m[i] = p[i];
        }
        return out;
    }
} // namespace core::math
