// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include <assets/color.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/materials/ui_material.hpp>
#include <rendering_engine/ui/element.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui_proxy.hpp>

namespace rendering_engine::ui
{
    /**
     * @brief One textured quad for a @ref sprite_batch, in the terms the
     *        ui vertex shader resolves (see @ref ui_vertex).
     *
     * The pivot lands at @c pivot_anchor * drawable + @c pivot_offset;
     * the quad spans @c corner_min .. @c corner_max around it (each an
     * anchor fraction of the drawable plus pixels, the anchor part
     * non-zero only on stretched axes), turned by @c rotation radians
     * clockwise about the pivot. @c uv_min maps to the corner at
     * @c corner_min.
     *
     * With a @c corner_radius or a @c border_width, the quad is cut to the
     * rounded rect @c shape_min .. @c shape_max (placed from the pivot as
     * the corners are; the whole shape, of which the quad may be a part)
     * and a border of @c border_color is drawn inside its outline (see
     * @ref ui_vertex). A @c skew shifts the quad's top edge right of its
     * bottom edge by that many pixels, before the rotation: slanted text.
     *
     * Drawn with the distance-field ui material (text), a quad's
     * @c border_width thickens its glyph, moving the outline out by that
     * much of the field's range (synthetic bold), and a @c border_color
     * with alpha draws the quad's texture as an image instead, tinted by
     * @c color (an icon among text).
     *
     * A @c gradient (rendering_engine/ui/gradient.hpp) draws its fill or its
     * border along the gradient whose ramp is the quad's texture.
     */
    struct sprite_quad
    {
        core::math::vec2 pivot_anchor{0.0f, 0.0f};
        core::math::vec2 pivot_offset{0.0f, 0.0f};
        core::math::vec2 corner_min_anchor{0.0f, 0.0f};
        core::math::vec2 corner_min_offset{0.0f, 0.0f};
        core::math::vec2 corner_max_anchor{0.0f, 0.0f};
        core::math::vec2 corner_max_offset{0.0f, 0.0f};
        float rotation{0.0f};
        core::math::vec2 uv_min{0.0f, 0.0f};
        core::math::vec2 uv_max{1.0f, 1.0f};
        assets::color color{255, 255, 255, 255};
        core::math::vec2 shape_min_anchor{0.0f, 0.0f};
        core::math::vec2 shape_min_offset{0.0f, 0.0f};
        core::math::vec2 shape_max_anchor{0.0f, 0.0f};
        core::math::vec2 shape_max_offset{0.0f, 0.0f};
        float corner_radius{0.0f};
        float border_width{0.0f};
        assets::color border_color{0, 0, 0, 0};
        float skew{0.0f};
        /** @brief The gradient its fill or border is drawn in, its ramp the quad's texture (see @ref ui_vertex). */
        core::math::vec4 gradient{0.0f, 0.0f, 0.0f, 0.0f};
        /**
         * @brief Each corner's own colour in place of @ref color, top-left,
         *        top-right, bottom-right and bottom-left, when
         *        @ref corner_colors is set: a gradient across text.
         */
        std::array<assets::color, 4> corner_color{};
        bool corner_colors{false};
    };

    /**
     * @brief Batched 2D quads for the UI pass: one draw per texture.
     *
     * Quads are queued with @ref add and stay queued until @ref clear, so
     * a batch serves both a retained client that rebuilds its quads only
     * when it changes (@ref label, @ref panel) and an immediate one that
     * clears and refills it every frame. The quads are grouped by texture
     * in first-use order, and @ref capture hands them over in that order;
     * a texture nothing was queued for since the last @ref clear is dropped
     * from the order there. The batch holds only CPU data: the renderer
     * uploads what its UI proxy captured, inside the frame bracket.
     *
     * Draw order: the groups of one batch draw in first-use order and,
     * since the ui pass keeps the proxies' order among draws of one
     * material, an element whose proxy was created later paints over one
     * created earlier. The textures it draws are borrowed: each must stay
     * alive until the quads using it are cleared and captured again.
     */
    struct ALPHA_API sprite_batch : public element
    {
        // @p mat is the ui material the quads draw with (not owned; the
        // renderer's lives until renderer::quit).
        explicit sprite_batch(ui_material* mat);

        /**
         * @brief A new sprite batch on the constructor's terms, made in the engine's
         *        code. Game code makes one this way: one a game module library
         *        made itself may carry the library's copy of its virtual table
         *        (MSVC builds one there), which a reload of the library
         *        refuses to leave behind.
         */
        static std::unique_ptr<sprite_batch> create(ui_material* mat);

        /** @brief Drops every queued quad. */
        void clear();

        /**
         * @brief Queues @p quad sampling @p texture; an invalid handle
         *        samples the material's white texel, i.e. draws the
         *        flat vertex colour. With @p own_group the quad starts a
         *        group of its own, drawn after every quad queued before it,
         *        even one sampling the same texture; later quads of that
         *        texture join it.
         */
        void add(gpu::texture texture, const sprite_quad& quad, bool own_group = false);

        /**
         * @brief Queues a quad covering @p rect in the drawable, sampling
         *        @p uv_min .. @p uv_max of @p texture (invalid: a flat
         *        @p color) modulated by @p color. Only a top-level rect —
         *        one whose parent is the drawable — resolves correctly.
         */
        void add(gpu::texture texture,
                 const layout_rect& rect,
                 const assets::color& color,
                 const core::math::vec2& uv_min = core::math::vec2{0.0f, 0.0f},
                 const core::math::vec2& uv_max = core::math::vec2{1.0f, 1.0f});

        /**
         * @brief Queues a quad of four vertices already resolved (a triangle
         *        repeats its last), sampling @p texture as @ref add does.
         */
        void add_vertices(gpu::texture texture, const std::array<ui_vertex, 4>& vertices, bool own_group = false);

        /** @brief Quads queued, over every texture. */
        std::size_t quad_count() const;

        /** @brief The queued quads, one group per texture in first-use order. */
        ui_element_data capture_quads() override;

        /**
         * @brief The quad covering @p rect in the drawable (a top-level
         *        rect), white and unshaped, with uv 0 to 1; its shape is the
         *        rect itself.
         */
        static sprite_quad quad_for(const layout_rect& rect);

    private:
        ui_quad_group& group_for(gpu::texture texture, bool own_group);

        ui_material* m_material{nullptr};
        std::vector<ui_quad_group> m_groups;
        std::size_t m_quad_count{0};
    };
} // namespace rendering_engine::ui
