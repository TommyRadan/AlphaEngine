// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/materials/eye_material.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>

#include <assets/material_graph.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/materials/subsurface_profiles.hpp>

namespace rendering_engine
{
    namespace
    {
        constexpr const char* eye_shader = "materials/eye.hlsl";
        constexpr const char* occlusion_shader = "materials/eye_occlusion.hlsl";

        // A value 0 to 1, 0 for one that is not finite.
        float unit(float value)
        {
            return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
        }

        // A value at least minimum, minimum for one that is not finite.
        float at_least(float value, float minimum)
        {
            return std::isfinite(value) ? std::max(value, minimum) : minimum;
        }

        core::math::vec3 unit(const core::math::vec3& color)
        {
            return core::math::vec3{unit(color.x), unit(color.y), unit(color.z)};
        }

        // The geometry as the shader draws it: an eyeball above 0, an iris
        // inside it and a plane between the front pole and the centre.
        eye_geometry held_geometry(const eye_geometry& geometry)
        {
            eye_geometry held;
            held.eyeball_radius = at_least(geometry.eyeball_radius, 1e-6f);
            held.iris_radius = std::min(at_least(geometry.iris_radius, 0.0f), held.eyeball_radius);
            held.iris_depth = std::min(at_least(geometry.iris_depth, 0.0f), held.eyeball_radius);
            held.ior = at_least(geometry.ior, 1.0f);
            return held;
        }

        // The point of the sphere of radius r over (y, z), on its +X side.
        core::math::vec3 front_point(float radius, float y, float z)
        {
            return core::math::vec3{std::sqrt(std::max(radius * radius - y * y - z * z, 0.0f)), y, z};
        }
    } // namespace

    std::array<std::pair<std::string_view, core::math::vec4>, eye_parameter_count>
    eye_parameter_values(const eye_look& look, uint32_t profile)
    {
        namespace names = eye_material_names;
        const eye_geometry geometry = held_geometry(look.geometry);
        return {{
            {names::shape,
             core::math::vec4{geometry.eyeball_radius, geometry.iris_radius, geometry.iris_depth, geometry.ior}},
            {names::iris, core::math::vec4{unit(look.iris_color), unit(look.pupil_size)}},
            {names::iris_detail,
             core::math::vec4{at_least(look.iris_concavity, 0.0f),
                              std::max(unit(look.limbus_width), 1e-3f),
                              unit(look.limbus_darkness),
                              std::min(unit(look.iris_map_pupil), 0.95f)}},
            {names::sclera, core::math::vec4{unit(look.sclera_color), unit(look.sclera_roughness)}},
            {names::scatter, core::math::vec4{unit(look.scatter_color), at_least(look.scatter_radius, 0.0f)}},
            {names::cornea,
             core::math::vec4{unit(look.cornea_roughness), unit(look.wetness), static_cast<float>(profile), 0.0f}},
        }};
    }

    core::math::vec4 eye_occlusion_parameter_value(const eye_occlusion_look& look)
    {
        return core::math::vec4{unit(look.strength),
                                std::max(unit(look.lid_extent), 1e-3f),
                                std::max(unit(look.corner_extent), 1e-3f),
                                at_least(look.falloff, 0.1f)};
    }

    float eye_iris_plane(const eye_geometry& geometry)
    {
        const eye_geometry held = held_geometry(geometry);
        return held.eyeball_radius - held.iris_depth;
    }

    std::optional<core::math::vec3> eye_refracted_iris_point(const eye_geometry& geometry,
                                                             const core::math::vec3& surface_point,
                                                             const core::math::vec3& view_origin)
    {
        const eye_geometry held = held_geometry(geometry);
        const core::math::vec3 normal = core::math::normalize(surface_point);
        const core::math::vec3 incoming = core::math::normalize(surface_point - view_origin);
        const float cos_incidence = -core::math::dot(normal, incoming);
        if (!(cos_incidence > 0.0f))
        {
            return std::nullopt;
        }
        // Snell's law in vector form, from a thinner medium into a denser
        // one, so the ray always enters.
        const float eta = 1.0f / held.ior;
        const float k = 1.0f - eta * eta * (1.0f - cos_incidence * cos_incidence);
        const core::math::vec3 bent = incoming * eta + normal * (eta * cos_incidence - std::sqrt(std::max(k, 0.0f)));
        const float plane = held.eyeball_radius - held.iris_depth;
        if (!(bent.x < 0.0f) || surface_point.x < plane)
        {
            return std::nullopt;
        }
        const float distance = (plane - surface_point.x) / bent.x;
        return surface_point + bent * distance;
    }

    std::optional<core::math::vec3>
    eye_surface_point(const eye_geometry& geometry, const core::math::vec3& origin, const core::math::vec3& direction)
    {
        const eye_geometry held = held_geometry(geometry);
        const core::math::vec3 d = core::math::normalize(direction);
        const float b = core::math::dot(origin, d);
        const float c = core::math::dot(origin, origin) - held.eyeball_radius * held.eyeball_radius;
        const float discriminant = b * b - c;
        if (!(discriminant >= 0.0f))
        {
            return std::nullopt;
        }
        const float root = std::sqrt(discriminant);
        float t = -b - root;
        if (t < 0.0f)
        {
            t = -b + root;
        }
        if (t < 0.0f)
        {
            return std::nullopt;
        }
        return origin + d * t;
    }

    std::optional<core::math::vec3> eye_apparent_iris_point(const eye_geometry& geometry,
                                                            const core::math::vec2& iris_point,
                                                            const core::math::vec3& view_origin)
    {
        const eye_geometry held = held_geometry(geometry);
        const float radius = held.eyeball_radius;
        const core::math::vec3 target{eye_iris_plane(held), iris_point.x, iris_point.y};
        const std::optional<core::math::vec3> start = eye_surface_point(held, view_origin, target - view_origin);
        if (!start)
        {
            return std::nullopt;
        }

        // The miss, across the iris plane, of the bent ray through the
        // front point over (x, y), the point's Y and Z.
        const auto miss = [&](float x, float y) -> std::optional<core::math::vec2>
        {
            const std::optional<core::math::vec3> hit =
                eye_refracted_iris_point(held, front_point(radius, x, y), view_origin);
            if (!hit)
            {
                return std::nullopt;
            }
            return core::math::vec2{hit->y - target.y, hit->z - target.z};
        };

        float x = start->y;
        float y = start->z;
        const float step = radius * 1e-3f;
        const float tolerance = radius * 1e-5f;
        for (int iteration = 0; iteration < 32; ++iteration)
        {
            const std::optional<core::math::vec2> f = miss(x, y);
            if (!f)
            {
                return std::nullopt;
            }
            if (std::abs(f->x) < tolerance && std::abs(f->y) < tolerance)
            {
                return front_point(radius, x, y);
            }
            const std::optional<core::math::vec2> fx = miss(x + step, y);
            const std::optional<core::math::vec2> fy = miss(x, y + step);
            if (!fx || !fy)
            {
                return std::nullopt;
            }
            // The Jacobian by forward differences, inverted in closed form.
            const float a = (fx->x - f->x) / step;
            const float c = (fx->y - f->y) / step;
            const float b = (fy->x - f->x) / step;
            const float d = (fy->y - f->y) / step;
            const float determinant = a * d - b * c;
            if (!(std::abs(determinant) > 1e-12f))
            {
                return std::nullopt;
            }
            x -= (d * f->x - b * f->y) / determinant;
            y -= (a * f->y - c * f->x) / determinant;
            if (x * x + y * y > radius * radius)
            {
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    eye_material::eye_material(const std::shared_ptr<material_template>& tmpl) : material(tmpl)
    {
        set_look(m_look);
    }

    eye_material::~eye_material()
    {
        standard_subsurface_profiles().release(m_subsurface_profile);
    }

    void eye_material::set_look(const eye_look& look)
    {
        m_look = look;
        const auto values = eye_parameter_values(look);
        const core::math::vec4 scatter = values[4].second;
        const uint32_t profile =
            standard_subsurface_profiles().acquire(core::math::vec3{scatter.x, scatter.y, scatter.z}, scatter.w);
        standard_subsurface_profiles().release(m_subsurface_profile);
        m_subsurface_profile = profile;
        for (const auto& [name, value] : eye_parameter_values(look, profile))
        {
            (void)set_vector(name, value);
        }
    }

    const eye_look& eye_material::look() const noexcept
    {
        return m_look;
    }

    uint32_t eye_material::subsurface_profile() const noexcept
    {
        return m_subsurface_profile;
    }

    material_template_descriptor eye_material_template(gpu::bind_group_layout frame_layout)
    {
        namespace names = eye_material_names;
        namespace environment = assets::material_graph_environment;

        // The standard material's vertex input, draw layout and render
        // state, with the eye's declarations in place of its own
        // per-material layout. Its vertex stage hands over the node's frame,
        // which the mesh stage does not, so it draws through vertex
        // pipelines alone; it is opaque and casts the plain depth shadow.
        material_template_descriptor descriptor = standard_material::template_descriptor(frame_layout);
        descriptor.name = std::string{names::template_name};
        descriptor.vertex_shader = gpu::shader_variant{eye_shader};
        descriptor.fragment_shader = gpu::shader_variant{eye_shader};
        descriptor.mesh_stage = false;
        descriptor.material_layout = {};
        descriptor.material_record_size = 0;
        descriptor.shadow_caster = {};
        descriptor.order_independent = false;
        descriptor.translucent_shadow = false;

        descriptor.parameters.push_back({std::string{environment::parameter},
                                         material_parameter_type::float4,
                                         core::math::vec4{0.0f, 1.0f, 0.0f, 0.0f}});
        for (const auto& [name, value] : eye_parameter_values(eye_look{}))
        {
            descriptor.parameters.push_back({std::string{name}, material_parameter_type::float4, value});
        }

        descriptor.textures.push_back({std::string{environment::irradiance}, gpu::texture_dimension::cube, {}});
        descriptor.textures.push_back({std::string{environment::prefiltered}, gpu::texture_dimension::cube, {}});
        descriptor.textures.push_back({std::string{environment::brdf_table}, gpu::texture_dimension::d2, {}});
        descriptor.textures.push_back(
            {std::string{names::iris_map}, gpu::texture_dimension::d2, std::string{names::iris_map_keyword}});
        descriptor.textures.push_back(
            {std::string{names::sclera_map}, gpu::texture_dimension::d2, std::string{names::sclera_map_keyword}});
        descriptor.keywords.push_back(std::string{names::iris_map_keyword});
        descriptor.keywords.push_back(std::string{names::sclera_map_keyword});

        descriptor.create_instance = [](const std::shared_ptr<material_template>& tmpl)
        { return std::make_unique<eye_material>(tmpl); };
        return descriptor;
    }

    std::shared_ptr<material_template> eye_material_template(material_library& library)
    {
        if (std::shared_ptr<material_template> registered = library.find_template(eye_material_names::template_name))
        {
            return registered;
        }
        return library.register_template(eye_material_template(gpu::bind_group_layout{}));
    }

    material_template_descriptor eye_occlusion_material_template(gpu::bind_group_layout frame_layout)
    {
        namespace names = eye_material_names;

        // The standard material's vertex input and draw layout, drawn as a
        // multiply over the eye behind it in the transparent queue, writing
        // no depth and casting no shadow.
        material_template_descriptor descriptor = standard_material::template_descriptor(frame_layout);
        descriptor.name = std::string{names::occlusion_template_name};
        descriptor.vertex_shader = gpu::shader_variant{occlusion_shader};
        descriptor.fragment_shader = gpu::shader_variant{occlusion_shader};
        descriptor.mesh_stage = false;
        descriptor.surface_prepass = false;
        descriptor.surface_capture = false;
        descriptor.material_layout = {};
        descriptor.material_record_size = 0;
        descriptor.shadow_caster = {};
        descriptor.order_independent = false;
        descriptor.translucent_shadow = false;
        descriptor.default_params.transparent = true;
        descriptor.default_params.depth_write = false;
        descriptor.default_params.blending = blend_mode::multiply;

        descriptor.parameters.push_back({std::string{names::occlusion},
                                         material_parameter_type::float4,
                                         eye_occlusion_parameter_value(eye_occlusion_look{})});
        descriptor.textures.push_back(
            {std::string{names::occlusion_map}, gpu::texture_dimension::d2, std::string{names::occlusion_map_keyword}});
        descriptor.keywords.push_back(std::string{names::occlusion_map_keyword});

        descriptor.create_instance = [](const std::shared_ptr<material_template>& tmpl)
        { return std::make_unique<material>(tmpl); };
        return descriptor;
    }

    std::shared_ptr<material_template> eye_occlusion_material_template(material_library& library)
    {
        if (std::shared_ptr<material_template> registered =
                library.find_template(eye_material_names::occlusion_template_name))
        {
            return registered;
        }
        return library.register_template(eye_occlusion_material_template(gpu::bind_group_layout{}));
    }

    namespace
    {
        // Where each setting of an eye_look lives: a number or a colour.
        struct eye_setting
        {
            std::string_view name;
            float* (*number)(eye_look&);
            core::math::vec3* (*color)(eye_look&);
        };

        constexpr eye_setting eye_settings[] = {
            {"eyeball_radius", [](eye_look& l) { return &l.geometry.eyeball_radius; }, nullptr},
            {"iris_radius", [](eye_look& l) { return &l.geometry.iris_radius; }, nullptr},
            {"iris_depth", [](eye_look& l) { return &l.geometry.iris_depth; }, nullptr},
            {"ior", [](eye_look& l) { return &l.geometry.ior; }, nullptr},
            {"iris_color", nullptr, [](eye_look& l) { return &l.iris_color; }},
            {"pupil_size", [](eye_look& l) { return &l.pupil_size; }, nullptr},
            {"iris_concavity", [](eye_look& l) { return &l.iris_concavity; }, nullptr},
            {"limbus_width", [](eye_look& l) { return &l.limbus_width; }, nullptr},
            {"limbus_darkness", [](eye_look& l) { return &l.limbus_darkness; }, nullptr},
            {"iris_map_pupil", [](eye_look& l) { return &l.iris_map_pupil; }, nullptr},
            {"sclera_color", nullptr, [](eye_look& l) { return &l.sclera_color; }},
            {"sclera_roughness", [](eye_look& l) { return &l.sclera_roughness; }, nullptr},
            {"scatter_color", nullptr, [](eye_look& l) { return &l.scatter_color; }},
            {"scatter_radius", [](eye_look& l) { return &l.scatter_radius; }, nullptr},
            {"cornea_roughness", [](eye_look& l) { return &l.cornea_roughness; }, nullptr},
            {"wetness", [](eye_look& l) { return &l.wetness; }, nullptr},
        };

        constexpr auto eye_setting_names = []
        {
            std::array<std::string_view, std::size(eye_settings)> names{};
            for (std::size_t i = 0; i < names.size(); ++i)
            {
                names[i] = eye_settings[i].name;
            }
            return names;
        }();

        const eye_setting* find_eye_setting(std::string_view name)
        {
            for (const eye_setting& setting : eye_settings)
            {
                if (setting.name == name)
                {
                    return &setting;
                }
            }
            return nullptr;
        }
    } // namespace

    std::span<const std::string_view> eye_look_setting_names()
    {
        return eye_setting_names;
    }

    uint32_t eye_look_setting_width(std::string_view name)
    {
        const eye_setting* setting = find_eye_setting(name);
        if (setting == nullptr)
        {
            return 0;
        }
        return setting->number != nullptr ? 1u : 3u;
    }

    bool set_eye_look_setting(eye_look& look, std::string_view name, const core::math::vec4& value)
    {
        const eye_setting* setting = find_eye_setting(name);
        if (setting == nullptr)
        {
            return false;
        }
        if (setting->number != nullptr)
        {
            *setting->number(look) = value.x;
        }
        else
        {
            *setting->color(look) = core::math::vec3{value.x, value.y, value.z};
        }
        return true;
    }

    std::optional<core::math::vec4> eye_look_setting(const eye_look& look, std::string_view name)
    {
        const eye_setting* setting = find_eye_setting(name);
        if (setting == nullptr)
        {
            return std::nullopt;
        }
        eye_look copy = look;
        if (setting->number != nullptr)
        {
            return core::math::vec4{*setting->number(copy), 0.0f, 0.0f, 0.0f};
        }
        const core::math::vec3 color = *setting->color(copy);
        return core::math::vec4{color.x, color.y, color.z, 0.0f};
    }

    void set_eye_look(material& mat, const eye_look& look)
    {
        if (auto* eye = dynamic_cast<eye_material*>(&mat))
        {
            eye->set_look(look);
            return;
        }
        for (const auto& [name, value] : eye_parameter_values(look))
        {
            (void)mat.set_vector(name, value);
        }
    }

    void set_eye_occlusion_look(material& mat, const eye_occlusion_look& look)
    {
        (void)mat.set_vector(eye_material_names::occlusion, eye_occlusion_parameter_value(look));
    }
} // namespace rendering_engine
