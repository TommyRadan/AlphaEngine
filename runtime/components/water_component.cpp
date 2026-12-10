// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/water_component.hpp>

#include <cmath>
#include <utility>

#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <core/time.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderer.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>

namespace
{
    namespace math = core::math;

    // The point the ocean is drawn around: the active camera's eye, or,
    // with no camera, the water's origin.
    math::vec3 viewer_of(const rendering_engine::render_world& world, const math::mat4& water_world)
    {
        if (const rendering_engine::camera_proxy* camera = world.camera(world.active_camera()))
        {
            const float* m = camera->world.data();
            return math::vec3{m[12], m[13], m[14]};
        }
        const float* m = water_world.data();
        return math::vec3{m[12], m[13], m[14]};
    }
} // namespace

runtime::water_component::water_component() = default;

runtime::water_component::~water_component() = default;

runtime::water_component::water_component(water_component&&) noexcept = default;

runtime::water_component& runtime::water_component::operator=(water_component&&) noexcept = default;

runtime::water_component runtime::water_component::clone() const
{
    water_component copy;
    copy.body = body;
    copy.size = size;
    copy.cell_size = cell_size;
    copy.waves = waves;
    copy.look = look;
    copy.density = density;
    return copy;
}

void runtime::water_component::on_attach(node& owner)
{
    runtime::scene* scene = owner.scene();
    m_world = scene != nullptr ? scene->world() : nullptr;
    if (m_world == nullptr)
    {
        LOG_WRN("runtime::water_component::on_attach: node has no scene render_world; the water is not drawn");
        return;
    }
    m_renderer.set_visible(*m_world, owner.is_effective_active());
}

void runtime::water_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_renderer.release(*m_world);
    }
    m_world = nullptr;
}

void runtime::water_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    if (m_world != nullptr)
    {
        m_renderer.set_visible(*m_world, active);
    }
}

bool runtime::water_component::covers(const node& owner, double x, double y) const
{
    if (body == rendering_engine::water_body::ocean)
    {
        return true;
    }
    const math::dmat4 world = owner.world_matrix();
    const math::vec3 local = math::transform_point(math::inverse(world), math::dvec3{x, y, world.m[14]});
    return std::fabs(local.x) <= 0.5f * size.x && std::fabs(local.y) <= 0.5f * size.y;
}

std::optional<rendering_engine::water_surface_sample>
runtime::water_component::surface_at(const node& owner, double x, double y, double time) const
{
    if (!covers(owner, x, y))
    {
        return std::nullopt;
    }
    rendering_engine::water_surface_sample sample = rendering_engine::water_surface_at(
        waves, math::vec2{static_cast<float>(x), static_cast<float>(y)}, static_cast<float>(time));
    sample.height += static_cast<float>(owner.world_matrix().data()[14]);
    return sample;
}

std::optional<rendering_engine::water_surface_sample>
runtime::water_component::surface_at(const node& owner, double x, double y) const
{
    return surface_at(owner, x, y, clock_of(owner));
}

std::optional<float> runtime::water_component::height_at(const node& owner, double x, double y) const
{
    const std::optional<rendering_engine::water_surface_sample> sample = surface_at(owner, x, y);
    return sample.has_value() ? std::optional<float>{sample->height} : std::nullopt;
}

double runtime::water_component::clock_of(const node& owner)
{
    const engine_services* services = services_of(owner);
    return services != nullptr && services->time != nullptr ? services->time->fixed_time() : 0.0;
}

void runtime::water_component::prepare(const engine_services& services)
{
    if (m_material == nullptr)
    {
        if (m_material_failed)
        {
            return;
        }
        rendering_engine::material_library& library = services.renderer->materials();
        if (rendering_engine::water_material_template(library) == nullptr)
        {
            m_material_failed = true;
            return;
        }
        m_material = library.create_material(rendering_engine::water_material_names::template_name);
        if (m_material == nullptr)
        {
            m_material_failed = true;
            return;
        }
        m_renderer.set_material(m_material.get());
        m_applied_waves.reset();
        m_applied_look.reset();
    }
    if (!m_applied_waves.has_value() || *m_applied_waves != waves)
    {
        rendering_engine::set_water_waves(*m_material, waves);
        m_applied_waves = waves;
    }
    if (!m_applied_look.has_value() || *m_applied_look != look)
    {
        rendering_engine::set_water_look(*m_material, look);
        m_applied_look = look;
    }
}

void runtime::water_component::extract(const node& owner)
{
    if (m_world == nullptr)
    {
        return;
    }
    const engine_services* services = services_of(owner);
    if (services == nullptr || services->gpu == nullptr || services->renderer == nullptr)
    {
        return;
    }
    prepare(*services);
    if (m_material == nullptr)
    {
        return;
    }
    // The time the poses the frame draws are blended at, between the last
    // two fixed steps, so the waves are drawn where the bodies on them are.
    if (services->time != nullptr)
    {
        const core::time& clock = *services->time;
        rendering_engine::set_water_clock(
            *m_material,
            std::fmax(0.0, clock.fixed_time() - (1.0 - clock.interpolation_alpha()) * clock.fixed_delta_time()),
            m_world->render_origin());
    }
    const math::mat4 world = render_matrix(owner, *m_world);
    rendering_engine::water_draw_settings settings{};
    settings.body = body;
    settings.size = size;
    settings.cell_size = cell_size;
    settings.reach = rendering_engine::water_wave_reach(waves);
    m_renderer.update(*m_world, *services->gpu, world, viewer_of(*m_world, world), settings);
}
