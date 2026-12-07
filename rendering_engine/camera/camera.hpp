// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>
#include <memory>
#include <optional>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/camera/lens_settings.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    class render_texture;

    /**
     * @brief A camera's lens and its rank among cameras: the projection, the
     *        layers it renders, and its enabled flag, priority and main tag.
     *
     * The settings of a viewpoint, not the viewpoint itself: a camera carries
     * no pose and knows no world. Its owner (a runtime::camera_component)
     * keeps a @ref camera_proxy in a @ref render_world, places it from its
     * node — the camera looks along its world +X with +Z up, the engine's
     * world convention (core/math/math.hpp), so the view comes from
     * @ref view_matrix_from_world — and copies these settings into it before
     * each frame. The projection is cached until one of the subclass setters
     * invalidates it.
     *
     * Arbitration: among the enabled cameras of a world the highest priority
     * renders; a priority tie goes to the camera tagged main, then to the one
     * whose proxy was created last (@ref render_world::active_camera). The
     * renderer picks the winner once per frame, so disabling it (or dropping
     * its proxy) promotes the next. Non-copyable, so its projection cache and
     * settings have one owner.
     */
    struct ALPHA_API camera
    {
        camera();
        virtual ~camera() = default;

        camera(const camera&) = delete;
        camera& operator=(const camera&) = delete;

        /** @brief Marks the cached projection stale; the subclass setters call this. */
        void invalidate_projection_matrix();
        virtual const core::math::mat4 get_projection_matrix() const = 0;

        // Follows the drawable's width / height. The camera's owner hands it
        // the aspect its render_world reports (@ref render_world::drawable_aspect)
        // when the camera joins the world and again whenever the renderer
        // reports a new drawable size (init, resize), so a resize does not
        // stretch the image. Cameras whose projection has no aspect
        // (orthographic magnifications) ignore it.
        virtual void set_aspect_ratio(float aspect_ratio)
        {
            (void)aspect_ratio;
        }

        /**
         * @brief A disabled camera stays in its world but never renders.
         *        Cameras start enabled; @c camera_component follows its
         *        node's active state with this.
         */
        void set_enabled(bool enabled) noexcept;
        bool is_enabled() const noexcept;

        /** @brief Higher renders first; the default is 0. */
        void set_priority(int priority) noexcept;
        int get_priority() const noexcept;

        /**
         * @brief Tags the camera as the main one: it wins priority ties and is
         *        what @ref render_world::main_camera returns. Off by default.
         */
        void set_main(bool main) noexcept;
        bool is_main() const noexcept;

        /**
         * @brief Layer bits this camera renders. The scene pass skips a
         *        mesh proxy whenever @c (mesh_description::layer_mask &
         *        culling_mask()) == 0, the same way it skips one wholly
         *        outside the frustum. Defaults to @ref layer_all, so a
         *        fresh camera renders every layer, including the editor
         *        one (@ref layer_editor) the debug geometry uses; clear
         *        that bit to hide it from a gameplay camera.
         */
        void set_culling_mask(uint32_t mask) noexcept;
        uint32_t culling_mask() const noexcept;

        /**
         * @brief Where the camera renders: into @p target, a render texture
         *        a material can sample, or, for null (the default), into the
         *        swapchain. A camera with a target renders a view of its own
         *        every frame it is enabled, ahead of the views on the
         *        swapchain, whatever camera wins the main view; the camera
         *        keeps the texture alive.
         */
        void set_target(std::shared_ptr<render_texture> target) noexcept;
        const std::shared_ptr<render_texture>& target() const noexcept;

        /**
         * @brief The rectangle of the target (or the swapchain) the camera
         *        draws into, as fractions of its size from its top-left
         *        corner; the whole target by default. A camera drawing into
         *        part of the swapchain renders a view of its own, as split
         *        screen does, on top of the main view.
         */
        void set_viewport(const camera_viewport& viewport) noexcept;
        const camera_viewport& viewport() const noexcept;

        /**
         * @brief The scene's size against the camera's output size, in
         *        (0, 1], or 0 (the default) for the renderer's
         *        (graphics_settings::render_scale).
         */
        void set_render_scale(float scale) noexcept;
        float render_scale() const noexcept;

        /**
         * @brief The ambient occlusion the camera's view is shaded with, in
         *        place of the renderer's (@c post_settings::ambient_occlusion),
         *        or empty (the default) for the renderer's.
         */
        void set_ambient_occlusion(const std::optional<ambient_occlusion_settings>& settings) noexcept;
        const std::optional<ambient_occlusion_settings>& ambient_occlusion() const noexcept;

        /**
         * @brief The camera's lens: its focus, aperture and focal length,
         *        whether its view blurs what lies off its focus, and the lens
         *        and film effects drawn over its image (see
         *        @ref lens_settings). Each field is held to its range: the
         *        aperture to [@c lens_settings::min_aperture,
         *        @c lens_settings::max_aperture], the focal length to
         *        [@c lens_settings::min_focal_length,
         *        @c lens_settings::max_focal_length], the focus distance to
         *        [@c lens_settings::min_focus_distance,
         *        @c lens_settings::max_focus_distance], the blades to
         *        [0, @c lens_settings::max_blade_count], the lens flare to
         *        [0, @c lens_settings::max_lens_flare], the chromatic
         *        aberration to [0, @c lens_settings::max_chromatic_aberration]
         *        and the vignette, the film grain and the sharpening to
         *        [0, 1]; a value that is not a number (an infinite rotation
         *        included) keeps the field's current one.
         */
        void set_lens(const lens_settings& lens) noexcept;
        const lens_settings& lens() const noexcept;

        /**
         * @brief The aspect ratio of the camera's image: its target's (or,
         *        for the swapchain, @p drawable_aspect) times the shape of
         *        its viewport.
         */
        float output_aspect(float drawable_aspect) const noexcept;

    protected:
        mutable core::math::mat4 m_projection;
        mutable bool m_is_projection_matrix_dirty;

    private:
        bool m_enabled{true};
        bool m_main{false};
        int m_priority{0};
        uint32_t m_culling_mask{layer_all};
        std::shared_ptr<render_texture> m_target;
        camera_viewport m_viewport{};
        float m_render_scale{0.0f};
        std::optional<ambient_occlusion_settings> m_ambient_occlusion{};
        lens_settings m_lens{};
    };

    /**
     * @brief World-to-view matrix of a camera whose world matrix is @p world:
     *        its translation is the eye, its +X column the forward and its
     *        +Z column the up (each normalised, so the matrix's scale does
     *        not distort the view). A degenerate (zero-scale) column falls
     *        back to the identity orientation rather than producing NaNs.
     */
    ALPHA_API core::math::mat4 view_matrix_from_world(const core::math::mat4& world);
} // namespace rendering_engine
