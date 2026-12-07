// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/metal/mtl_shader_translate.hpp>

#include <algorithm>
#include <exception>
#include <utility>

#include <spirv_msl.hpp>

namespace rendering_engine::gpu::backend::metal
{
    uint32_t msl_entry_buffer_indices(std::string_view source, std::string_view entry_point)
    {
        // The entry point's declaration is the line that opens with its
        // stage qualifier and names it before its parameter list.
        size_t line = 0;
        size_t open = std::string_view::npos;
        while (line < source.size())
        {
            const size_t end = std::min(source.find('\n', line), source.size());
            const std::string_view text = source.substr(line, end - line);
            const bool qualified = text.starts_with("vertex ") || text.starts_with("fragment ") ||
                                   text.starts_with("kernel ") || text.starts_with("[[object]] ") ||
                                   text.starts_with("[[mesh]] ");
            const size_t name = text.find(std::string{entry_point} + "(");
            if (qualified && name != std::string_view::npos)
            {
                open = line + name + entry_point.size();
                break;
            }
            line = end + 1;
        }
        if (open == std::string_view::npos)
        {
            return 0;
        }
        // The parameters run to the parenthesis that closes the list.
        int depth = 0;
        size_t close = open;
        for (; close < source.size(); ++close)
        {
            if (source[close] == '(')
            {
                ++depth;
            }
            else if (source[close] == ')' && --depth == 0)
            {
                break;
            }
        }
        const std::string_view parameters = source.substr(open, close - open);
        constexpr std::string_view marker = "[[buffer(";
        uint32_t indices = 0;
        for (size_t at = parameters.find(marker); at != std::string_view::npos; at = parameters.find(marker, at + 1))
        {
            uint32_t index = 0;
            size_t digit = at + marker.size();
            while (digit < parameters.size() && parameters[digit] >= '0' && parameters[digit] <= '9')
            {
                index = index * 10 + static_cast<uint32_t>(parameters[digit] - '0');
                ++digit;
            }
            if (index < 32)
            {
                indices |= 1u << index;
            }
        }
        return indices;
    }

    namespace
    {
        std::optional<spv::ExecutionModel> execution_model(shader_stage stage)
        {
            switch (stage)
            {
            case shader_stage::vertex:
                return spv::ExecutionModelVertex;
            case shader_stage::fragment:
                return spv::ExecutionModelFragment;
            case shader_stage::compute:
                return spv::ExecutionModelGLCompute;
            case shader_stage::task:
                return spv::ExecutionModelTaskEXT;
            case shader_stage::mesh:
                return spv::ExecutionModelMeshEXT;
            case shader_stage::geometry:
            case shader_stage::tessellation_control:
            case shader_stage::tessellation_evaluation:
                break;
            }
            return std::nullopt;
        }

        spirv_cross::MSLResourceBinding resource_binding(spv::ExecutionModel model,
                                                         uint32_t set,
                                                         uint32_t binding,
                                                         spirv_cross::SPIRType::BaseType type)
        {
            spirv_cross::MSLResourceBinding resource{};
            resource.stage = model;
            resource.desc_set = set;
            resource.binding = binding;
            resource.basetype = type;
            resource.count = 1;
            return resource;
        }

        // The descriptor sets @p compiler's module reads.
        std::vector<uint32_t> used_sets(const spirv_cross::CompilerMSL& compiler)
        {
            const spirv_cross::ShaderResources resources = compiler.get_shader_resources();
            std::vector<uint32_t> sets;
            auto collect = [&](const spirv_cross::SmallVector<spirv_cross::Resource>& list)
            {
                for (const spirv_cross::Resource& resource : list)
                {
                    if (compiler.has_decoration(resource.id, spv::DecorationDescriptorSet))
                    {
                        sets.push_back(compiler.get_decoration(resource.id, spv::DecorationDescriptorSet));
                    }
                }
            };
            collect(resources.uniform_buffers);
            collect(resources.storage_buffers);
            collect(resources.storage_images);
            collect(resources.sampled_images);
            collect(resources.separate_images);
            collect(resources.separate_samplers);
            collect(resources.acceleration_structures);
            std::sort(sets.begin(), sets.end());
            sets.erase(std::unique(sets.begin(), sets.end()), sets.end());
            return sets;
        }

        // The size and alignment of @p type laid out as MSL lays out a
        // struct in threadgroup memory: a three-component vector as large
        // as a four-component one, an array at a stride of its element's
        // size rounded to its alignment, a struct's members in order at
        // their alignment.
        std::pair<size_t, size_t> msl_layout(const spirv_cross::Compiler& compiler, const spirv_cross::SPIRType& type)
        {
            const auto round_up = [](size_t value, size_t alignment)
            { return alignment == 0 ? value : (value + alignment - 1) / alignment * alignment; };
            size_t size = 0;
            size_t alignment = 1;
            if (type.basetype == spirv_cross::SPIRType::Struct)
            {
                for (const spirv_cross::TypeID member : type.member_types)
                {
                    const auto [member_size, member_alignment] = msl_layout(compiler, compiler.get_type(member));
                    size = round_up(size, member_alignment) + member_size;
                    alignment = std::max(alignment, member_alignment);
                }
                size = round_up(size, alignment);
            }
            else
            {
                const size_t scalar = std::max<size_t>(type.width / 8, 1);
                const size_t column = scalar * (type.vecsize == 3 ? 4 : type.vecsize);
                size = column * type.columns;
                alignment = column;
            }
            for (size_t dimension = 0; dimension < type.array.size(); ++dimension)
            {
                // A size given by a specialisation constant counts as one.
                const size_t count =
                    type.array_size_literal[dimension] ? std::max<size_t>(type.array[dimension], 1) : 1;
                size = round_up(size, alignment) * count;
            }
            return {size, alignment};
        }

        // The bytes of the payload a task stage hands its mesh workgroups:
        // the task-payload variables its entry point lists, 0 when it
        // declares none.
        uint32_t task_payload_size(spirv_cross::CompilerMSL& compiler)
        {
            const spirv_cross::SmallVector<spirv_cross::EntryPoint> entry_points =
                compiler.get_entry_points_and_stages();
            if (entry_points.empty())
            {
                return 0;
            }
            size_t size = 0;
            for (const spirv_cross::VariableID variable :
                 compiler.get_entry_point(entry_points[0].name, entry_points[0].execution_model).interface_variables)
            {
                if (compiler.get_storage_class(variable) == spv::StorageClassTaskPayloadWorkgroupEXT)
                {
                    size += msl_layout(compiler, compiler.get_type_from_variable(variable)).first;
                }
            }
            return static_cast<uint32_t>(size);
        }
    } // namespace

    std::optional<msl_shader> translate_to_msl(std::span<const uint32_t> spirv,
                                               shader_stage stage,
                                               std::span<const argument_layout* const> groups,
                                               std::string& error)
    {
        const std::optional<spv::ExecutionModel> model = execution_model(stage);
        if (!model.has_value())
        {
            error = "Metal runs vertex, fragment, compute, task and mesh shaders only";
            return std::nullopt;
        }
        try
        {
            spirv_cross::CompilerMSL compiler{std::vector<uint32_t>(spirv.begin(), spirv.end())};

            for (const uint32_t set : used_sets(compiler))
            {
                if (set >= groups.size() || groups[set] == nullptr)
                {
                    error = "the shader reads bind group " + std::to_string(set) + ", which the pipeline does not name";
                    return std::nullopt;
                }
            }

            spirv_cross::CompilerMSL::Options options = compiler.get_msl_options();
            options.platform = spirv_cross::CompilerMSL::Options::macOS;
            options.set_msl_version(3, 0);
            options.argument_buffers = true;
            options.argument_buffers_tier = spirv_cross::CompilerMSL::Options::ArgumentBuffersTier::Tier2;
            options.pad_argument_buffer_resources = true;
            options.dynamic_offsets_buffer_index = dynamic_offset_buffer_index;
            options.buffer_size_buffer_index = buffer_size_buffer_index;
            compiler.set_msl_options(options);

            for (uint32_t set = 0; set < groups.size(); ++set)
            {
                const argument_layout* const layout = groups[set];
                if (layout == nullptr)
                {
                    continue;
                }
                compiler.set_argument_buffer_device_address_space(set, true);
                for (const argument_slot& slot : layout->slots)
                {
                    switch (slot.kind)
                    {
                    case binding_kind::uniform_buffer:
                    case binding_kind::storage_buffer:
                    {
                        spirv_cross::MSLResourceBinding resource =
                            resource_binding(*model, set, slot.binding, spirv_cross::SPIRType::Void);
                        resource.msl_buffer = slot.member;
                        compiler.add_msl_resource_binding(resource);
                        if (slot.dynamic_offset)
                        {
                            compiler.add_dynamic_buffer(
                                set, slot.binding, set * max_dynamic_offsets_per_group + slot.dynamic_index);
                        }
                        break;
                    }
                    case binding_kind::texture:
                    {
                        spirv_cross::MSLResourceBinding image =
                            resource_binding(*model, set, slot.binding, spirv_cross::SPIRType::Image);
                        image.msl_texture = slot.member;
                        if (!slot.has_sampler)
                        {
                            // Read through another slot's sampler.
                            compiler.add_msl_resource_binding(image);
                            break;
                        }
                        // A combined image-sampler at the binding reads both members.
                        image.msl_sampler = slot.sampler_member;
                        compiler.add_msl_resource_binding(image);
                        spirv_cross::MSLResourceBinding sampler = resource_binding(
                            *model, set, sampler_binding(slot.binding), spirv_cross::SPIRType::Sampler);
                        sampler.msl_sampler = slot.sampler_member;
                        compiler.add_msl_resource_binding(sampler);
                        break;
                    }
                    case binding_kind::storage_texture:
                    {
                        spirv_cross::MSLResourceBinding image =
                            resource_binding(*model, set, slot.binding, spirv_cross::SPIRType::Image);
                        image.msl_texture = slot.member;
                        compiler.add_msl_resource_binding(image);
                        break;
                    }
                    case binding_kind::acceleration_structure:
                    {
                        // The structure's resource ID in its member. It is
                        // declared as a buffer-indexed resource, the one kind
                        // every SPIRV-Cross release pads argument buffers for;
                        // inline_acceleration_structure_members gives the
                        // member its structure type.
                        spirv_cross::MSLResourceBinding structure =
                            resource_binding(*model, set, slot.binding, spirv_cross::SPIRType::Void);
                        structure.msl_buffer = slot.member;
                        compiler.add_msl_resource_binding(structure);
                        break;
                    }
                    case binding_kind::sampler:
                        break;
                    }
                }
            }

            spirv_cross::MSLResourceBinding push = resource_binding(
                *model, spirv_cross::kPushConstDescSet, spirv_cross::kPushConstBinding, spirv_cross::SPIRType::Void);
            push.msl_buffer = push_constant_buffer_index;
            compiler.add_msl_resource_binding(push);

            msl_shader shader{};
            if (stage == shader_stage::task)
            {
                // Read before the translation, which moves the payload into
                // the object function's parameters.
                shader.payload_size = task_payload_size(compiler);
            }
            shader.source = inline_acceleration_structure_members(compiler.compile());
            const spirv_cross::SmallVector<spirv_cross::EntryPoint> entry_points =
                compiler.get_entry_points_and_stages();
            if (entry_points.empty())
            {
                error = "the module has no entry point";
                return std::nullopt;
            }
            shader.entry_point =
                compiler.get_cleansed_entry_point_name(entry_points[0].name, entry_points[0].execution_model);
            if (stage == shader_stage::compute || stage == shader_stage::task || stage == shader_stage::mesh)
            {
                for (uint32_t axis = 0; axis < 3; ++axis)
                {
                    shader.workgroup_size[axis] =
                        std::max(compiler.get_execution_mode_argument(spv::ExecutionModeLocalSize, axis), 1u);
                }
            }
            shader.needs_buffer_sizes = compiler.needs_buffer_size_buffer();
            shader.buffer_indices = msl_entry_buffer_indices(shader.source, shader.entry_point);
            return shader;
        }
        catch (const std::exception& failure)
        {
            error = failure.what();
            return std::nullopt;
        }
    }
} // namespace rendering_engine::gpu::backend::metal
