// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/spirv_reflection.hpp>

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace rendering_engine::gpu
{
    namespace
    {
        constexpr uint32_t spirv_magic = 0x07230203u;
        constexpr std::size_t header_words = 5;

        // The opcodes, decorations and storage classes the reflection
        // reads (the SPIR-V specification's numbering).
        constexpr uint32_t op_name = 5;
        constexpr uint32_t op_entry_point = 15;
        constexpr uint32_t op_type_int = 21;
        constexpr uint32_t op_type_float = 22;
        constexpr uint32_t op_type_vector = 23;
        constexpr uint32_t op_type_matrix = 24;
        constexpr uint32_t op_type_image = 25;
        constexpr uint32_t op_type_sampler = 26;
        constexpr uint32_t op_type_sampled_image = 27;
        constexpr uint32_t op_type_array = 28;
        constexpr uint32_t op_type_runtime_array = 29;
        constexpr uint32_t op_type_struct = 30;
        constexpr uint32_t op_type_pointer = 32;
        constexpr uint32_t op_type_acceleration_structure = 5341;
        constexpr uint32_t op_constant = 43;
        constexpr uint32_t op_variable = 59;
        constexpr uint32_t op_decorate = 71;
        constexpr uint32_t op_member_decorate = 72;

        constexpr uint32_t decoration_block = 2;
        constexpr uint32_t decoration_buffer_block = 3;
        constexpr uint32_t decoration_array_stride = 6;
        constexpr uint32_t decoration_matrix_stride = 7;
        constexpr uint32_t decoration_location = 30;
        constexpr uint32_t decoration_binding = 33;
        constexpr uint32_t decoration_descriptor_set = 34;
        constexpr uint32_t decoration_offset = 35;

        constexpr uint32_t storage_uniform_constant = 0;
        constexpr uint32_t storage_input = 1;
        constexpr uint32_t storage_uniform = 2;
        constexpr uint32_t storage_push_constant = 9;
        constexpr uint32_t storage_storage_buffer = 12;

        // What the reflection keeps of a module's instructions, by result id.
        struct type_info
        {
            uint32_t opcode{0};
            std::vector<uint32_t> operands;
        };

        struct module_info
        {
            std::unordered_map<uint32_t, type_info> types;
            std::unordered_map<uint32_t, uint32_t> constants;
            std::unordered_map<uint32_t, std::string> names;
            std::unordered_map<uint32_t, uint32_t> sets;
            std::unordered_map<uint32_t, uint32_t> bindings;
            std::unordered_map<uint32_t, uint32_t> array_strides;
            std::unordered_map<uint32_t, uint32_t> locations;
            // Every variable an entry point's interface names.
            std::unordered_set<uint32_t> interface_variables;
            std::unordered_map<uint32_t, bool> blocks;
            std::unordered_map<uint32_t, bool> buffer_blocks;
            // (struct id, member) -> offset / matrix stride
            std::unordered_map<uint64_t, uint32_t> member_offsets;
            std::unordered_map<uint64_t, uint32_t> member_matrix_strides;
            // variable id -> (pointer type id, storage class)
            std::vector<std::pair<uint32_t, std::pair<uint32_t, uint32_t>>> variables;
        };

        uint64_t member_key(uint32_t id, uint32_t member)
        {
            return (static_cast<uint64_t>(id) << 32u) | member;
        }

        std::string literal_string(std::span<const uint32_t> words)
        {
            std::string text;
            for (const uint32_t word : words)
            {
                for (uint32_t shift = 0; shift < 32; shift += 8)
                {
                    const auto c = static_cast<char>((word >> shift) & 0xFFu);
                    if (c == '\0')
                    {
                        return text;
                    }
                    text += c;
                }
            }
            return text;
        }

        const type_info* find_type(const module_info& module, uint32_t id)
        {
            const auto found = module.types.find(id);
            return found == module.types.end() ? nullptr : &found->second;
        }

        // The number of consecutive locations a stage input of type id takes:
        // one per vector or scalar (two for a 64-bit vector of three or four
        // components), one per column of a matrix, and the element's count
        // per element of an array.
        uint32_t location_count(const module_info& module, uint32_t id, int depth = 0)
        {
            const type_info* type = find_type(module, id);
            if (type == nullptr || depth > 16)
            {
                return 1;
            }
            switch (type->opcode)
            {
            case op_type_vector:
            {
                if (type->operands.size() < 2)
                {
                    return 1;
                }
                const type_info* component = find_type(module, type->operands[0]);
                const bool wide = component != nullptr && !component->operands.empty() && component->operands[0] == 64;
                return wide && type->operands[1] > 2 ? 2 : 1;
            }
            case op_type_matrix:
                return type->operands.size() < 2
                           ? 1
                           : type->operands[1] * location_count(module, type->operands[0], depth + 1);
            case op_type_array:
            {
                if (type->operands.size() < 2)
                {
                    return 1;
                }
                const auto length = module.constants.find(type->operands[1]);
                return length == module.constants.end()
                           ? 1
                           : length->second * location_count(module, type->operands[0], depth + 1);
            }
            case op_type_struct:
            {
                uint32_t count = 0;
                for (const uint32_t member : type->operands)
                {
                    count += location_count(module, member, depth + 1);
                }
                return count;
            }
            default:
                return 1;
            }
        }

        // The type under any arrays of it: a binding's resource type.
        const type_info* element_type(const module_info& module, uint32_t id, uint32_t& element_id)
        {
            element_id = id;
            const type_info* type = find_type(module, id);
            while (type != nullptr && (type->opcode == op_type_array || type->opcode == op_type_runtime_array) &&
                   !type->operands.empty())
            {
                element_id = type->operands[0];
                type = find_type(module, element_id);
            }
            return type;
        }

        // The size in bytes a value of type id occupies in a block laid out by
        // its decorations; 0 for a type it cannot size.
        uint32_t type_size(const module_info& module, uint32_t id, uint32_t matrix_stride, int depth = 0)
        {
            const type_info* type = find_type(module, id);
            if (type == nullptr || depth > 16)
            {
                return 0;
            }
            switch (type->opcode)
            {
            case op_type_int:
            case op_type_float:
                return type->operands.empty() ? 0 : type->operands[0] / 8;
            case op_type_vector:
                return type->operands.size() < 2
                           ? 0
                           : type_size(module, type->operands[0], 0, depth + 1) * type->operands[1];
            case op_type_matrix:
            {
                if (type->operands.size() < 2)
                {
                    return 0;
                }
                const uint32_t columns = type->operands[1];
                const uint32_t column = type_size(module, type->operands[0], 0, depth + 1);
                return matrix_stride != 0 ? matrix_stride * (columns - 1) + column : column * columns;
            }
            case op_type_array:
            {
                if (type->operands.size() < 2)
                {
                    return 0;
                }
                const auto length = module.constants.find(type->operands[1]);
                const auto stride = module.array_strides.find(id);
                if (length == module.constants.end() || stride == module.array_strides.end())
                {
                    return 0;
                }
                return stride->second * length->second;
            }
            case op_type_struct:
            {
                uint32_t end = 0;
                for (uint32_t member = 0; member < type->operands.size(); ++member)
                {
                    const auto offset = module.member_offsets.find(member_key(id, member));
                    if (offset == module.member_offsets.end())
                    {
                        continue;
                    }
                    const auto stride = module.member_matrix_strides.find(member_key(id, member));
                    const uint32_t size = type_size(module,
                                                    type->operands[member],
                                                    stride == module.member_matrix_strides.end() ? 0 : stride->second,
                                                    depth + 1);
                    end = std::max(end, offset->second + size);
                }
                return end;
            }
            default:
                return 0;
            }
        }

        std::optional<module_info> parse(std::span<const uint32_t> spirv)
        {
            if (spirv.size() < header_words || spirv[0] != spirv_magic)
            {
                return std::nullopt;
            }
            module_info module;
            std::size_t word = header_words;
            while (word < spirv.size())
            {
                const uint32_t count = spirv[word] >> 16u;
                const uint32_t opcode = spirv[word] & 0xFFFFu;
                if (count == 0 || word + count > spirv.size())
                {
                    return std::nullopt;
                }
                const std::span<const uint32_t> operands = spirv.subspan(word + 1, count - 1);
                switch (opcode)
                {
                case op_name:
                    if (!operands.empty())
                    {
                        module.names[operands[0]] = literal_string(operands.subspan(1));
                    }
                    break;
                case op_entry_point:
                {
                    // Execution model, entry point id, the name (a literal
                    // string ending in the word that holds its terminating
                    // zero), then the interface's variables.
                    std::size_t operand = 2;
                    while (operand < operands.size())
                    {
                        const uint32_t name_word = operands[operand++];
                        if ((name_word & 0xFFu) == 0 || (name_word & 0xFF00u) == 0 || (name_word & 0xFF0000u) == 0 ||
                            (name_word & 0xFF000000u) == 0)
                        {
                            break;
                        }
                    }
                    for (; operand < operands.size(); ++operand)
                    {
                        module.interface_variables.insert(operands[operand]);
                    }
                    break;
                }
                case op_type_int:
                case op_type_float:
                case op_type_vector:
                case op_type_matrix:
                case op_type_image:
                case op_type_sampler:
                case op_type_sampled_image:
                case op_type_array:
                case op_type_runtime_array:
                case op_type_struct:
                case op_type_pointer:
                case op_type_acceleration_structure:
                    if (!operands.empty())
                    {
                        module.types[operands[0]] =
                            type_info{opcode, std::vector<uint32_t>(operands.begin() + 1, operands.end())};
                    }
                    break;
                case op_constant:
                    // Result type, result id, the value's low word.
                    if (operands.size() >= 3)
                    {
                        module.constants[operands[1]] = operands[2];
                    }
                    break;
                case op_variable:
                    // Result type, result id, storage class.
                    if (operands.size() >= 3)
                    {
                        module.variables.emplace_back(operands[1], std::make_pair(operands[0], operands[2]));
                    }
                    break;
                case op_decorate:
                    if (operands.size() >= 2)
                    {
                        const uint32_t target = operands[0];
                        const uint32_t decoration = operands[1];
                        const uint32_t value = operands.size() >= 3 ? operands[2] : 0;
                        if (decoration == decoration_descriptor_set)
                        {
                            module.sets[target] = value;
                        }
                        else if (decoration == decoration_binding)
                        {
                            module.bindings[target] = value;
                        }
                        else if (decoration == decoration_array_stride)
                        {
                            module.array_strides[target] = value;
                        }
                        else if (decoration == decoration_location)
                        {
                            module.locations[target] = value;
                        }
                        else if (decoration == decoration_block)
                        {
                            module.blocks[target] = true;
                        }
                        else if (decoration == decoration_buffer_block)
                        {
                            module.buffer_blocks[target] = true;
                        }
                    }
                    break;
                case op_member_decorate:
                    if (operands.size() >= 4)
                    {
                        if (operands[2] == decoration_offset)
                        {
                            module.member_offsets[member_key(operands[0], operands[1])] = operands[3];
                        }
                        else if (operands[2] == decoration_matrix_stride)
                        {
                            module.member_matrix_strides[member_key(operands[0], operands[1])] = operands[3];
                        }
                    }
                    break;
                default:
                    break;
                }
                word += count;
            }
            return module;
        }

        const char* kind_name(reflected_kind kind)
        {
            switch (kind)
            {
            case reflected_kind::uniform_buffer:
                return "a uniform buffer";
            case reflected_kind::storage_buffer:
                return "a storage buffer";
            case reflected_kind::texture:
                return "a texture";
            case reflected_kind::storage_texture:
                return "a storage texture";
            case reflected_kind::sampler:
                return "a sampler";
            case reflected_kind::combined_texture_sampler:
                return "a combined texture and sampler";
            case reflected_kind::acceleration_structure:
                return "an acceleration structure";
            }
            return "a resource";
        }

        const char* kind_name(binding_kind kind)
        {
            switch (kind)
            {
            case binding_kind::uniform_buffer:
                return "a uniform buffer";
            case binding_kind::storage_buffer:
                return "a storage buffer";
            case binding_kind::texture:
                return "a texture";
            case binding_kind::storage_texture:
                return "a storage texture";
            case binding_kind::sampler:
                return "a sampler";
            case binding_kind::acceleration_structure:
                return "an acceleration structure";
            }
            return "a resource";
        }

        bool kinds_agree(reflected_kind shader, binding_kind layout)
        {
            switch (shader)
            {
            case reflected_kind::uniform_buffer:
                return layout == binding_kind::uniform_buffer;
            case reflected_kind::storage_buffer:
                return layout == binding_kind::storage_buffer;
            case reflected_kind::texture:
                return layout == binding_kind::texture;
            case reflected_kind::storage_texture:
                return layout == binding_kind::storage_texture;
            case reflected_kind::sampler:
                return layout == binding_kind::sampler;
            case reflected_kind::combined_texture_sampler:
                return false;
            case reflected_kind::acceleration_structure:
                return layout == binding_kind::acceleration_structure;
            }
            return false;
        }

        const char* stage_name(shader_stage stage)
        {
            switch (stage)
            {
            case shader_stage::vertex:
                return "vertex";
            case shader_stage::fragment:
                return "fragment";
            case shader_stage::geometry:
                return "geometry";
            case shader_stage::tessellation_control:
                return "tessellation control";
            case shader_stage::tessellation_evaluation:
                return "tessellation evaluation";
            case shader_stage::compute:
                return "compute";
            case shader_stage::task:
                return "task";
            case shader_stage::mesh:
                return "mesh";
            }
            return "unknown";
        }
    } // namespace

    shader_stages shader_stage_bit(shader_stage stage)
    {
        switch (stage)
        {
        case shader_stage::vertex:
            return shader_stages_vertex;
        case shader_stage::fragment:
            return shader_stages_fragment;
        case shader_stage::geometry:
            return shader_stages_geometry;
        case shader_stage::tessellation_control:
            return shader_stages_tessellation_control;
        case shader_stage::tessellation_evaluation:
            return shader_stages_tessellation_evaluation;
        case shader_stage::compute:
            return shader_stages_compute;
        case shader_stage::task:
            return shader_stages_task;
        case shader_stage::mesh:
            return shader_stages_mesh;
        }
        return 0;
    }

    std::optional<shader_reflection> reflect_spirv(std::span<const uint32_t> spirv)
    {
        const std::optional<module_info> parsed = parse(spirv);
        if (!parsed.has_value())
        {
            return std::nullopt;
        }
        const module_info& module = *parsed;

        shader_reflection reflection;
        for (const auto& [variable, pointer_and_class] : module.variables)
        {
            const auto [pointer_id, storage_class] = pointer_and_class;
            const type_info* pointer = find_type(module, pointer_id);
            if (pointer == nullptr || pointer->opcode != op_type_pointer || pointer->operands.size() < 2)
            {
                continue;
            }
            uint32_t element_id = 0;
            const type_info* element = element_type(module, pointer->operands[1], element_id);
            if (element == nullptr)
            {
                continue;
            }

            if (storage_class == storage_push_constant)
            {
                reflection.push_constant_bytes =
                    std::max(reflection.push_constant_bytes, type_size(module, pointer->operands[1], 0));
                continue;
            }

            if (storage_class == storage_input)
            {
                const auto location = module.locations.find(variable);
                if (location != module.locations.end() && module.interface_variables.contains(variable))
                {
                    const uint32_t count = location_count(module, pointer->operands[1]);
                    for (uint32_t i = 0; i < count; ++i)
                    {
                        reflection.input_locations.push_back(location->second + i);
                    }
                }
                continue;
            }

            const auto set = module.sets.find(variable);
            const auto binding = module.bindings.find(variable);
            if (set == module.sets.end() || binding == module.bindings.end())
            {
                continue;
            }

            std::optional<reflected_kind> kind;
            if (storage_class == storage_uniform_constant)
            {
                if (element->opcode == op_type_sampler)
                {
                    kind = reflected_kind::sampler;
                }
                else if (element->opcode == op_type_acceleration_structure)
                {
                    kind = reflected_kind::acceleration_structure;
                }
                else if (element->opcode == op_type_sampled_image)
                {
                    kind = reflected_kind::combined_texture_sampler;
                }
                else if (element->opcode == op_type_image && element->operands.size() >= 6)
                {
                    // The Sampled operand: 1 a sampled image, 2 a storage image.
                    kind = element->operands[5] == 2 ? reflected_kind::storage_texture : reflected_kind::texture;
                }
            }
            else if (storage_class == storage_storage_buffer)
            {
                kind = reflected_kind::storage_buffer;
            }
            else if (storage_class == storage_uniform)
            {
                kind = module.buffer_blocks.contains(element_id) ? reflected_kind::storage_buffer
                                                                 : reflected_kind::uniform_buffer;
            }
            if (!kind.has_value())
            {
                continue;
            }

            reflected_binding entry;
            entry.group = set->second;
            entry.binding = binding->second;
            entry.kind = *kind;
            if (const auto name = module.names.find(variable); name != module.names.end())
            {
                entry.name = name->second;
            }
            reflection.bindings.push_back(std::move(entry));
        }
        std::sort(reflection.bindings.begin(),
                  reflection.bindings.end(),
                  [](const reflected_binding& a, const reflected_binding& b)
                  { return a.group != b.group ? a.group < b.group : a.binding < b.binding; });
        std::sort(reflection.input_locations.begin(), reflection.input_locations.end());
        reflection.input_locations.erase(
            std::unique(reflection.input_locations.begin(), reflection.input_locations.end()),
            reflection.input_locations.end());
        return reflection;
    }

    std::string check_pipeline_bindings(std::span<const reflected_stage> stages,
                                        std::span<const bind_group_layout_descriptor* const> groups,
                                        uint32_t push_constant_bytes)
    {
        std::string problems;
        const auto report = [&problems](shader_stage stage, const reflected_binding& binding, const std::string& what)
        {
            problems += "the ";
            problems += stage_name(stage);
            problems += " stage's ";
            problems += binding.name.empty() ? std::string{"resource"} : "'" + binding.name + "'";
            problems += " (group " + std::to_string(binding.group) + ", binding " + std::to_string(binding.binding) +
                        ", " + kind_name(binding.kind) + ") " + what + "\n";
        };

        for (const reflected_stage& stage : stages)
        {
            if (stage.reflection == nullptr)
            {
                continue;
            }
            for (const reflected_binding& binding : stage.reflection->bindings)
            {
                if (binding.kind == reflected_kind::combined_texture_sampler)
                {
                    report(stage.stage,
                           binding,
                           "has no slot in the binding model, which binds textures and samplers separately");
                    continue;
                }
                if (binding.group >= groups.size() || groups[binding.group] == nullptr)
                {
                    report(stage.stage, binding, "is in a group the pipeline declares no layout for");
                    continue;
                }
                // A sampler at a texture slot's sampler binding is declared
                // by that texture entry; the layout lists only the texture.
                const bool texture_sampler =
                    binding.kind == reflected_kind::sampler && binding.binding >= sampler_binding_offset;
                const uint32_t layout_binding =
                    texture_sampler ? binding.binding - sampler_binding_offset : binding.binding;
                const std::vector<bind_group_layout_entry>& entries = groups[binding.group]->entries;
                const auto entry = std::find_if(entries.begin(),
                                                entries.end(),
                                                [layout_binding](const bind_group_layout_entry& e)
                                                { return e.binding == layout_binding; });
                if (entry == entries.end())
                {
                    report(stage.stage, binding, "is not in its group's layout");
                    continue;
                }
                if (texture_sampler && entry->kind != binding_kind::texture)
                {
                    report(stage.stage,
                           binding,
                           "is the sampler binding of a slot the layout declares as " +
                               std::string{kind_name(entry->kind)} + ", not a texture");
                    continue;
                }
                if (texture_sampler && !entry->own_sampler)
                {
                    report(stage.stage,
                           binding,
                           "is the sampler binding of a texture slot the layout gives no sampler of its own");
                    continue;
                }
                if (!texture_sampler && !kinds_agree(binding.kind, entry->kind))
                {
                    report(stage.stage,
                           binding,
                           std::string{"is declared as "} + kind_name(entry->kind) + " by the layout");
                    continue;
                }
                if ((entry->stages & shader_stage_bit(stage.stage)) == 0u)
                {
                    report(stage.stage, binding, "is not marked for the stage in the layout");
                }
            }
            if (stage.reflection->push_constant_bytes > push_constant_bytes)
            {
                problems += "the ";
                problems += stage_name(stage.stage);
                problems += " stage reads " + std::to_string(stage.reflection->push_constant_bytes) +
                            " bytes of push constants, past the pipeline's " + std::to_string(push_constant_bytes) +
                            "\n";
            }
        }
        return problems;
    }
} // namespace rendering_engine::gpu
