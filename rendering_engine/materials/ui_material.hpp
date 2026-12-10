// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>
#include <memory>

#include <assets/color.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>

namespace rendering_engine
{
    // One vertex of the stream the ui material reads
    // (shaders/materials/ui.hlsl). UI space is drawable pixels with
    // (0, 0) at the top-left corner, +x right and +y down, and nothing is
    // baked into a vertex that depends on the drawable's size: the shader
    // resolves each position against the live pixel size from the ui
    // pass's per-frame block, so anchored and stretched elements follow a
    // resize without being re-uploaded.
    //
    // A quad is its pivot plus four corners around it. The pivot lands at
    // @c pivot_anchor * size + pivot_offset (the anchor a fraction of the
    // drawable, the offset in pixels, snapped to whole pixels); each
    // corner sits @c corner_anchor * size + corner_offset from the pivot,
    // turned about it by @c rotation (cos, sin; positive turns clockwise
    // on screen). @c corner_anchor is non-zero only on the stretched axes
    // of a rect whose anchors differ (see @c ui::layout_rect). The
    // fragment is @c texture(uv) * color.
    //
    // A quad of the colour shading may be cut to a rounded rect with a
    // border: the shape's min and max corners sit from the pivot as a
    // corner does (each an anchor fraction plus pixels, before rotation),
    // @c shape is its corner radius and border width in pixels, and the
    // fragment shader measures its distance from the shape's outline, so
    // the corners are rounded and the border drawn at any size, the quad
    // itself being any part of the shape (one of a 9-slice's nine). With
    // both 0 the quad draws as it is.
    struct ui_vertex
    {
        core::math::vec2 pivot_anchor{0.0f, 0.0f};
        core::math::vec2 pivot_offset{0.0f, 0.0f};
        core::math::vec2 corner_anchor{0.0f, 0.0f};
        core::math::vec2 corner_offset{0.0f, 0.0f};
        core::math::vec2 rotation{1.0f, 0.0f};
        core::math::vec2 uv{0.0f, 0.0f};
        assets::color color{255, 255, 255, 255};
        core::math::vec2 shape_min_anchor{0.0f, 0.0f};
        core::math::vec2 shape_min_offset{0.0f, 0.0f};
        core::math::vec2 shape_max_anchor{0.0f, 0.0f};
        core::math::vec2 shape_max_offset{0.0f, 0.0f};
        // x: the corner radius, y: the border width, in pixels.
        core::math::vec2 shape{0.0f, 0.0f};
        assets::color border_color{0, 0, 0, 0};
        // The quad's gradient (rendering_engine/ui/gradient.hpp, gradient_vertex_parameters): x its mode, 0 for none,
        // and the gradient's direction or centre in the rest. Its ramp is the quad's texture.
        core::math::vec4 gradient{0.0f, 0.0f, 0.0f, 0.0f};
    };

    static_assert(sizeof(ui_vertex) == 112, "ui_vertex must be packed vec2s, two RGBA8 colours and a vec4");

    // What a ui material does with the texture it samples.
    enum class ui_shading
    {
        // texture x vertex colour: an image, tinted, or the white texel
        // for a flat colour.
        color,
        // The texture is a page of single-channel signed distance fields
        // (a font's glyph cache): the vertex colour, with the coverage of
        // the field's 0.5 outline, smoothed over one screen pixel, as alpha.
        distance_field,
    };

    // Built-in 2D overlay material. Reads the @ref ui_vertex stream,
    // transforms it with the ui pass's per-frame block (the pixel-space
    // orthographic projection and the drawable size) at slot 0, and
    // writes the shaded texture (see @ref ui_shading) times the vertex
    // colour, straight alpha, depth off. The per-draw bind group at slot
    // 1 carries the one sampled texture: an image or @ref white_texture
    // for a flat colour, or a glyph cache page for distance-field text.
    struct ALPHA_API ui_material : public material
    {
        // Binding of the UiFrame block in the ui pass's per-frame group (set 0).
        static constexpr uint32_t frame_binding = 0;
        // Binding of the sampled texture in the per-draw group (set 1).
        static constexpr uint32_t texture_binding = 1;
        // Binding of the mask's image in the ui pass's per-frame group (set 0); a white texel for no image.
        static constexpr uint32_t mask_binding = 2;

        // @p tmpl is the ui template (see @ref create_template). Creates
        // @ref white_texture on the template's device.
        explicit ui_material(std::shared_ptr<material_template> tmpl);
        ~ui_material() override;

        // The per-frame layout the ui pass creates and binds at slot 0:
        // one uniform buffer at @ref frame_binding, bound at a dynamic offset
        // per mask, and the mask's image at @ref mask_binding.
        static gpu::bind_group_layout_descriptor frame_layout_descriptor();

        // The template the ui materials of one @p shading share, over the
        // ui pass's per-frame layout @p frame_layout (built from
        // @ref frame_layout_descriptor): the same vertex stream and
        // layouts for every shading, a fragment shader of its own.
        static std::shared_ptr<material_template> create_template(gpu::device& device,
                                                                  gpu::bind_group_layout frame_layout,
                                                                  ui_shading shading = ui_shading::color);

        // A 1x1 opaque white texture owned by the material: what an
        // untextured quad samples so texture x colour is the colour.
        gpu::texture white_texture() const;

    private:
        gpu::texture m_white_texture{};
    };
} // namespace rendering_engine
