// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/materials/material_graph_template.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <core/log.hpp>
#include <core/math/vec4.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/materials/eye_material.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/materials/standard_material.hpp>

namespace rendering_engine
{
    namespace
    {
        // A plain material with the tangent keyword set, as a standard one
        // starts, and the alpha test where the graph asks for it.
        std::unique_ptr<material> make_graph_instance(const std::shared_ptr<material_template>& tmpl, bool alpha_test)
        {
            auto instance = std::make_unique<material>(tmpl);
            (void)instance->set_keyword(keyword_define(material_keyword::has_tangents), true);
            if (alpha_test)
            {
                (void)instance->set_keyword(keyword_define(material_keyword::alpha_test), true);
            }
            return instance;
        }

        bool is_engine_keyword(std::string_view name)
        {
            return std::any_of(all_material_keywords.begin(),
                               all_material_keywords.end(),
                               [name](material_keyword keyword) { return name == keyword_define(keyword); });
        }

        material_parameter_type parameter_type(unsigned int components)
        {
            switch (components)
            {
            case 1:
                return material_parameter_type::float1;
            case 2:
                return material_parameter_type::float2;
            case 3:
                return material_parameter_type::float3;
            default:
                return material_parameter_type::float4;
            }
        }
    } // namespace

    material_template_descriptor material_graph_template(const assets::material_graph_shader& shader,
                                                         std::string_view shader_path,
                                                         gpu::bind_group_layout frame_layout)
    {
        material_template_descriptor descriptor = standard_material::template_descriptor(frame_layout);
        descriptor.name = shader.name;
        descriptor.vertex_shader = gpu::shader_variant{std::string{shader_path}};
        descriptor.fragment_shader = gpu::shader_variant{std::string{shader_path}};
        // The declarations make the per-material layout and the record.
        descriptor.material_layout = {};
        descriptor.material_record_size = 0;
        for (const assets::material_graph_parameter& parameter : shader.parameters)
        {
            const std::array<float, 4>& value = parameter.default_value;
            descriptor.parameters.push_back({parameter.name,
                                             parameter_type(parameter.components),
                                             core::math::vec4{value[0], value[1], value[2], value[3]}});
        }
        for (const assets::material_graph_texture& texture : shader.textures)
        {
            descriptor.textures.push_back({texture.name,
                                           texture.cube ? gpu::texture_dimension::cube : gpu::texture_dimension::d2,
                                           texture.keyword});
        }
        for (const std::string& keyword : shader.keywords)
        {
            if (!is_engine_keyword(keyword))
            {
                descriptor.keywords.push_back(keyword);
            }
        }
        std::vector<std::string> starting{std::string{keyword_define(material_keyword::has_tangents)}};
        if (shader.alpha_test)
        {
            starting.emplace_back(keyword_define(material_keyword::alpha_test));
        }
        descriptor.prewarm = {starting};
        const bool alpha_test = shader.alpha_test;
        if (shader.eye)
        {
            // An eye's instances hold its look and scattering profile; its
            // vertex stage hands over the node's frame, which the mesh stage
            // does not, and it casts the plain depth shadow
            // (shaders/include/eye_graph.hlsli).
            descriptor.create_instance = [](const std::shared_ptr<material_template>& tmpl)
            {
                auto instance = std::make_unique<eye_material>(tmpl);
                (void)instance->set_keyword(keyword_define(material_keyword::has_tangents), true);
                return std::unique_ptr<material>{std::move(instance)};
            };
            descriptor.mesh_stage = false;
            descriptor.shadow_caster = {};
            descriptor.order_independent = false;
            descriptor.translucent_shadow = false;
            return descriptor;
        }
        descriptor.create_instance = [alpha_test](const std::shared_ptr<material_template>& tmpl)
        { return make_graph_instance(tmpl, alpha_test); };
        // The same source compiled as the graph's shadow caster
        // (shaders/include/material_graph_caster.hlsli).
        descriptor.shadow_caster = gpu::shader_variant{std::string{shader_path}, {{"AE_SHADOW_CASTER", ""}}};
        return descriptor;
    }

    gpu::bind_group_layout_descriptor light_function_block_layout()
    {
        gpu::bind_group_layout_descriptor descriptor{};
        gpu::bind_group_layout_entry block{0, gpu::binding_kind::uniform_buffer};
        block.has_dynamic_offset = true;
        block.stages = gpu::shader_stages_fragment;
        descriptor.entries.push_back(block);
        return descriptor;
    }

    material_template_descriptor light_function_template(const assets::material_graph_shader& shader,
                                                         std::string_view shader_path)
    {
        material_template_descriptor descriptor{};
        descriptor.name = shader.name;
        descriptor.vertex_shader = gpu::shader_variant{std::string{shader_path}};
        descriptor.fragment_shader = gpu::shader_variant{std::string{shader_path}};
        descriptor.draw_layout = light_function_block_layout();
        descriptor.fullscreen = true;
        for (const assets::material_graph_parameter& parameter : shader.parameters)
        {
            const std::array<float, 4>& value = parameter.default_value;
            descriptor.parameters.push_back({parameter.name,
                                             parameter_type(parameter.components),
                                             core::math::vec4{value[0], value[1], value[2], value[3]}});
        }
        for (const assets::material_graph_texture& texture : shader.textures)
        {
            descriptor.textures.push_back({texture.name,
                                           texture.cube ? gpu::texture_dimension::cube : gpu::texture_dimension::d2,
                                           texture.keyword});
        }
        for (const std::string& keyword : shader.keywords)
        {
            if (!is_engine_keyword(keyword))
            {
                descriptor.keywords.push_back(keyword);
            }
        }
        // A fullscreen triangle over the layer, opaque, every texel written.
        descriptor.default_params.depth_test = false;
        descriptor.default_params.depth_write = false;
        descriptor.default_params.double_sided = true;
        descriptor.default_params.fog = false;
        descriptor.depth_prepass = false;
        return descriptor;
    }

    material_template_descriptor graph_template(const assets::material_graph_shader& shader,
                                                std::string_view shader_path,
                                                gpu::bind_group_layout frame_layout)
    {
        return shader.light_function ? light_function_template(shader, shader_path)
                                     : material_graph_template(shader, shader_path, frame_layout);
    }

    std::string material_graph_path(std::string_view graph_path)
    {
        std::string spelled{graph_path};
        std::replace(spelled.begin(), spelled.end(), '\\', '/');
        const std::filesystem::path normal_path = core::os::utf8_path(spelled).lexically_normal();
        std::string normal = core::os::generic_path_to_utf8(normal_path);
        if (normal_path.has_root_path() || normal.empty() || normal == "." || normal == ".." ||
            normal.starts_with("../"))
        {
            return {};
        }
        return normal;
    }

    bool same_material_graph_declarations(const assets::material_graph_shader& a,
                                          const assets::material_graph_shader& b)
    {
        const auto same_parameter =
            [](const assets::material_graph_parameter& x, const assets::material_graph_parameter& y)
        { return x.name == y.name && x.components == y.components && x.default_value == y.default_value; };
        const auto same_texture = [](const assets::material_graph_texture& x, const assets::material_graph_texture& y)
        { return x.name == y.name && x.cube == y.cube && x.keyword == y.keyword; };
        const auto own_keywords = [](const assets::material_graph_shader& shader)
        {
            std::vector<std::string> keywords;
            std::copy_if(shader.keywords.begin(),
                         shader.keywords.end(),
                         std::back_inserter(keywords),
                         [](const std::string& keyword) { return !is_engine_keyword(keyword); });
            return keywords;
        };
        return std::equal(a.parameters.begin(),
                          a.parameters.end(),
                          b.parameters.begin(),
                          b.parameters.end(),
                          same_parameter) &&
               std::equal(a.textures.begin(), a.textures.end(), b.textures.begin(), b.textures.end(), same_texture) &&
               own_keywords(a) == own_keywords(b);
    }

    std::string reload_material_graph_source(std::string_view graph_path,
                                             std::string_view text,
                                             assets::material_graph_shader& registered,
                                             std::optional<assets::material_graph_shader>& pending)
    {
        std::string error;
        std::optional<assets::material_graph_shader> shader = assets::generate_material_graph(text, graph_path, error);
        if (!shader)
        {
            throw std::runtime_error{"material graph '" + std::string{graph_path} + "': " + error};
        }
        if (!same_material_graph_declarations(*shader, registered))
        {
            pending = std::move(shader);
            return registered.source;
        }
        pending.reset();
        registered = std::move(*shader);
        return registered.source;
    }
} // namespace rendering_engine
