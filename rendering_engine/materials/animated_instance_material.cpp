// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/materials/animated_instance_material.hpp>

#include <cstddef>
#include <string>

#include <assets/material_graph.hpp>
#include <assets/vertex.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/resources/texture_asset.hpp>

namespace rendering_engine
{
    namespace
    {
        constexpr const char* animated_instance_shader = "materials/animated_instance.hlsl";

        // The locations the lit vertex stage reads a vertex's joints and
        // weights at, and an instance's animation at
        // (shaders/include/lit_vertex.hlsli).
        constexpr uint32_t joints_location = 4;
        constexpr uint32_t weights_location = 5;
        constexpr uint32_t instance_animation_location = 11;
    } // namespace

    material_template_descriptor animated_instance_material_template(gpu::bind_group_layout frame_layout)
    {
        namespace names = animated_instance_material_names;
        namespace environment = assets::material_graph_environment;

        // The standard material's vertex input, draw layout and render
        // state, with the joints read whatever the keywords, the animated
        // instance records and the template's declarations in place of its
        // own per-material layout.
        material_template_descriptor descriptor = standard_material::template_descriptor(frame_layout);
        descriptor.name = std::string{names::template_name};
        descriptor.vertex_shader = gpu::shader_variant{animated_instance_shader};
        descriptor.fragment_shader = gpu::shader_variant{animated_instance_shader};
        descriptor.mesh_stage = false;
        descriptor.material_layout = {};
        descriptor.material_record_size = 0;

        // Every variant draws the skinned record, whose joints and weights
        // sit after the tangent whether or not the tangent is read.
        using skin_vertex = assets::vertex_position_uv_normal_tangent_skin;
        gpu::vertex_attribute joints_attribute{
            joints_location, 4, gpu::scalar_type::uint16, static_cast<uint32_t>(offsetof(skin_vertex, joints))};
        joints_attribute.normalized = false;
        descriptor.vertex_layouts.front().attributes.push_back(joints_attribute);
        descriptor.vertex_layouts.front().attributes.push_back(
            {weights_location, 4, gpu::scalar_type::float32, static_cast<uint32_t>(offsetof(skin_vertex, weights))});
        descriptor.required_vertex_format = assets::vertex_format::position_uv_normal_tangent_skin;
        descriptor.vertex_format_without_tangents = assets::vertex_format::position_uv_normal_tangent_skin;
        descriptor.skin_attributes.clear();

        // Each instance's record: its mesh_instance, then its animation,
        // four vec4s read at locations 11 to 14.
        descriptor.instance_layout.stride = animated_instance_stride;
        constexpr auto animation_offset = static_cast<uint32_t>(sizeof(mesh_instance));
        constexpr auto vec4_size = static_cast<uint32_t>(sizeof(core::math::vec4));
        for (uint32_t word = 0; word < 4; ++word)
        {
            descriptor.instance_layout.attributes.push_back({instance_animation_location + word,
                                                             4,
                                                             gpu::scalar_type::float32,
                                                             animation_offset + word * vec4_size});
        }

        descriptor.parameters.push_back({std::string{environment::parameter},
                                         material_parameter_type::float4,
                                         core::math::vec4{0.0f, 1.0f, 0.0f, 0.0f}});
        descriptor.parameters.push_back(
            {std::string{names::color}, material_parameter_type::float4, core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f}});
        descriptor.parameters.push_back(
            {std::string{names::surface}, material_parameter_type::float4, core::math::vec4{0.6f, 0.0f, 0.0f, 0.0f}});
        descriptor.parameters.push_back(
            {std::string{names::animation}, material_parameter_type::float4, core::math::vec4{0.0f, 0.0f, 0.0f, 0.0f}});

        descriptor.textures.push_back({std::string{environment::irradiance}, gpu::texture_dimension::cube, {}});
        descriptor.textures.push_back({std::string{environment::prefiltered}, gpu::texture_dimension::cube, {}});
        descriptor.textures.push_back({std::string{environment::brdf_table}, gpu::texture_dimension::d2, {}});
        descriptor.textures.push_back({std::string{names::albedo_map}, gpu::texture_dimension::d2, {}});
        descriptor.textures.push_back({std::string{names::animation_map}, gpu::texture_dimension::d2, {}});

        descriptor.create_instance = [](const std::shared_ptr<material_template>& tmpl)
        { return std::make_unique<material>(tmpl); };
        descriptor.keywords.emplace_back(names::vertices);
        descriptor.shadow_caster = gpu::shader_variant{animated_instance_shader, {{"AE_SHADOW_CASTER", ""}}};
        return descriptor;
    }

    std::shared_ptr<material_template> animated_instance_material_template(material_library& library)
    {
        if (std::shared_ptr<material_template> registered =
                library.find_template(animated_instance_material_names::template_name))
        {
            return registered;
        }
        return library.register_template(animated_instance_material_template(gpu::bind_group_layout{}));
    }

    std::unique_ptr<material> make_animated_instance_material(const std::shared_ptr<material_template>& tmpl,
                                                              const assets::animation_texture& texture,
                                                              std::shared_ptr<texture_asset> animation_map)
    {
        auto instance = std::make_unique<material>(tmpl);
        instance->set_keyword(keyword_define(material_keyword::instanced), true);
        instance->set_keyword(animated_instance_material_names::vertices,
                              texture.kind == assets::animation_texture_kind::vertices);
        instance->set_texture(animated_instance_material_names::animation_map, std::move(animation_map));
        return instance;
    }

    void set_animation_time(material& mat, float seconds)
    {
        mat.set_vector(animated_instance_material_names::animation, core::math::vec4{seconds, 0.0f, 0.0f, 0.0f});
    }
} // namespace rendering_engine
