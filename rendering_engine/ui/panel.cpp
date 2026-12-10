// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/panel.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <vector>

#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/resources/texture_formats.hpp>
#include <rendering_engine/ui/gradient.hpp>
#include <rendering_engine/ui/shadow.hpp>
#include <rendering_engine/ui/shape.hpp>

rendering_engine::ui::panel::panel(gpu::device& device, ui_material* mat, const core::math::vec2& size)
    : m_device{&device}, m_batch{mat},
      m_rect{layout_rect::anchored(anchor::top_left, anchor::top_left, core::math::vec2{0.0f, 0.0f}, size)}
{
}

rendering_engine::ui::panel::~panel()
{
    release_owned_texture();
    for (gpu::texture* ramp : {&m_background_ramp, &m_border_ramp})
    {
        if (ramp->valid())
        {
            m_device->destroy(*ramp);
        }
    }
}

void rendering_engine::ui::panel::set_ramp(gpu::texture& ramp,
                                           std::optional<style_gradient>& held,
                                           const std::optional<style_gradient>& gradient)
{
    if (held == gradient)
    {
        return;
    }
    held = gradient;
    // As for an image, the device defers the release past any frame still reading the old ramp.
    if (ramp.valid())
    {
        m_device->destroy(ramp);
        ramp = {};
    }
    if (gradient)
    {
        const std::vector<assets::color> texels = bake_gradient_ramp(*gradient);
        gpu::texture_descriptor descriptor{};
        descriptor.dimension = gpu::texture_dimension::d2;
        // The ramp's bytes are drawn as a flat colour's are, as UI images are: no decode.
        descriptor.format = rgba8_format(assets::color_space::linear);
        descriptor.width = static_cast<std::uint32_t>(texels.size());
        descriptor.height = 1;
        descriptor.mipmaps = false;
        descriptor.min_filter = gpu::filter_mode::linear;
        descriptor.mag_filter = gpu::filter_mode::linear;
        descriptor.address_u = gpu::address_mode::clamp_edge;
        descriptor.address_v = gpu::address_mode::clamp_edge;
        descriptor.address_w = gpu::address_mode::clamp_edge;
        ramp = m_device->create_texture(descriptor);
        m_device->write_texture(ramp, texels.data(), texels.size() * sizeof(assets::color));
    }
    m_dirty = true;
    changed();
}

void rendering_engine::ui::panel::set_background_gradient(const std::optional<style_gradient>& gradient)
{
    set_ramp(m_background_ramp, m_background_gradient, gradient);
}

void rendering_engine::ui::panel::set_border_gradient(const std::optional<style_gradient>& gradient)
{
    set_ramp(m_border_ramp, m_border_gradient, gradient);
}

void rendering_engine::ui::panel::set_box_shadows(std::vector<style_shadow> shadows)
{
    if (shadows == m_box_shadows)
    {
        return;
    }
    m_box_shadows = std::move(shadows);
    m_dirty = true;
    changed();
}

const std::vector<rendering_engine::ui::style_shadow>& rendering_engine::ui::panel::get_box_shadows() const
{
    return m_box_shadows;
}

void rendering_engine::ui::panel::set_shape(const style_shape& shape)
{
    if (shape == m_shape)
    {
        return;
    }
    m_shape = shape;
    m_dirty = true;
    changed();
}

const rendering_engine::ui::style_shape& rendering_engine::ui::panel::get_shape() const
{
    return m_shape;
}

void rendering_engine::ui::panel::set_backdrop_blur(float blur)
{
    blur = std::max(blur, 0.0f);
    if (blur == m_backdrop_blur)
    {
        return;
    }
    m_backdrop_blur = blur;
    m_dirty = true;
    changed();
}

float rendering_engine::ui::panel::get_backdrop_blur() const
{
    return m_backdrop_blur;
}

void rendering_engine::ui::panel::release_owned_texture()
{
    if (m_owns_texture && m_texture.valid())
    {
        m_device->destroy(m_texture);
    }
    m_texture = {};
    m_owns_texture = false;
}

void rendering_engine::ui::panel::set_color(const assets::color& color)
{
    m_color = color;
    m_dirty = true;
    changed();
}

const assets::color& rendering_engine::ui::panel::get_color() const
{
    return m_color;
}

void rendering_engine::ui::panel::set_image(const assets::image& image, assets::color_space space)
{
    // The proxy still names the old texture until the next extraction
    // captures the quad again; no frame is drawn in between, and the
    // device defers the release past any frame still reading it.
    release_owned_texture();

    gpu::texture_descriptor descriptor{};
    descriptor.dimension = gpu::texture_dimension::d2;
    descriptor.format = rgba8_format(space);
    descriptor.width = image.get_width();
    descriptor.height = image.get_height();
    descriptor.mipmaps = true;
    descriptor.min_filter = gpu::filter_mode::linear;
    descriptor.mag_filter = gpu::filter_mode::linear;
    descriptor.address_u = gpu::address_mode::clamp_edge;
    descriptor.address_v = gpu::address_mode::clamp_edge;
    descriptor.address_w = gpu::address_mode::clamp_edge;

    auto& gpu = *m_device;
    m_texture = gpu.create_texture(descriptor);
    const std::size_t pixel_bytes = static_cast<std::size_t>(image.get_width()) *
                                    static_cast<std::size_t>(image.get_height()) * sizeof(assets::color);
    gpu.write_texture(m_texture, image.get_pixels(), pixel_bytes);
    gpu.generate_mipmaps(m_texture);
    m_owns_texture = true;
    m_image_size = core::math::vec2{static_cast<float>(image.get_width()), static_cast<float>(image.get_height())};
    m_uv_min = core::math::vec2{0.0f, 0.0f};
    m_uv_max = core::math::vec2{1.0f, 1.0f};
    m_dirty = true;
    changed();
}

void rendering_engine::ui::panel::set_texture(gpu::texture texture,
                                              const core::math::vec2& uv_min,
                                              const core::math::vec2& uv_max)
{
    release_owned_texture();
    m_texture = texture;
    m_uv_min = uv_min;
    m_uv_max = uv_max;
    m_dirty = true;
    changed();
}

void rendering_engine::ui::panel::set_background(const std::optional<assets::color>& color)
{
    m_background = color;
    m_dirty = true;
    changed();
}

const std::optional<assets::color>& rendering_engine::ui::panel::get_background() const
{
    return m_background;
}

void rendering_engine::ui::panel::set_corner_radius(float radius)
{
    m_corner_radius = radius > 0.0f ? radius : 0.0f;
    m_dirty = true;
    changed();
}

float rendering_engine::ui::panel::get_corner_radius() const
{
    return m_corner_radius;
}

void rendering_engine::ui::panel::set_border(float width, const assets::color& color)
{
    m_border_width = width > 0.0f ? width : 0.0f;
    m_border_color = color;
    m_dirty = true;
    changed();
}

float rendering_engine::ui::panel::get_border_width() const
{
    return m_border_width;
}

const assets::color& rendering_engine::ui::panel::get_border_color() const
{
    return m_border_color;
}

void rendering_engine::ui::panel::set_slice(const box_sides& slice, const core::math::vec2& image_size)
{
    m_slice = slice;
    m_image_size = image_size;
    m_dirty = true;
    changed();
}

const rendering_engine::ui::box_sides& rendering_engine::ui::panel::get_slice() const
{
    return m_slice;
}

const rendering_engine::ui::layout_rect& rendering_engine::ui::panel::get_rect() const
{
    return m_rect;
}

void rendering_engine::ui::panel::set_rect(const layout_rect& rect)
{
    m_rect = rect;
    m_dirty = true;
    changed();
}

void rendering_engine::ui::panel::set_position(const core::math::vec2& position)
{
    m_rect.position = position;
    m_dirty = true;
    changed();
}

void rendering_engine::ui::panel::set_size(const core::math::vec2& size)
{
    m_rect.size = size;
    m_dirty = true;
    changed();
}

void rendering_engine::ui::panel::set_anchor(const core::math::vec2& anchor)
{
    m_rect.anchor_min = anchor;
    m_rect.anchor_max = anchor;
    m_dirty = true;
    changed();
}

void rendering_engine::ui::panel::set_pivot(const core::math::vec2& pivot)
{
    m_rect.pivot = pivot;
    m_dirty = true;
    changed();
}

void rendering_engine::ui::panel::set_rotation(float radians)
{
    m_rect.rotation = radians;
    m_dirty = true;
    changed();
}

bool rendering_engine::ui::panel::contains(const rect& drawable, const core::math::vec2& point) const
{
    return m_rect.contains(drawable, point) && clip_contains(drawable, point);
}

rendering_engine::ui_element_data rendering_engine::ui::panel::capture_quads()
{
    if (m_dirty)
    {
        m_batch.clear();
        sprite_quad base = sprite_batch::quad_for(m_rect);
        base.corner_radius = m_corner_radius;
        if (m_shape.kind != style_shape::shape_kind::none)
        {
            add_shape(base);
            m_dirty = false;
            return m_batch.capture();
        }
        const bool border_gradient = m_border_ramp.valid() && m_border_width > 0.0f;
        add_shadows(base, false);
        if (!m_texture.valid())
        {
            // A gradient fill draws over the background colour, if the panel has one.
            if (m_background_ramp.valid() && m_background)
            {
                sprite_quad under = base;
                under.color = *m_background;
                m_batch.add(gpu::texture{}, under);
            }
            sprite_quad fill = base;
            fill.color = m_color;
            if (!border_gradient)
            {
                fill.border_width = m_border_width;
                fill.border_color = m_border_color;
            }
            if (m_background_ramp.valid())
            {
                fill.gradient = gradient_vertex_parameters(*m_background_gradient, false);
                m_batch.add(m_background_ramp, fill, true);
            }
            else
            {
                m_batch.add(gpu::texture{}, fill);
            }
            add_shadows(base, true);
        }
        else
        {
            if (m_background)
            {
                sprite_quad fill = base;
                fill.color = *m_background;
                m_batch.add(gpu::texture{}, fill);
            }
            add_image(base);
            add_shadows(base, true);
            if (m_border_width > 0.0f && !border_gradient)
            {
                // The border over the image: a transparent quad of the panel's shape, in a group drawn last.
                sprite_quad border = base;
                border.color = assets::color{0, 0, 0, 0};
                border.border_width = m_border_width;
                border.border_color = m_border_color;
                m_batch.add(gpu::texture{}, border, true);
            }
        }
        if (border_gradient)
        {
            // The border along its gradient, over everything else: a transparent quad of the panel's shape.
            sprite_quad border = base;
            border.color = assets::color{0, 0, 0, 0};
            border.border_width = m_border_width;
            border.border_color = m_border_color;
            border.gradient = gradient_vertex_parameters(*m_border_gradient, true);
            m_batch.add(m_border_ramp, border, true);
        }
        m_dirty = false;
    }
    ui_element_data data = m_batch.capture();
    if (m_backdrop_blur > 0.0f)
    {
        ui_backdrop backdrop;
        backdrop.rect = m_rect.as_clip();
        backdrop.radius = m_corner_radius;
        backdrop.blur = m_backdrop_blur;
        data.backdrop = backdrop;
    }
    return data;
}

void rendering_engine::ui::panel::add_shadows(const sprite_quad& base, bool inset)
{
    bool first = true;
    for (auto shadow = m_box_shadows.rbegin(); shadow != m_box_shadows.rend(); ++shadow)
    {
        if (shadow->inset != inset || shadow->color.a == 0)
        {
            continue;
        }
        sprite_quad quad = base;
        quad.color = shadow->color;
        quad.border_width = shadow->spread;
        quad.gradient = shadow_vertex_parameters(*shadow);
        if (inset)
        {
            // Cut to the padding box, inside the border.
            const float border = std::min(m_border_width, std::min(m_rect.size.x, m_rect.size.y) * 0.5f);
            quad.shape_min_offset += core::math::vec2{border, border};
            quad.shape_max_offset -= core::math::vec2{border, border};
            quad.corner_radius = std::max(m_corner_radius - border, 0.0f);
        }
        else
        {
            // The quad reaches as far as the blurred shadow does past the box.
            const float reach = shadow_reach(*shadow);
            quad.corner_min_offset -= core::math::vec2{reach, reach};
            quad.corner_max_offset += core::math::vec2{reach, reach};
        }
        // Inset shadows draw over the fill in a group of their own.
        m_batch.add(gpu::texture{}, quad, inset && first);
        first = false;
    }
}

void rendering_engine::ui::panel::add_shape(const sprite_quad& base)
{
    // Tessellated at the panel's pixel size; on an axis that stretches with the drawable each vertex keeps its
    // share of the box, so the shape stretches with it.
    const core::math::vec2 size{std::max(m_rect.size.x, 1.0f), std::max(m_rect.size.y, 1.0f)};
    shape_paint paint;
    paint.fill = m_color;
    paint.stroke = m_border_color;
    paint.stroke_width = m_border_width;
    paint.corner_radius = m_corner_radius;
    const shape_mesh mesh = tessellate_shape(m_shape, size, paint);
    const core::math::vec2 span = m_rect.anchor_max - m_rect.anchor_min;
    const core::math::vec2 rotation{std::cos(m_rect.rotation), std::sin(m_rect.rotation)};
    const auto vertex_of = [&](const shape_vertex& source)
    {
        const core::math::vec2 share = source.position / size;
        ui_vertex vertex{};
        vertex.pivot_anchor = base.pivot_anchor;
        vertex.pivot_offset = base.pivot_offset;
        vertex.corner_anchor = (share - m_rect.pivot) * span;
        vertex.corner_offset = (share - m_rect.pivot) * m_rect.size;
        vertex.rotation = rotation;
        vertex.uv = core::math::vec2{0.5f, 0.5f};
        vertex.color = source.color;
        return vertex;
    };
    for (std::size_t index = 0; index + 2 < mesh.indices.size(); index += 3)
    {
        const ui_vertex a = vertex_of(mesh.vertices[mesh.indices[index]]);
        const ui_vertex b = vertex_of(mesh.vertices[mesh.indices[index + 1]]);
        const ui_vertex c = vertex_of(mesh.vertices[mesh.indices[index + 2]]);
        // A triangle as a quad whose last corner repeats its third: the second half of the quad has no area.
        m_batch.add_vertices(gpu::texture{}, {a, b, c, c});
    }
}

void rendering_engine::ui::panel::add_image(const sprite_quad& base)
{
    const bool sliced = m_slice != box_sides{} && m_image_size.x > 0.0f && m_image_size.y > 0.0f;
    if (!sliced)
    {
        sprite_quad image = base;
        image.uv_min = m_uv_min;
        image.uv_max = m_uv_max;
        image.color = m_color;
        m_batch.add(m_texture, image, true);
        return;
    }
    // Each axis cut at the slice's borders: the pixel offsets moved in from either edge, the uvs by the same
    // pixels of the image.
    const std::array<float, 4> offsets_x{0.0f, m_slice.left, -m_slice.right, 0.0f};
    const std::array<float, 4> offsets_y{0.0f, m_slice.top, -m_slice.bottom, 0.0f};
    const std::array<float, 4> fractions_x{
        0.0f, m_slice.left / m_image_size.x, 1.0f - m_slice.right / m_image_size.x, 1.0f};
    const std::array<float, 4> fractions_y{
        0.0f, m_slice.top / m_image_size.y, 1.0f - m_slice.bottom / m_image_size.y, 1.0f};
    const std::array<float, 4> widths_x{m_slice.left, 1.0f, m_slice.right, 0.0f};
    const std::array<float, 4> widths_y{m_slice.top, 1.0f, m_slice.bottom, 0.0f};
    bool first = true;
    for (std::size_t row = 0; row < 3; ++row)
    {
        for (std::size_t column = 0; column < 3; ++column)
        {
            if (widths_x[column] <= 0.0f || widths_y[row] <= 0.0f)
            {
                continue;
            }
            sprite_quad cell = base;
            // An edge at index 0 or 1 hangs off the min corner, at 2 or 3 off the max corner.
            const auto place = [&](std::size_t edge, bool vertical, core::math::vec2& anchor, core::math::vec2& offset)
            {
                const bool from_max = edge >= 2;
                const core::math::vec2& source_anchor = from_max ? base.corner_max_anchor : base.corner_min_anchor;
                const core::math::vec2& source_offset = from_max ? base.corner_max_offset : base.corner_min_offset;
                if (vertical)
                {
                    anchor.y = source_anchor.y;
                    offset.y = source_offset.y + offsets_y[edge];
                }
                else
                {
                    anchor.x = source_anchor.x;
                    offset.x = source_offset.x + offsets_x[edge];
                }
            };
            place(column, false, cell.corner_min_anchor, cell.corner_min_offset);
            place(column + 1, false, cell.corner_max_anchor, cell.corner_max_offset);
            place(row, true, cell.corner_min_anchor, cell.corner_min_offset);
            place(row + 1, true, cell.corner_max_anchor, cell.corner_max_offset);
            const core::math::vec2 uv_span = m_uv_max - m_uv_min;
            cell.uv_min = m_uv_min + core::math::vec2{fractions_x[column], fractions_y[row]} * uv_span;
            cell.uv_max = m_uv_min + core::math::vec2{fractions_x[column + 1], fractions_y[row + 1]} * uv_span;
            cell.color = m_color;
            m_batch.add(m_texture, cell, first);
            first = false;
        }
    }
}

std::unique_ptr<rendering_engine::ui::panel>
rendering_engine::ui::panel::create(gpu::device& device, ui_material* mat, const core::math::vec2& size)
{
    return std::make_unique<panel>(device, mat, size);
}
