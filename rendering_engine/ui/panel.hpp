// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <memory>
#include <optional>
#include <vector>

#include <assets/color.hpp>
#include <assets/image.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/ui/element.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/sprite_batch.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }

    struct ui_material;
} // namespace rendering_engine

namespace rendering_engine::ui
{
    /**
     * @brief A rectangle of UI: a flat colour, an image, or an image tinted
     *        by a colour, placed by a @ref layout_rect in the drawable.
     *
     * A single quad on its own @ref sprite_batch, so one draw. The quad is
     * rebuilt on the CPU when a setter changes it and its pixel position is
     * resolved in the vertex shader, so moving, recolouring and resizing
     * the window all just work. It starts pinned to the drawable's
     * top-left corner, pivot top-left, @p size pixels large, drawing
     * opaque white. A @c runtime::ui_element_component draws it.
     *
     * Its corners may be rounded (@ref set_corner_radius) and a border
     * drawn inside its edge (@ref set_border), both cut by the ui shader
     * from the distance to the panel's outline. A textured panel may sit
     * on a flat fill (@ref set_background) and draw its image as a 9-slice
     * (@ref set_slice): nine quads whose corners keep the image's pixels
     * and whose edges and middle stretch, clipped to the rounded outline,
     * the border drawn over the image. Every quad is in the panel's one
     * batch, a draw per group of them.
     */
    struct ALPHA_API panel : public element
    {
        // @p mat is the ui material (not owned); a texture @ref set_image
        // uploads lives on @p device.
        panel(gpu::device& device, ui_material* mat, const core::math::vec2& size);

        /**
         * @brief A new panel on the constructor's terms, made in the engine's
         *        code. Game code makes one this way: one a game module library
         *        made itself may carry the library's copy of its virtual table
         *        (MSVC builds one there), which a reload of the library
         *        refuses to leave behind.
         */
        static std::unique_ptr<panel> create(gpu::device& device, ui_material* mat, const core::math::vec2& size);

        ~panel() override;

        panel(const panel&) = delete;
        panel& operator=(const panel&) = delete;

        /** @brief The colour the texture is multiplied by (the whole fill when there is none). */
        void set_color(const assets::color& color);
        const assets::color& get_color() const;

        // Upload @p image as the panel's own texture, replacing any
        // earlier one. @p space selects the RGBA8 format
        // (@ref rgba8_format). The default is @c linear — i.e. no
        // decode — because the UI pass composites straight onto the LDR
        // swapchain with no encode step, so an image must reach the
        // framebuffer with the bytes it was authored with.
        void set_image(const assets::image& image, assets::color_space space = assets::color_space::linear);

        // Draw @p uv_min .. @p uv_max of a texture the caller owns (a
        // texture asset, a font atlas) instead; it must outlive its use
        // here. An invalid handle goes back to the flat colour. Releases
        // a texture an earlier @ref set_image uploaded.
        void set_texture(gpu::texture texture,
                         const core::math::vec2& uv_min = core::math::vec2{0.0f, 0.0f},
                         const core::math::vec2& uv_max = core::math::vec2{1.0f, 1.0f});

        /**
         * @brief The flat colour drawn under a textured panel's image;
         *        nothing for none. A panel without a texture is filled
         *        with @ref set_color instead.
         */
        void set_background(const std::optional<assets::color>& color);
        const std::optional<assets::color>& get_background() const;

        /** @brief The radius of the panel's rounded corners, in pixels; 0 for square ones. */
        void set_corner_radius(float radius);
        float get_corner_radius() const;

        /** @brief A border @p width pixels wide inside the panel's outline, in @p color; 0 for none. */
        void set_border(float width, const assets::color& color);
        float get_border_width() const;
        const assets::color& get_border_color() const;

        /**
         * @brief Fills the panel along @p gradient (rendering_engine/ui/gradient.hpp)
         *        in place of a flat colour, tinted by the panel's colour,
         *        over its background colour if it has one; nothing for a
         *        flat fill. The panel uploads the gradient's ramp itself.
         */
        void set_background_gradient(const std::optional<style_gradient>& gradient);

        /** @brief Draws the border along @p gradient, tinted by its colour, in place of a flat colour. */
        void set_border_gradient(const std::optional<style_gradient>& gradient);

        /**
         * @brief Casts @p shadows (rendering_engine/ui/shadow.hpp), their
         *        lengths in pixels, the first on top: an outer one under
         *        the panel and cut away under it, an inset one inside its
         *        border, over its fill and image.
         */
        void set_box_shadows(std::vector<style_shadow> shadows);
        const std::vector<style_shadow>& get_box_shadows() const;

        /**
         * @brief Draws @p shape (rendering_engine/ui/shape.hpp) in place of
         *        the panel's box, tessellated at its size: filled with the
         *        panel's colour and stroked with its border's colour and
         *        width, its corner radius a rect's. A shape of kind @c none
         *        draws the box as before.
         */
        void set_shape(const style_shape& shape);
        const style_shape& get_shape() const;

        /**
         * @brief Blurs what lies behind the panel, the scene and the UI
         *        drawn before it, by a Gaussian of @p blur pixels' deviation
         *        and draws it in the panel's rounded rect under its fill
         *        (rendering_engine/passes/ui_backdrop.hpp); 0 for none.
         */
        void set_backdrop_blur(float blur);
        float get_backdrop_blur() const;

        /**
         * @brief Draws the texture as a 9-slice: @p slice is the width of
         *        each border in pixels of both the image, which is
         *        @p image_size pixels large, and the panel; all zero draws
         *        the image stretched whole.
         */
        void set_slice(const box_sides& slice, const core::math::vec2& image_size);
        const box_sides& get_slice() const;

        /** @brief The panel's placement; see @ref layout_rect. */
        const layout_rect& get_rect() const;
        void set_rect(const layout_rect& rect);

        // Field-wise setters over @ref set_rect. @ref set_anchor pins
        // both anchors to @p anchor; use @ref set_rect with
        // @ref layout_rect::stretched for a panel that stretches.
        void set_position(const core::math::vec2& position);
        void set_size(const core::math::vec2& size);
        void set_anchor(const core::math::vec2& anchor);
        void set_pivot(const core::math::vec2& pivot);
        void set_rotation(float radians);

        /**
         * @brief Hit test against @p drawable, the rect the panel is placed
         *        in (see @ref drawable_rect): whether @p point, in UI
         *        pixels (a mouse position goes through @ref window_to_pixels
         *        first), lies on the panel.
         */
        bool contains(const rect& drawable, const core::math::vec2& point) const;

        /** @brief The panel's quad, rebuilt first if a setter changed it. */
        ui_element_data capture_quads() override;

    private:
        void release_owned_texture();
        // Uploads @p gradient's ramp into @p ramp, releasing the one it held, or only releases it for none.
        void set_ramp(gpu::texture& ramp,
                      std::optional<style_gradient>& held,
                      const std::optional<style_gradient>& gradient);
        // Queues the image's quads: one stretched over the panel, or nine of a 9-slice.
        void add_image(const sprite_quad& base);
        // Queues a quad of each shadow, outer or inset as @p inset says, the last of the list first.
        void add_shadows(const sprite_quad& base, bool inset);
        // Queues the shape's triangles.
        void add_shape(const sprite_quad& base);

        // The device the texture @ref set_image uploads is created on and
        // released through; it outlives the panel.
        gpu::device* m_device{nullptr};
        sprite_batch m_batch;
        layout_rect m_rect;
        assets::color m_color{255, 255, 255, 255};
        gpu::texture m_texture{};
        core::math::vec2 m_uv_min{0.0f, 0.0f};
        core::math::vec2 m_uv_max{1.0f, 1.0f};
        // Whether m_texture came from set_image and is freed here.
        bool m_owns_texture{false};
        std::optional<assets::color> m_background;
        float m_corner_radius{0.0f};
        float m_border_width{0.0f};
        assets::color m_border_color{0, 0, 0, 0};
        std::optional<style_gradient> m_background_gradient;
        std::optional<style_gradient> m_border_gradient;
        // The gradients' ramps, uploaded and freed here.
        gpu::texture m_background_ramp{};
        gpu::texture m_border_ramp{};
        std::vector<style_shadow> m_box_shadows;
        style_shape m_shape;
        float m_backdrop_blur{0.0f};
        box_sides m_slice;
        core::math::vec2 m_image_size{0.0f, 0.0f};
        // Whether the batch's quad is out of date.
        bool m_dirty{true};
    };
} // namespace rendering_engine::ui
