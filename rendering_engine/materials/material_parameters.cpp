// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/materials/material_parameters.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <set>

#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>

namespace rendering_engine
{
    namespace
    {
        // The engine's material-map bindings, in the order the slots take
        // them: every one is free in a template that declares its own slots.
        constexpr std::array<uint32_t, max_material_texture_slots> texture_bindings = {
            gpu::shader_bindings::material_albedo_map,
            gpu::shader_bindings::material_normal_map,
            gpu::shader_bindings::material_metalness_map,
            gpu::shader_bindings::material_roughness_map,
            gpu::shader_bindings::material_emissive_map,
            gpu::shader_bindings::material_occlusion_map,
            gpu::shader_bindings::material_irradiance_map,
            gpu::shader_bindings::material_prefiltered_map,
            gpu::shader_bindings::material_brdf_lut,
        };

        uint32_t align_up(uint32_t value, uint32_t alignment)
        {
            return (value + alignment - 1u) / alignment * alignment;
        }

        bool is_engine_keyword(std::string_view name)
        {
            return std::any_of(all_material_keywords.begin(),
                               all_material_keywords.end(),
                               [name](material_keyword keyword) { return name == keyword_define(keyword); });
        }

        bool starts_with(std::string_view text, std::string_view prefix)
        {
            return text.substr(0, prefix.size()) == prefix;
        }
    } // namespace

    uint32_t material_parameter_size(material_parameter_type type)
    {
        switch (type)
        {
        case material_parameter_type::float1:
        case material_parameter_type::int1:
        case material_parameter_type::uint1:
            return 4;
        case material_parameter_type::float2:
            return 8;
        case material_parameter_type::float3:
            return 12;
        case material_parameter_type::float4:
            return 16;
        }
        return 16;
    }

    uint32_t material_parameter_alignment(material_parameter_type type)
    {
        switch (type)
        {
        case material_parameter_type::float1:
        case material_parameter_type::int1:
        case material_parameter_type::uint1:
            return 4;
        case material_parameter_type::float2:
            return 8;
        case material_parameter_type::float3:
        case material_parameter_type::float4:
            return 16;
        }
        return 16;
    }

    const char* material_parameter_type_name(material_parameter_type type)
    {
        switch (type)
        {
        case material_parameter_type::float1:
            return "float";
        case material_parameter_type::float2:
            return "float2";
        case material_parameter_type::float3:
            return "float3";
        case material_parameter_type::float4:
            return "float4";
        case material_parameter_type::int1:
            return "int";
        case material_parameter_type::uint1:
            return "uint";
        }
        return "float4";
    }

    const material_parameter_member* material_parameter_layout::find(std::string_view name) const
    {
        const auto found =
            std::find_if(members.begin(),
                         members.end(),
                         [name](const material_parameter_member& member) { return member.name == name; });
        return found != members.end() ? &*found : nullptr;
    }

    material_parameter_layout layout_material_parameters(const std::vector<material_parameter>& parameters)
    {
        material_parameter_layout layout{};
        uint32_t offset = 0;
        for (const material_parameter& parameter : parameters)
        {
            offset = align_up(offset, material_parameter_alignment(parameter.type));
            layout.members.push_back({parameter.name, parameter.type, offset, parameter.default_value});
            offset += material_parameter_size(parameter.type);
        }
        layout.size = align_up(offset, 16u);
        return layout;
    }

    std::vector<std::byte> material_parameter_defaults(const material_parameter_layout& layout)
    {
        std::vector<std::byte> bytes(layout.size);
        for (const material_parameter_member& member : layout.members)
        {
            std::byte* destination = bytes.data() + member.offset;
            switch (member.type)
            {
            case material_parameter_type::int1:
            {
                const auto value = static_cast<int32_t>(member.default_value.x);
                std::memcpy(destination, &value, sizeof(value));
                break;
            }
            case material_parameter_type::uint1:
            {
                const auto value = static_cast<uint32_t>(std::max(member.default_value.x, 0.0f));
                std::memcpy(destination, &value, sizeof(value));
                break;
            }
            default:
            {
                const std::array<float, 4> components = {
                    member.default_value.x, member.default_value.y, member.default_value.z, member.default_value.w};
                std::memcpy(destination, components.data(), material_parameter_size(member.type));
                break;
            }
            }
        }
        return bytes;
    }

    uint32_t material_texture_binding(uint32_t index)
    {
        return index < texture_bindings.size() ? texture_bindings[index] : texture_bindings.back();
    }

    bool valid_material_identifier(std::string_view name)
    {
        if (name.empty() || name.size() > 64)
        {
            return false;
        }
        const auto is_alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
        const auto is_digit = [](char c) { return c >= '0' && c <= '9'; };
        if (!is_alpha(name.front()))
        {
            return false;
        }
        if (!std::all_of(name.begin(), name.end(), [&](char c) { return is_alpha(c) || is_digit(c); }))
        {
            return false;
        }
        // ae_ / AE_ are the engine's; gl_ (SPIR-V's GLSL-named built-ins)
        // and a double underscore are kept for the compilers.
        return !starts_with(name, "gl_") && !starts_with(name, "ae_") && !starts_with(name, "AE_") &&
               name.find("__") == std::string_view::npos;
    }

    std::optional<std::string> validate_material_declarations(const std::vector<material_parameter>& parameters,
                                                              const std::vector<material_texture_slot>& textures,
                                                              const std::vector<std::string>& keywords)
    {
        std::set<std::string, std::less<>> names;
        for (const material_parameter& parameter : parameters)
        {
            if (!valid_material_identifier(parameter.name))
            {
                return "parameter '" + parameter.name + "' is not a valid name";
            }
            if (!names.insert(parameter.name).second)
            {
                return "'" + parameter.name + "' is declared twice";
            }
        }
        if (textures.size() > max_material_texture_slots)
        {
            return "it declares " + std::to_string(textures.size()) + " texture slots, more than the " +
                   std::to_string(max_material_texture_slots) + " a template may have";
        }
        if (keywords.size() > max_template_keywords)
        {
            return "it declares " + std::to_string(keywords.size()) + " keywords, more than the " +
                   std::to_string(max_template_keywords) + " a template may have";
        }
        std::set<std::string, std::less<>> keyword_names;
        for (const std::string& keyword : keywords)
        {
            if (!valid_material_identifier(keyword))
            {
                return "keyword '" + keyword + "' is not a valid name";
            }
            if (is_engine_keyword(keyword))
            {
                return "keyword '" + keyword + "' is an engine keyword";
            }
            if (!keyword_names.insert(keyword).second)
            {
                return "keyword '" + keyword + "' is declared twice";
            }
        }
        for (const material_texture_slot& slot : textures)
        {
            if (!valid_material_identifier(slot.name))
            {
                return "texture slot '" + slot.name + "' is not a valid name";
            }
            if (!names.insert(slot.name).second)
            {
                return "'" + slot.name + "' is declared twice";
            }
            if (slot.dimension != gpu::texture_dimension::d2 && slot.dimension != gpu::texture_dimension::cube)
            {
                return "texture slot '" + slot.name + "' is neither a 2D nor a cube texture";
            }
            if (!slot.keyword.empty() && !is_engine_keyword(slot.keyword) && keyword_names.count(slot.keyword) == 0)
            {
                return "texture slot '" + slot.name + "' names the unknown keyword '" + slot.keyword + "'";
            }
        }
        return std::nullopt;
    }

    uint32_t material_record_texture_words(std::size_t texture_count)
    {
        return std::max<uint32_t>(1u, static_cast<uint32_t>((2 * texture_count + 3) / 4));
    }

    uint32_t material_record_size(const material_parameter_layout& layout, std::size_t texture_count)
    {
        return layout.size + 16u * material_record_texture_words(texture_count);
    }

    gpu::shader_defines material_declaration_defines(const material_parameter_layout& layout,
                                                     const std::vector<material_texture_slot>& textures,
                                                     uint32_t material_set)
    {
        gpu::shader_defines defines;
        defines.emplace_back("AE_MATERIAL_SET", std::to_string(material_set));
        if (!layout.members.empty())
        {
            // The gaps the std140 / std430 layout leaves are spelt out as
            // padding members, so a compile that packs tighter (DXIL's
            // constant and structured buffers) lays the block out the same.
            std::string block;
            uint32_t at = 0;
            uint32_t pad = 0;
            const auto pad_to = [&](uint32_t offset)
            {
                for (; at < offset; at += 4)
                {
                    block += "uint ae_pad_" + std::to_string(pad++) + "; ";
                }
            };
            for (const material_parameter_member& member : layout.members)
            {
                pad_to(member.offset);
                block += material_parameter_type_name(member.type);
                block += ' ';
                block += member.name;
                block += "; ";
                at = member.offset + material_parameter_size(member.type);
            }
            pad_to(layout.size);
            block.pop_back();
            defines.emplace_back("AE_MATERIAL_PARAMS", std::move(block));
        }
        if (!textures.empty())
        {
            const std::string set = std::to_string(material_set);
            std::string declarations;
            for (uint32_t i = 0; i < textures.size(); ++i)
            {
                const material_texture_slot& slot = textures[i];
                const uint32_t binding = material_texture_binding(i);
                if (!declarations.empty())
                {
                    declarations += ' ';
                }
                const char* type = slot.dimension == gpu::texture_dimension::cube ? "TextureCube" : "Texture2D";
                declarations += "[[vk::binding(" + std::to_string(binding) + ", " + set + ")]] " + type +
                                " ae_texture_" + slot.name + ";";
                declarations += " [[vk::binding(" + std::to_string(binding + gpu::shader_bindings::sampler_offset) +
                                ", " + set + ")]] SamplerState ae_sampler_" + slot.name + ";";
            }
            defines.emplace_back("AE_MATERIAL_TEXTURES", std::move(declarations));
        }
        defines.emplace_back("AE_MATERIAL_TEXTURE_WORDS",
                             std::to_string(material_record_texture_words(textures.size())));
        for (uint32_t i = 0; i < textures.size(); ++i)
        {
            defines.emplace_back("AE_MATERIAL_TEXTURE_" + textures[i].name, std::to_string(i) + "u");
        }
        return defines;
    }

    std::vector<std::byte> carry_material_parameters(const material_parameter_layout& from,
                                                     std::span<const std::byte> values,
                                                     const material_parameter_layout& to)
    {
        std::vector<std::byte> carried = material_parameter_defaults(to);
        const std::vector<std::byte> from_defaults = material_parameter_defaults(from);
        for (const material_parameter_member& member : to.members)
        {
            const material_parameter_member* kept = from.find(member.name);
            if (kept == nullptr || kept->type != member.type)
            {
                continue;
            }
            const std::size_t size = material_parameter_size(member.type);
            if (kept->offset + size > values.size())
            {
                continue;
            }
            const std::byte* value = values.data() + kept->offset;
            if (std::memcmp(value, from_defaults.data() + kept->offset, size) == 0)
            {
                continue;
            }
            std::memcpy(carried.data() + member.offset, value, size);
        }
        return carried;
    }

    std::vector<std::size_t> carry_material_textures(const std::vector<material_texture_slot>& from,
                                                     const std::vector<material_texture_slot>& to)
    {
        std::vector<std::size_t> sources;
        sources.reserve(to.size());
        for (const material_texture_slot& slot : to)
        {
            const auto kept = std::find_if(from.begin(),
                                           from.end(),
                                           [&slot](const material_texture_slot& old)
                                           { return old.name == slot.name && old.dimension == slot.dimension; });
            sources.push_back(static_cast<std::size_t>(kept - from.begin()));
        }
        return sources;
    }

    uint32_t carry_template_keywords(uint32_t keywords,
                                     const std::vector<std::string>& from,
                                     uint32_t texture_keywords,
                                     const std::vector<std::string>& to)
    {
        constexpr uint32_t engine_bits = template_keyword_bit(0) - 1u;
        uint32_t carried = keywords & engine_bits & ~texture_keywords;
        for (std::size_t i = 0; i < from.size(); ++i)
        {
            const uint32_t bit = template_keyword_bit(static_cast<uint32_t>(i));
            if ((keywords & bit) == 0 || (texture_keywords & bit) != 0)
            {
                continue;
            }
            const auto kept = std::find(to.begin(), to.end(), from[i]);
            if (kept != to.end())
            {
                carried |= template_keyword_bit(static_cast<uint32_t>(kept - to.begin()));
            }
        }
        return carried;
    }
} // namespace rendering_engine
