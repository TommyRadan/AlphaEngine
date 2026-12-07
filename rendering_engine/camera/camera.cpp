// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/camera/camera.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <core/math/math.hpp>
#include <rendering_engine/render_texture.hpp>

namespace
{
    // A basis column shorter than this carries no direction (a zero-scale
    // transform); the view falls back to the identity orientation.
    constexpr float degenerate_length = 1e-6f;
} // namespace

rendering_engine::camera::camera() : m_is_projection_matrix_dirty{true} {}

core::math::mat4 rendering_engine::view_matrix_from_world(const core::math::mat4& world)
{
    // Column-major: columns 0 / 2 are the world-space images of the local
    // +X (forward) and +Z (up) axes, column 3 the translation. Each axis is
    // normalised so a scaled transform (say a camera under a scaled node)
    // does not scale the view. core::math::look_at builds the view-space
    // frame (-Z forward, +Y up) from this world-space frame.
    const core::math::vec3 position{world.m[12], world.m[13], world.m[14]};
    core::math::vec3 forward{world.m[0], world.m[1], world.m[2]};
    core::math::vec3 up{world.m[8], world.m[9], world.m[10]};

    const float forward_length = core::math::length(forward);
    const float up_length = core::math::length(up);
    if (forward_length <= degenerate_length || up_length <= degenerate_length)
    {
        forward = core::math::world_forward;
        up = core::math::world_up;
    }
    else
    {
        forward /= forward_length;
        up /= up_length;
    }

    return core::math::look_at(position, position + forward, core::math::reference_up(forward, up));
}

void rendering_engine::camera::invalidate_projection_matrix()
{
    m_is_projection_matrix_dirty = true;
}

void rendering_engine::camera::set_enabled(bool enabled) noexcept
{
    m_enabled = enabled;
}

bool rendering_engine::camera::is_enabled() const noexcept
{
    return m_enabled;
}

void rendering_engine::camera::set_priority(int priority) noexcept
{
    m_priority = priority;
}

int rendering_engine::camera::get_priority() const noexcept
{
    return m_priority;
}

void rendering_engine::camera::set_main(bool main) noexcept
{
    m_main = main;
}

bool rendering_engine::camera::is_main() const noexcept
{
    return m_main;
}

void rendering_engine::camera::set_culling_mask(uint32_t mask) noexcept
{
    m_culling_mask = mask;
}

uint32_t rendering_engine::camera::culling_mask() const noexcept
{
    return m_culling_mask;
}

void rendering_engine::camera::set_target(std::shared_ptr<render_texture> target) noexcept
{
    m_target = std::move(target);
}

const std::shared_ptr<rendering_engine::render_texture>& rendering_engine::camera::target() const noexcept
{
    return m_target;
}

void rendering_engine::camera::set_viewport(const camera_viewport& viewport) noexcept
{
    m_viewport = viewport;
}

const rendering_engine::camera_viewport& rendering_engine::camera::viewport() const noexcept
{
    return m_viewport;
}

void rendering_engine::camera::set_render_scale(float scale) noexcept
{
    m_render_scale = std::clamp(scale, 0.0f, 1.0f);
}

float rendering_engine::camera::render_scale() const noexcept
{
    return m_render_scale;
}

void rendering_engine::camera::set_ambient_occlusion(const std::optional<ambient_occlusion_settings>& settings) noexcept
{
    m_ambient_occlusion = settings;
}

const std::optional<rendering_engine::ambient_occlusion_settings>&
rendering_engine::camera::ambient_occlusion() const noexcept
{
    return m_ambient_occlusion;
}

void rendering_engine::camera::set_lens(const lens_settings& lens) noexcept
{
    // A NaN keeps the field's current value rather than reaching the blur.
    const auto held = [](float value, float current, float low, float high)
    { return std::isnan(value) ? current : std::clamp(value, low, high); };
    m_lens.depth_of_field = lens.depth_of_field;
    m_lens.focus_distance = held(lens.focus_distance,
                                 m_lens.focus_distance,
                                 lens_settings::min_focus_distance,
                                 lens_settings::max_focus_distance);
    m_lens.aperture = held(lens.aperture, m_lens.aperture, lens_settings::min_aperture, lens_settings::max_aperture);
    m_lens.focal_length =
        held(lens.focal_length, m_lens.focal_length, lens_settings::min_focal_length, lens_settings::max_focal_length);
    m_lens.blade_count = std::clamp(lens.blade_count, 0, lens_settings::max_blade_count);
    m_lens.blade_rotation = std::isfinite(lens.blade_rotation) ? lens.blade_rotation : m_lens.blade_rotation;
    m_lens.lens_flare = held(lens.lens_flare, m_lens.lens_flare, 0.0f, lens_settings::max_lens_flare);
    m_lens.chromatic_aberration =
        held(lens.chromatic_aberration, m_lens.chromatic_aberration, 0.0f, lens_settings::max_chromatic_aberration);
    m_lens.vignette = held(lens.vignette, m_lens.vignette, 0.0f, 1.0f);
    m_lens.film_grain = held(lens.film_grain, m_lens.film_grain, 0.0f, 1.0f);
    m_lens.sharpen = held(lens.sharpen, m_lens.sharpen, 0.0f, 1.0f);
}

const rendering_engine::lens_settings& rendering_engine::camera::lens() const noexcept
{
    return m_lens;
}

float rendering_engine::camera::output_aspect(float drawable_aspect) const noexcept
{
    const float target_aspect = m_target != nullptr
                                    ? static_cast<float>(m_target->width()) / static_cast<float>(m_target->height())
                                    : drawable_aspect;
    if (m_viewport.height <= 0.0f || m_viewport.width <= 0.0f)
    {
        return target_aspect;
    }
    return target_aspect * m_viewport.width / m_viewport.height;
}
