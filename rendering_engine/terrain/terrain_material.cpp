// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/terrain/terrain_material.hpp>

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
        constexpr const char* terrain_shader = "materials/terrain.hlsl";
    } // namespace

    material_template_descriptor terrain_material_template(gpu::bind_group_layout frame_layout)
    {
        namespace names = terrain_material_names;
        namespace environment = assets::material_graph_environment;

        // The standard material's vertex input, draw layout and render
        // state, with the terrain's declarations in place of its own
        // per-material layout.
        material_template_descriptor descriptor = standard_material::template_descriptor(frame_layout);
        descriptor.name = std::string{names::template_name};
        descriptor.vertex_shader = gpu::shader_variant{terrain_shader};
        descriptor.fragment_shader = gpu::shader_variant{terrain_shader};
        descriptor.material_layout = {};
        descriptor.material_record_size = 0;

        descriptor.parameters.push_back({std::string{environment::parameter},
                                         material_parameter_type::float4,
                                         core::math::vec4{0.0f, 1.0f, 0.0f, 0.0f}});
        for (const std::string_view name : names::layer_color)
        {
            descriptor.parameters.push_back(
                {std::string{name}, material_parameter_type::float4, core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f}});
        }
        descriptor.parameters.push_back({std::string{names::layer_scale},
                                         material_parameter_type::float4,
                                         core::math::vec4{8.0f, 8.0f, 8.0f, 8.0f}});
        descriptor.parameters.push_back({std::string{names::layer_roughness},
                                         material_parameter_type::float4,
                                         core::math::vec4{0.9f, 0.9f, 0.9f, 0.9f}});
        descriptor.parameters.push_back(
            {std::string{names::terrain}, material_parameter_type::float4, core::math::vec4{1.0f, 0.0f, 0.0f, 0.0f}});
        descriptor.parameters.push_back({std::string{names::virtual_albedo_layout},
                                         material_parameter_type::float4,
                                         core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f}});
        descriptor.parameters.push_back({std::string{names::virtual_albedo_pages},
                                         material_parameter_type::float4,
                                         core::math::vec4{1.0f, 0.0f, 1.0f, 0.0f}});

        descriptor.textures.push_back({std::string{environment::irradiance}, gpu::texture_dimension::cube, {}});
        descriptor.textures.push_back({std::string{environment::prefiltered}, gpu::texture_dimension::cube, {}});
        descriptor.textures.push_back({std::string{environment::brdf_table}, gpu::texture_dimension::d2, {}});
        descriptor.textures.push_back({std::string{names::splat_map}, gpu::texture_dimension::d2, {}});
        for (const std::string_view name : names::layer_albedo)
        {
            descriptor.textures.push_back({std::string{name}, gpu::texture_dimension::d2, {}});
        }
        descriptor.keywords.push_back(std::string{names::virtual_albedo_keyword});

        descriptor.create_instance = [](const std::shared_ptr<material_template>& tmpl)
        { return std::make_unique<material>(tmpl); };
        descriptor.shadow_caster = gpu::shader_variant{terrain_shader, {{"AE_SHADOW_CASTER", ""}}};
        return descriptor;
    }

    std::shared_ptr<material_template> terrain_material_template(material_library& library)
    {
        if (std::shared_ptr<material_template> registered =
                library.find_template(terrain_material_names::template_name))
        {
            return registered;
        }
        return library.register_template(terrain_material_template(gpu::bind_group_layout{}));
    }
} // namespace rendering_engine
