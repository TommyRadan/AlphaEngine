// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>
#include <memory>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/camera/camera.hpp>

namespace rendering_engine
{
    /**
     * @brief Width over height of a drawable, or @p fallback when either
     *        dimension is zero (no window yet, or a minimised one).
     *
     * Pure helper the renderer uses to turn the drawable's pixel size into
     * the aspect it reports to the render_world at init and on resize.
     */
    constexpr float drawable_aspect_ratio(std::uint32_t width, std::uint32_t height, float fallback) noexcept
    {
        if (width == 0 || height == 0)
        {
            return fallback;
        }
        return static_cast<float>(width) / static_cast<float>(height);
    }

    /**
     * @brief Perspective projection. The parameters are private so every
     *        change goes through a setter that invalidates the cached
     *        projection; nothing about the projection can go stale.
     *
     * The camera itself reads no engine state: the creator supplies the
     * vertical field of view (radians) and the aspect, and the render_world
     * it attaches to keeps the aspect in step with the drawable through
     * @ref set_aspect_ratio.
     */
    struct ALPHA_API perspective_camera : public camera
    {
        perspective_camera(float field_of_view, float aspect_ratio, float near_clip = 0.1f, float far_clip = 10000.0f);

        /**
         * @brief A new perspective camera on the constructor's terms, made in the engine's
         *        code. Game code makes one this way: one a game module library
         *        made itself may carry the library's copy of its virtual table
         *        (MSVC builds one there), which a reload of the library
         *        refuses to leave behind.
         */
        static std::unique_ptr<perspective_camera>
        create(float field_of_view, float aspect_ratio, float near_clip = 0.1f, float far_clip = 10000.0f);

        const core::math::mat4 get_projection_matrix() const final;

        /** @brief Sets the vertical field of view, in radians. */
        void set_field_of_view(float value);
        /** @brief The vertical field of view, in radians. */
        float get_field_of_view() const noexcept;

        void set_aspect_ratio(float value) final;
        float get_aspect_ratio() const noexcept;

        void set_near_clip(float value);
        float get_near_clip() const noexcept;

        void set_far_clip(float value);
        float get_far_clip() const noexcept;

        /**
         * @brief Whether the view has no far plane (off by default): it then
         *        draws a surface at any distance, and the far clip, which is
         *        kept, does nothing. Reversed depth (view_depth.hpp) loses no
         *        precision by it.
         */
        void set_infinite_far(bool value);
        bool has_infinite_far() const noexcept;

    private:
        float m_field_of_view;
        float m_aspect_ratio;
        float m_near_clip;
        float m_far_clip;
        bool m_infinite_far{false};
    };
} // namespace rendering_engine
