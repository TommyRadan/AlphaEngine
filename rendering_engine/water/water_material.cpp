// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/water/water_material.hpp>

#include <string>

#include <assets/material_graph.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/standard_material.hpp>

namespace rendering_engine
{
    namespace
    {
        constexpr const char* water_shader = "materials/water.hlsl";
    } // namespace

    material_template_descriptor water_material_template(gpu::bind_group_layout frame_layout)
    {
        namespace names = water_material_names;
        namespace environment = assets::material_graph_environment;

        // The standard material's vertex input, draw layout and render
        // state, with the water's declarations in place of its own
        // per-material layout. Its shaders write neither the
        // order-independent targets nor a translucent shadow, so it keeps
        // the sorted transparent queue.
        material_template_descriptor descriptor = standard_material::template_descriptor(frame_layout);
        descriptor.name = std::string{names::template_name};
        descriptor.vertex_shader = gpu::shader_variant{water_shader};
        descriptor.fragment_shader = gpu::shader_variant{water_shader};
        descriptor.material_layout = {};
        descriptor.material_record_size = 0;
        descriptor.shadow_caster = {};
        descriptor.order_independent = false;
        descriptor.translucent_shadow = false;
        descriptor.default_params.transparent = true;
        descriptor.default_params.depth_write = false;
        descriptor.reads_scene_color = true;

        const water_look look{};
        descriptor.parameters.push_back({std::string{environment::parameter},
                                         material_parameter_type::float4,
                                         core::math::vec4{0.0f, 1.0f, 0.0f, 0.0f}});
        for (const std::string_view name : names::wave)
        {
            descriptor.parameters.push_back(
                {std::string{name}, material_parameter_type::float4, core::math::vec4{1.0f, 0.0f, 0.0f, 0.0f}});
        }
        descriptor.parameters.push_back(
            {std::string{names::wave_horizontal}, material_parameter_type::float4, core::math::vec4{0.0f}});
        descriptor.parameters.push_back({std::string{names::body}, material_parameter_type::float4, look.body});
        descriptor.parameters.push_back(
            {std::string{names::surface},
             material_parameter_type::float4,
             core::math::vec4{look.roughness, look.ripple_strength, look.ripple_wavelength, look.refraction}});
        descriptor.parameters.push_back(
            {std::string{names::clock}, material_parameter_type::float4, core::math::vec4{0.0f}});
        descriptor.parameters.push_back(
            {std::string{names::absorption}, material_parameter_type::float4, core::math::vec4{look.absorption, 0.0f}});
        descriptor.parameters.push_back({std::string{names::foam},
                                         material_parameter_type::float4,
                                         core::math::vec4{look.foam_width, look.foam_strength, 0.0f, 0.0f}});

        descriptor.textures.push_back({std::string{environment::irradiance}, gpu::texture_dimension::cube, {}});
        descriptor.textures.push_back({std::string{environment::prefiltered}, gpu::texture_dimension::cube, {}});
        descriptor.textures.push_back({std::string{environment::brdf_table}, gpu::texture_dimension::d2, {}});

        descriptor.create_instance = [](const std::shared_ptr<material_template>& tmpl)
        { return std::make_unique<material>(tmpl); };
        return descriptor;
    }

    std::shared_ptr<material_template> water_material_template(material_library& library)
    {
        if (std::shared_ptr<material_template> registered = library.find_template(water_material_names::template_name))
        {
            return registered;
        }
        return library.register_template(water_material_template(gpu::bind_group_layout{}));
    }

    void set_water_waves(material& mat, const water_wave_set& waves)
    {
        namespace names = water_material_names;
        const std::array<water_wave_term, water_max_waves> terms = water_wave_terms(waves);
        core::math::vec4 horizontal{0.0f};
        for (uint32_t i = 0; i < water_max_waves; ++i)
        {
            const water_wave_term& term = terms[i];
            (void)mat.set_vector(names::wave[i],
                                 core::math::vec4{term.direction.x, term.direction.y, term.wavenumber, term.amplitude});
            horizontal.data()[i] = term.horizontal;
        }
        (void)mat.set_vector(names::wave_horizontal, horizontal);
    }

    void set_water_look(material& mat, const water_look& look)
    {
        namespace names = water_material_names;
        (void)mat.set_vector(names::body, look.body);
        (void)mat.set_vector(
            names::surface,
            core::math::vec4{look.roughness, look.ripple_strength, look.ripple_wavelength, look.refraction});
        (void)mat.set_vector(names::absorption, core::math::vec4{look.absorption, 0.0f});
        (void)mat.set_vector(names::foam, core::math::vec4{look.foam_width, look.foam_strength, 0.0f, 0.0f});
    }

    void set_water_clock(material& mat, double seconds, const core::math::dvec3& render_origin)
    {
        (void)mat.set_vector(water_material_names::clock,
                             core::math::vec4{static_cast<float>(seconds),
                                              static_cast<float>(render_origin.x),
                                              static_cast<float>(render_origin.y),
                                              0.0f});
    }
} // namespace rendering_engine
