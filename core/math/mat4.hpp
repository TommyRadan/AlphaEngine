// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>

namespace core::math
{
    /** @brief 4x4 float matrix (column-major). Layout-compatible with @c glm::mat4. */
    struct mat4
    {
        // Column-major storage: m[col * 4 + row].
        float m[16]{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};

        constexpr mat4() noexcept = default;
        constexpr explicit mat4(float diagonal) noexcept
            : m{diagonal,
                0.0f,
                0.0f,
                0.0f,
                0.0f,
                diagonal,
                0.0f,
                0.0f,
                0.0f,
                0.0f,
                diagonal,
                0.0f,
                0.0f,
                0.0f,
                0.0f,
                diagonal}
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

    inline mat4 operator*(const mat4& a, const mat4& b) noexcept;
    inline vec4 operator*(const mat4& m, const vec4& v) noexcept;
    inline vec4 operator*(const vec4& v, const mat4& m) noexcept;
    inline bool operator==(const mat4& a, const mat4& b) noexcept;
    inline bool operator!=(const mat4& a, const mat4& b) noexcept;
    inline mat4& operator*=(mat4& a, const mat4& b) noexcept;

    inline mat4 look_at(const vec3& eye, const vec3& center, const vec3& up) noexcept;

    /**
     * @brief Right-handed projections with clip-space depth in [0, w]:
     *        after the perspective divide a point on the near plane has
     *        z = 0 and one on the far plane z = 1, which is also the
     *        window depth the rasteriser stores.
     */
    inline mat4 perspective(float fov_y, float aspect, float near_z, float far_z) noexcept;
    inline mat4 ortho(float left, float right, float bottom, float top, float near_z, float far_z) noexcept;

    inline mat4 translate(const vec3& v) noexcept;
    inline mat4 translate(const mat4& m, const vec3& v) noexcept;
    inline mat4 rotate(float angle, const vec3& axis) noexcept;
    inline mat4 rotate(const mat4& m, float angle, const vec3& axis) noexcept;
    inline mat4 scale(const vec3& v) noexcept;
    inline mat4 scale(const mat4& m, const vec3& v) noexcept;

    inline mat4 inverse(const mat4& m) noexcept;
    inline mat4 transpose(const mat4& m) noexcept;
} // namespace core::math

#include <core/math/detail/glm.hpp>

namespace core::math
{
    namespace detail
    {
        inline glm::mat4 to_glm(const mat4& m) noexcept
        {
            return glm::make_mat4(m.m);
        }
        inline mat4 from_glm(const glm::mat4& m) noexcept
        {
            mat4 out;
            const float* p = glm::value_ptr(m);
            for (int i = 0; i < 16; ++i)
            {
                out.m[i] = p[i];
            }
            return out;
        }
    } // namespace detail

    inline mat4 operator*(const mat4& a, const mat4& b) noexcept
    {
        return detail::from_glm(glm::make_mat4(a.m) * glm::make_mat4(b.m));
    }

    inline vec4 operator*(const mat4& m, const vec4& v) noexcept
    {
        glm::vec4 result = glm::make_mat4(m.m) * glm::vec4{v.x, v.y, v.z, v.w};
        return vec4{result.x, result.y, result.z, result.w};
    }

    inline vec4 operator*(const vec4& v, const mat4& m) noexcept
    {
        glm::vec4 result = glm::vec4{v.x, v.y, v.z, v.w} * glm::make_mat4(m.m);
        return vec4{result.x, result.y, result.z, result.w};
    }

    inline bool operator==(const mat4& a, const mat4& b) noexcept
    {
        return glm::make_mat4(a.m) == glm::make_mat4(b.m);
    }

    inline bool operator!=(const mat4& a, const mat4& b) noexcept
    {
        return glm::make_mat4(a.m) != glm::make_mat4(b.m);
    }

    inline mat4& operator*=(mat4& a, const mat4& b) noexcept
    {
        a = a * b;
        return a;
    }

    inline mat4 look_at(const vec3& eye, const vec3& center, const vec3& up) noexcept
    {
        return detail::from_glm(glm::lookAt(
            glm::vec3{eye.x, eye.y, eye.z}, glm::vec3{center.x, center.y, center.z}, glm::vec3{up.x, up.y, up.z}));
    }

    inline mat4 perspective(float fov_y, float aspect, float near_z, float far_z) noexcept
    {
        return detail::from_glm(glm::perspectiveRH_ZO(fov_y, aspect, near_z, far_z));
    }

    inline mat4 ortho(float left, float right, float bottom, float top, float near_z, float far_z) noexcept
    {
        return detail::from_glm(glm::orthoRH_ZO(left, right, bottom, top, near_z, far_z));
    }

    inline mat4 translate(const vec3& v) noexcept
    {
        return detail::from_glm(glm::translate(glm::vec3{v.x, v.y, v.z}));
    }

    inline mat4 translate(const mat4& m, const vec3& v) noexcept
    {
        return detail::from_glm(glm::translate(glm::make_mat4(m.m), glm::vec3{v.x, v.y, v.z}));
    }

    inline mat4 rotate(float angle, const vec3& axis) noexcept
    {
        return detail::from_glm(glm::rotate(angle, glm::vec3{axis.x, axis.y, axis.z}));
    }

    inline mat4 rotate(const mat4& m, float angle, const vec3& axis) noexcept
    {
        return detail::from_glm(glm::rotate(glm::make_mat4(m.m), angle, glm::vec3{axis.x, axis.y, axis.z}));
    }

    inline mat4 scale(const vec3& v) noexcept
    {
        return detail::from_glm(glm::scale(glm::vec3{v.x, v.y, v.z}));
    }

    inline mat4 scale(const mat4& m, const vec3& v) noexcept
    {
        return detail::from_glm(glm::scale(glm::make_mat4(m.m), glm::vec3{v.x, v.y, v.z}));
    }

    inline mat4 inverse(const mat4& m) noexcept
    {
        return detail::from_glm(glm::inverse(glm::make_mat4(m.m)));
    }

    inline mat4 transpose(const mat4& m) noexcept
    {
        return detail::from_glm(glm::transpose(glm::make_mat4(m.m)));
    }
} // namespace core::math
