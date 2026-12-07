// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/foliage/foliage_material.hpp>

#include <cmath>
#include <string>

#include <assets/material_graph.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/materials/standard_material.hpp>

namespace rendering_engine
{
    namespace
    {
        constexpr const char* foliage_shader = "materials/foliage.hlsl";
    } // namespace

    material_template_descriptor foliage_material_template(gpu::bind_group_layout frame_layout)
    {
        namespace names = foliage_material_names;
        namespace environment = assets::material_graph_environment;

        // The standard material's vertex input, instance stream, draw
        // layout and render state, with the foliage's declarations in place
        // of its own per-material layout.
        material_template_descriptor descriptor = standard_material::template_descriptor(frame_layout);
        descriptor.name = std::string{names::template_name};
        descriptor.vertex_shader = gpu::shader_variant{foliage_shader};
        descriptor.fragment_shader = gpu::shader_variant{foliage_shader};
        descriptor.material_layout = {};
        descriptor.material_record_size = 0;

        descriptor.parameters.push_back({std::string{environment::parameter},
                                         material_parameter_type::float4,
                                         core::math::vec4{0.0f, 1.0f, 0.0f, 0.0f}});
        descriptor.parameters.push_back(
            {std::string{names::color}, material_parameter_type::float4, core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f}});
        descriptor.parameters.push_back(
            {std::string{names::wind}, material_parameter_type::float4, core::math::vec4{1.0f, 0.0f, 0.15f, 0.4f}});
        descriptor.parameters.push_back(
            {std::string{names::foliage}, material_parameter_type::float4, core::math::vec4{1.0f, 0.02f, 0.5f, 0.8f}});

        descriptor.textures.push_back({std::string{environment::irradiance}, gpu::texture_dimension::cube, {}});
        descriptor.textures.push_back({std::string{environment::prefiltered}, gpu::texture_dimension::cube, {}});
        descriptor.textures.push_back({std::string{environment::brdf_table}, gpu::texture_dimension::d2, {}});
        descriptor.textures.push_back({std::string{names::albedo_map}, gpu::texture_dimension::d2, {}});

        descriptor.create_instance = [](const std::shared_ptr<material_template>& tmpl)
        { return std::make_unique<material>(tmpl); };
        descriptor.keywords.emplace_back(names::billboard);
        descriptor.shadow_caster = gpu::shader_variant{foliage_shader, {{"AE_SHADOW_CASTER", ""}}};
        return descriptor;
    }

    std::shared_ptr<material_template> foliage_material_template(material_library& library)
    {
        if (std::shared_ptr<material_template> registered =
                library.find_template(foliage_material_names::template_name))
        {
            return registered;
        }
        return library.register_template(foliage_material_template(gpu::bind_group_layout{}));
    }

    std::unique_ptr<material> make_foliage_material(const std::shared_ptr<material_template>& tmpl, bool billboard)
    {
        auto instance = std::make_unique<material>(tmpl);
        instance->set_keyword(keyword_define(material_keyword::instanced), true);
        instance->set_keyword(keyword_define(material_keyword::alpha_test), true);
        instance->set_keyword(foliage_material_names::billboard, billboard);
        instance->set_double_sided(true);
        return instance;
    }

    void set_foliage_wind(material& mat, const foliage_wind& wind)
    {
        const float length = std::sqrt(wind.direction.x * wind.direction.x + wind.direction.y * wind.direction.y);
        const core::math::vec2 direction = length > 1e-6f
                                               ? core::math::vec2{wind.direction.x / length, wind.direction.y / length}
                                               : core::math::vec2{1.0f, 0.0f};
        mat.set_vector(foliage_material_names::wind,
                       core::math::vec4{direction.x, direction.y, wind.strength, wind.frequency});
    }
} // namespace rendering_engine
