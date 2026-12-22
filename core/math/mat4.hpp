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
     *        window depth the rasteriser stores. Lights and the UI project
     *        through these; a view of the scene uses the reversed ones.
     */
    inline mat4 perspective(float fov_y, float aspect, float near_z, float far_z) noexcept;
    inline mat4 ortho(float left, float right, float bottom, float top, float near_z, float far_z) noexcept;

    /**
     * @brief @ref perspective and @ref ortho with the depth reversed: a
     *        point on the near plane has z = 1 after the perspective divide
     *        and one on the far plane z = 0. A floating-point depth buffer
     *        then spends its precision near zero on the distance the
     *        perspective divide compresses there, so its error stays
     *        nearly proportional to the distance.
     */
    inline mat4 perspective_reversed(float fov_y, float aspect, float near_z, float far_z) noexcept;
    inline mat4 ortho_reversed(float left, float right, float bottom, float top, float near_z, float far_z) noexcept;

    /**
     * @brief @ref perspective_reversed with the far plane at infinity: z is
     *        @p near_z over the distance along the view axis, 0 for a
     *        direction. The inverse maps z = 0 to w = 0, a direction rather
     *        than a point.
     */
    inline mat4 perspective_reversed_infinite(float fov_y, float aspect, float near_z) noexcept;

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

    // Swapping the planes reverses the depth range and leaves x, y and w as they are.
    inline mat4 perspective_reversed(float fov_y, float aspect, float near_z, float far_z) noexcept
    {
        return perspective(fov_y, aspect, far_z, near_z);
    }

    inline mat4 ortho_reversed(float left, float right, float bottom, float top, float near_z, float far_z) noexcept
    {
        return ortho(left, right, bottom, top, far_z, near_z);
    }

    inline mat4 perspective_reversed_infinite(float fov_y, float aspect, float near_z) noexcept
    {
        // The limit of perspective_reversed's third row, near / (far - near) and near * far / (far - near).
        mat4 projection = perspective(fov_y, aspect, 1.0f, 2.0f);
        projection.m[10] = 0.0f;
        projection.m[14] = near_z;
        return projection;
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
