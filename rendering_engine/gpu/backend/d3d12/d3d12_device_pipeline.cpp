// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device_pipeline.cpp
 * @brief @c d3d12_device's root signatures and pipeline state objects.
 *
 * A pipeline's root signature follows its bind-group layouts (see
 * d3d12_device_bind_group.cpp): per group, a CBV/SRV/UAV descriptor
 * table in register space @c g with every entry at its binding number, a
 * sampler table with each texture's sampler at the binding plus
 * @c sampler_binding_offset (none for a texture without its own sampler),
 * and a root CBV per dynamic uniform buffer;
 * ahead of them, the push-constant block as root constants at
 * @c b0, space @ref push_constant_space. A graphics pipeline compiles one
 * pipeline state per set of attachment formats it is drawn into, when it
 * names them or on first use; the shader compiler has put every resource
 * at that register and every varying at the semantic @c LOC<location>,
 * so the input layout names the vertex attributes @c LOC by location: the
 * attributes of the pipeline's vertex buffer layouts at the locations the
 * vertex stage's input signature declares (vertex_input.hpp), each buffer
 * keeping its stride. A mesh pipeline's state is created from a pipeline
 * state stream of its task, mesh and pixel stages and the same
 * fixed-function state, with no input layout (d3d12_pipeline_cache.hpp).
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#include <algorithm>
#include <string>

#include <core/hash.hpp>
#include <core/log.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_translate.hpp>
#include <rendering_engine/gpu/vertex_input.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        D3D12_SHADER_BYTECODE bytecode(const d3d12_shader_module* module)
        {
            if (module == nullptr || module->dxil.empty())
            {
                return D3D12_SHADER_BYTECODE{nullptr, 0};
            }
            return D3D12_SHADER_BYTECODE{module->dxil.data(), module->dxil.size()};
        }

        D3D12_RENDER_TARGET_BLEND_DESC blend_desc(const blend_state& blend)
        {
            D3D12_RENDER_TARGET_BLEND_DESC out{};
            out.BlendEnable = blend.enabled ? TRUE : FALSE;
            out.SrcBlend = d3d12_blend(blend.src);
            out.DestBlend = d3d12_blend(blend.dst);
            out.BlendOp = d3d12_blend_op(blend.op);
            out.SrcBlendAlpha = d3d12_blend(blend.src);
            out.DestBlendAlpha = d3d12_blend(blend.dst);
            out.BlendOpAlpha = d3d12_blend_op(blend.op);
            // Alpha factors may not name a colour: the colour factors of a
            // colour-reading blend read their alpha counterparts.
            const auto alpha_factor = [](D3D12_BLEND factor)
            {
                switch (factor)
                {
                case D3D12_BLEND_SRC_COLOR:
                    return D3D12_BLEND_SRC_ALPHA;
                case D3D12_BLEND_INV_SRC_COLOR:
                    return D3D12_BLEND_INV_SRC_ALPHA;
                case D3D12_BLEND_DEST_COLOR:
                    return D3D12_BLEND_DEST_ALPHA;
                case D3D12_BLEND_INV_DEST_COLOR:
                    return D3D12_BLEND_INV_DEST_ALPHA;
                default:
                    return factor;
                }
            };
            out.SrcBlendAlpha = alpha_factor(out.SrcBlendAlpha);
            out.DestBlendAlpha = alpha_factor(out.DestBlendAlpha);
            out.LogicOp = D3D12_LOGIC_OP_NOOP;
            UINT8 mask = 0;
            mask |= (blend.write_mask & color_write_red) != 0u ? D3D12_COLOR_WRITE_ENABLE_RED : 0;
            mask |= (blend.write_mask & color_write_green) != 0u ? D3D12_COLOR_WRITE_ENABLE_GREEN : 0;
            mask |= (blend.write_mask & color_write_blue) != 0u ? D3D12_COLOR_WRITE_ENABLE_BLUE : 0;
            mask |= (blend.write_mask & color_write_alpha) != 0u ? D3D12_COLOR_WRITE_ENABLE_ALPHA : 0;
            out.RenderTargetWriteMask = mask;
            return out;
        }

        D3D12_DEPTH_STENCILOP_DESC stencil_face(const stencil_face_state& face)
        {
            D3D12_DEPTH_STENCILOP_DESC out{};
            out.StencilFailOp = d3d12_stencil_op(face.fail_op);
            out.StencilDepthFailOp = d3d12_stencil_op(face.depth_fail_op);
            out.StencilPassOp = d3d12_stencil_op(face.pass_op);
            out.StencilFunc = d3d12_compare(face.compare);
            return out;
        }

        // The vertex buffers a pipeline over @p vertex names in its input
        // layout: the descriptor's, with the attributes the stage's input
        // signature declares (every one, when the module has no signature).
        vertex_input_selection vertex_input_of(const pipeline_descriptor& descriptor, const d3d12_shader_module* vertex)
        {
            if (vertex == nullptr || !vertex->input_locations.has_value())
            {
                vertex_input_selection all;
                all.buffers = descriptor.vertex_buffers;
                return all;
            }
            return select_vertex_input(descriptor.vertex_buffers, *vertex->input_locations);
        }
    } // namespace

    std::shared_ptr<d3d12_root_signature>
    d3d12_device::create_root_signature(const std::vector<bind_group_layout>& layouts,
                                        const std::vector<push_constant_range>& push,
                                        std::span<const d3d12_shader_module* const> stages)
    {
        auto root = std::make_shared<d3d12_root_signature>();
        std::vector<D3D12_ROOT_PARAMETER> parameters;
        // Each table's ranges live until the serialisation below.
        std::vector<std::vector<D3D12_DESCRIPTOR_RANGE>> ranges;
        ranges.reserve(2 * max_bind_groups);

        uint32_t push_end = 0;
        for (const push_constant_range& range : push)
        {
            push_end = std::max(push_end, range.offset + range.size);
        }
        if (push_end != 0)
        {
            D3D12_ROOT_PARAMETER parameter{};
            parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            parameter.Constants.ShaderRegister = 0;
            parameter.Constants.RegisterSpace = push_constant_space;
            parameter.Constants.Num32BitValues = (push_end + 3) / 4;
            parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            root->push_constants = static_cast<int32_t>(parameters.size());
            root->push_constant_words = parameter.Constants.Num32BitValues;
            parameters.push_back(parameter);
        }

        for (uint32_t group = 0; group < layouts.size() && group < max_bind_groups; ++group)
        {
            const d3d12_bind_group_layout* layout = m_bind_group_layouts.lookup(layouts[group].id);
            if (layout == nullptr)
            {
                continue;
            }
            d3d12_group_parameters& out = root->groups[group];
            std::vector<D3D12_DESCRIPTOR_RANGE> views;
            std::vector<D3D12_DESCRIPTOR_RANGE> samplers;
            const auto add = [group](std::vector<D3D12_DESCRIPTOR_RANGE>& to,
                                     D3D12_DESCRIPTOR_RANGE_TYPE type,
                                     uint32_t reg,
                                     uint32_t offset)
            {
                D3D12_DESCRIPTOR_RANGE range{};
                range.RangeType = type;
                range.NumDescriptors = 1;
                range.BaseShaderRegister = reg;
                range.RegisterSpace = group;
                range.OffsetInDescriptorsFromTableStart = offset;
                to.push_back(range);
            };
            for (const d3d12_layout_slot& slot : layout->slots)
            {
                const uint32_t binding = slot.entry.binding;
                switch (slot.entry.kind)
                {
                case binding_kind::uniform_buffer:
                    if (slot.root_cbv)
                    {
                        D3D12_ROOT_PARAMETER parameter{};
                        parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
                        parameter.Descriptor.ShaderRegister = binding;
                        parameter.Descriptor.RegisterSpace = group;
                        parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                        out.root_cbvs.push_back(static_cast<int32_t>(parameters.size()));
                        out.root_cbv_bindings.push_back(binding);
                        parameters.push_back(parameter);
                    }
                    else
                    {
                        add(views, D3D12_DESCRIPTOR_RANGE_TYPE_CBV, binding, slot.table_slot);
                    }
                    break;
                case binding_kind::storage_buffer:
                {
                    // A root view of the kind the stages declare the
                    // register as; none when no stage reads it.
                    bool read = false;
                    bool written = false;
                    for (const d3d12_shader_module* stage : stages)
                    {
                        if (stage == nullptr)
                        {
                            continue;
                        }
                        for (const dxil_binding& declared : stage->bindings)
                        {
                            if (declared.space == group && declared.reg == binding)
                            {
                                read = read || declared.kind == dxil_register_class::srv;
                                written = written || declared.kind == dxil_register_class::uav;
                            }
                        }
                    }
                    for (const bool uav : {false, true})
                    {
                        if (!(uav ? written : read))
                        {
                            continue;
                        }
                        D3D12_ROOT_PARAMETER parameter{};
                        parameter.ParameterType = uav ? D3D12_ROOT_PARAMETER_TYPE_UAV : D3D12_ROOT_PARAMETER_TYPE_SRV;
                        parameter.Descriptor.ShaderRegister = binding;
                        parameter.Descriptor.RegisterSpace = group;
                        parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                        out.root_buffers.push_back(
                            d3d12_group_parameters::root_buffer{static_cast<int32_t>(parameters.size()), binding, uav});
                        parameters.push_back(parameter);
                    }
                    break;
                }
                case binding_kind::texture:
                    add(views, D3D12_DESCRIPTOR_RANGE_TYPE_SRV, binding, slot.table_slot);
                    if (slot.sampler_slot != UINT32_MAX)
                    {
                        add(samplers, D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, sampler_binding(binding), slot.sampler_slot);
                    }
                    break;
                case binding_kind::storage_texture:
                    add(views, D3D12_DESCRIPTOR_RANGE_TYPE_UAV, binding, slot.table_slot);
                    break;
                case binding_kind::acceleration_structure:
                    add(views, D3D12_DESCRIPTOR_RANGE_TYPE_SRV, binding, slot.table_slot);
                    break;
                case binding_kind::sampler:
                    break;
                }
            }
            if (!views.empty())
            {
                ranges.push_back(std::move(views));
                D3D12_ROOT_PARAMETER parameter{};
                parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                parameter.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(ranges.back().size());
                parameter.DescriptorTable.pDescriptorRanges = ranges.back().data();
                parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                out.table = static_cast<int32_t>(parameters.size());
                parameters.push_back(parameter);
            }
            if (!samplers.empty())
            {
                ranges.push_back(std::move(samplers));
                D3D12_ROOT_PARAMETER parameter{};
                parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                parameter.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(ranges.back().size());
                parameter.DescriptorTable.pDescriptorRanges = ranges.back().data();
                parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                out.sampler_table = static_cast<int32_t>(parameters.size());
                parameters.push_back(parameter);
            }
        }

        D3D12_ROOT_SIGNATURE_DESC desc{};
        desc.NumParameters = static_cast<UINT>(parameters.size());
        desc.pParameters = parameters.data();
        desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        com_ptr<ID3DBlob> blob;
        com_ptr<ID3DBlob> errors;
        const HRESULT serialized = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
        if (FAILED(serialized))
        {
            LOG_ERR("d3d12: the root signature does not serialise: %s",
                    errors ? static_cast<const char*>(errors->GetBufferPointer()) : hresult_name(serialized).c_str());
            return nullptr;
        }
        if (!check(m_device->CreateRootSignature(
                       0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root->object)),
                   "CreateRootSignature"))
        {
            return nullptr;
        }
        core::fnv1a_64_hasher digest;
        digest.mix(blob->GetBufferPointer(), blob->GetBufferSize());
        root->digest = digest.value();
        return root;
    }

    pipeline d3d12_device::create_pipeline(const pipeline_descriptor& descriptor)
    {
        if (const std::string problems = mesh_pipeline_problems(descriptor); !problems.empty())
        {
            LOG_ERR("d3d12: create_pipeline: %s", problems.c_str());
            return {};
        }
        const bool mesh = is_mesh_pipeline(descriptor);
        if (mesh && !m_features.mesh_shader)
        {
            LOG_ERR("d3d12: create_pipeline: the device has no mesh shaders (device_features::mesh_shader)");
            return {};
        }
        d3d12_pipeline record{};
        record.compute = false;
        record.mesh = mesh;
        record.graphics = descriptor;
        record.topology = d3d12_topology(descriptor.topology, descriptor.patch_control_points);
        for (size_t slot = 0; slot < descriptor.vertex_buffers.size() && slot < record.vertex_strides.size(); ++slot)
        {
            record.vertex_strides[slot] = descriptor.vertex_buffers[slot].stride;
        }
        // The vertex, fragment, geometry and tessellation stages, then the
        // task and mesh stages.
        const d3d12_shader_module* stages[] = {
            m_shader_modules.lookup(descriptor.vertex_shader.id),
            m_shader_modules.lookup(descriptor.fragment_shader.id),
            m_shader_modules.lookup(descriptor.geometry_shader.id),
            m_shader_modules.lookup(descriptor.tessellation_control_shader.id),
            m_shader_modules.lookup(descriptor.tessellation_evaluation_shader.id),
            m_shader_modules.lookup(descriptor.task_shader.id),
            m_shader_modules.lookup(descriptor.mesh_shader.id),
        };
        if (mesh)
        {
            const d3d12_shader_module* task = stages[5];
            const d3d12_shader_module* mesh_stage = stages[6];
            if (mesh_stage == nullptr || mesh_stage->stage != shader_stage::mesh || mesh_stage->dxil.empty())
            {
                LOG_ERR("d3d12: create_pipeline: the mesh stage has no DXIL");
                return {};
            }
            if (descriptor.task_shader.valid() &&
                (task == nullptr || task->stage != shader_stage::task || task->dxil.empty()))
            {
                LOG_ERR("d3d12: create_pipeline: the task stage has no DXIL");
                return {};
            }
        }
        else
        {
            if (stages[0] == nullptr || stages[0]->dxil.empty())
            {
                LOG_ERR("d3d12: create_pipeline: the vertex stage has no DXIL");
                return {};
            }
            if (const vertex_input_selection input = vertex_input_of(descriptor, stages[0]); !input.problems.empty())
            {
                LOG_ERR("d3d12: create_pipeline: the vertex buffer layouts do not match the vertex shader; the "
                        "pipeline is not created:\n%s",
                        input.problems.c_str());
                return {};
            }
            record.instance_index = stages[0]->instance_index;
        }
        for (const d3d12_shader_module* stage : stages)
        {
            if (stage == nullptr)
            {
                continue;
            }
            for (const dxil_binding& binding : stage->bindings)
            {
                if (binding.space < max_bind_groups &&
                    (binding.kind == dxil_register_class::srv || binding.kind == dxil_register_class::uav) &&
                    (binding.structure_stride != 0 || binding.raw))
                {
                    record.buffer_written[binding.space][binding.reg] |= binding.kind == dxil_register_class::uav;
                }
            }
        }
        record.root = create_root_signature(descriptor.bind_group_layouts, descriptor.push_constant_ranges, stages);
        if (!record.root)
        {
            return {};
        }
        const pipeline handle{m_pipelines.insert(std::move(record))};
        // The variants the pipeline names are compiled now, ahead of the
        // first draw.
        d3d12_pipeline* created = m_pipelines.lookup(handle.id);
        for (const attachment_formats& formats : descriptor.attachments)
        {
            graphics_state(*created, formats, false);
        }
        if (descriptor.attachments.empty())
        {
            // A pipeline that names no formats (a material's) compiles for
            // every pre-warmed set it fits.
            for (const attachment_formats& formats : m_prewarm_formats)
            {
                if (pipeline_prewarms_for(descriptor, formats))
                {
                    graphics_state(*created, formats, false);
                }
            }
        }
        return handle;
    }

    pipeline d3d12_device::create_compute_pipeline(const compute_pipeline_descriptor& descriptor)
    {
        const d3d12_shader_module* module = m_shader_modules.lookup(descriptor.compute_shader.id);
        if (module == nullptr || module->dxil.empty())
        {
            LOG_ERR("d3d12: create_compute_pipeline: the compute stage has no DXIL");
            return {};
        }
        d3d12_pipeline record{};
        record.compute = true;
        record.compute_descriptor = descriptor;
        for (const dxil_binding& binding : module->bindings)
        {
            if (binding.space < max_bind_groups &&
                (binding.kind == dxil_register_class::srv || binding.kind == dxil_register_class::uav) &&
                (binding.structure_stride != 0 || binding.raw))
            {
                record.buffer_written[binding.space][binding.reg] |= binding.kind == dxil_register_class::uav;
            }
        }
        const d3d12_shader_module* stages[] = {module};
        record.root = create_root_signature(descriptor.bind_group_layouts, {}, stages);
        if (!record.root)
        {
            return {};
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = record.root->object.Get();
        desc.CS = bytecode(module);
        record.compute_state = m_pipeline_cache.compute(desc, record.root->digest);
        if (!record.compute_state)
        {
            LOG_ERR("d3d12: CreateComputePipelineState failed");
            m_messages.drain();
            return {};
        }
        return pipeline{m_pipelines.insert(std::move(record))};
    }

    com_ptr<ID3D12PipelineState> d3d12_device::compile_graphics_state(const d3d12_pipeline& record,
                                                                      const attachment_formats& formats)
    {
        const pipeline_descriptor& descriptor = record.graphics;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = record.root->object.Get();
        const d3d12_shader_module* vertex = m_shader_modules.lookup(descriptor.vertex_shader.id);
        desc.VS = bytecode(vertex);
        desc.PS = bytecode(m_shader_modules.lookup(descriptor.fragment_shader.id));
        desc.GS = bytecode(m_shader_modules.lookup(descriptor.geometry_shader.id));
        desc.HS = bytecode(m_shader_modules.lookup(descriptor.tessellation_control_shader.id));
        desc.DS = bytecode(m_shader_modules.lookup(descriptor.tessellation_evaluation_shader.id));

        // Read from the module as it is now, so a reloaded vertex stage that
        // reads an attribute the layouts lack compiles no state. A mesh
        // pipeline reads no vertex input.
        const vertex_input_selection input =
            record.mesh ? vertex_input_selection{} : vertex_input_of(descriptor, vertex);
        if (!input.problems.empty())
        {
            LOG_ERR("d3d12: the vertex buffer layouts do not match the vertex shader; the pipeline state is not "
                    "compiled:\n%s",
                    input.problems.c_str());
            return {};
        }
        std::vector<D3D12_INPUT_ELEMENT_DESC> elements;
        for (size_t slot = 0; slot < input.buffers.size(); ++slot)
        {
            const vertex_buffer_layout& layout = input.buffers[slot];
            const bool per_instance = layout.step_mode == vertex_step_mode::instance;
            for (const vertex_attribute& attribute : layout.attributes)
            {
                D3D12_INPUT_ELEMENT_DESC element{};
                element.SemanticName = "LOC";
                element.SemanticIndex = attribute.location;
                element.Format = dxgi_vertex_format(attribute);
                element.InputSlot = static_cast<UINT>(slot);
                element.AlignedByteOffset = attribute.offset;
                element.InputSlotClass = per_instance ? D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA
                                                      : D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
                element.InstanceDataStepRate = per_instance ? 1u : 0u;
                elements.push_back(element);
            }
        }
        if (record.instance_index)
        {
            D3D12_INPUT_ELEMENT_DESC element{};
            element.SemanticName = "AE_INSTANCE_INDEX";
            element.Format = DXGI_FORMAT_R32_UINT;
            element.InputSlot = instance_index_slot;
            element.InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA;
            element.InstanceDataStepRate = 1;
            elements.push_back(element);
        }
        desc.InputLayout.pInputElementDescs = elements.data();
        desc.InputLayout.NumElements = static_cast<UINT>(elements.size());

        desc.BlendState.IndependentBlendEnable = descriptor.attachment_blend.empty() ? FALSE : TRUE;
        for (uint32_t i = 0; i < max_color_attachments; ++i)
        {
            const blend_state& blend =
                i < descriptor.attachment_blend.size() ? descriptor.attachment_blend[i] : descriptor.blend;
            desc.BlendState.RenderTarget[i] = blend_desc(blend);
        }
        desc.SampleMask = UINT_MAX;

        desc.RasterizerState.FillMode =
            descriptor.rasterizer.polygon == polygon_mode::fill ? D3D12_FILL_MODE_SOLID : D3D12_FILL_MODE_WIREFRAME;
        desc.RasterizerState.CullMode = d3d12_cull(descriptor.rasterizer.cull);
        desc.RasterizerState.FrontCounterClockwise =
            descriptor.rasterizer.front == front_face::counter_clockwise ? TRUE : FALSE;
        if (descriptor.depth_bias.enabled)
        {
            desc.RasterizerState.DepthBias = static_cast<INT>(descriptor.depth_bias.constant);
            desc.RasterizerState.SlopeScaledDepthBias = descriptor.depth_bias.slope;
            desc.RasterizerState.DepthBiasClamp = descriptor.depth_bias.clamp;
        }
        desc.RasterizerState.DepthClipEnable = TRUE;

        const bool depth = formats.has_depth;
        desc.DepthStencilState.DepthEnable =
            depth && (descriptor.depth.test_enabled || descriptor.depth.write_enabled) ? TRUE : FALSE;
        desc.DepthStencilState.DepthWriteMask =
            depth && descriptor.depth.write_enabled ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc =
            descriptor.depth.test_enabled ? d3d12_compare(descriptor.depth.compare) : D3D12_COMPARISON_FUNC_ALWAYS;
        desc.DepthStencilState.StencilEnable = depth && descriptor.stencil.test_enabled ? TRUE : FALSE;
        desc.DepthStencilState.StencilReadMask = static_cast<UINT8>(descriptor.stencil.read_mask);
        desc.DepthStencilState.StencilWriteMask = static_cast<UINT8>(descriptor.stencil.write_mask);
        desc.DepthStencilState.FrontFace = stencil_face(descriptor.stencil.front);
        desc.DepthStencilState.BackFace = stencil_face(descriptor.stencil.back);

        desc.PrimitiveTopologyType = d3d12_topology_type(descriptor.topology);
        if (formats.swapchain)
        {
            desc.NumRenderTargets = 1;
            desc.RTVFormats[0] = m_swapchain.color_format();
            desc.DSVFormat = depth ? d3d12_swapchain::depth_dxgi_format : DXGI_FORMAT_UNKNOWN;
        }
        else
        {
            desc.NumRenderTargets = formats.color_count;
            for (uint32_t i = 0; i < formats.color_count && i < max_color_attachments; ++i)
            {
                desc.RTVFormats[i] = dxgi_format(formats.color[i]);
            }
            desc.DSVFormat = depth ? dxgi_format(formats.depth) : DXGI_FORMAT_UNKNOWN;
        }
        desc.SampleDesc.Count = std::max(formats.sample_count, 1u);

        if (record.mesh)
        {
            com_ptr<ID3D12PipelineState> state =
                m_pipeline_cache.mesh(desc,
                                      bytecode(m_shader_modules.lookup(descriptor.task_shader.id)),
                                      bytecode(m_shader_modules.lookup(descriptor.mesh_shader.id)),
                                      record.root->digest);
            if (!state)
            {
                LOG_ERR("d3d12: CreatePipelineState failed for a mesh pipeline");
                m_messages.drain();
            }
            return state;
        }
        com_ptr<ID3D12PipelineState> state = m_pipeline_cache.graphics(desc, record.root->digest);
        if (!state)
        {
            LOG_ERR("d3d12: CreateGraphicsPipelineState failed");
            m_messages.drain();
        }
        return state;
    }

    ID3D12PipelineState*
    d3d12_device::graphics_state(d3d12_pipeline& record, const attachment_formats& formats, bool recording)
    {
        const std::lock_guard lock{m_record_mutex};
        if (record.compute || record.failed)
        {
            return nullptr;
        }
        // A swapchain variant is built for the buffers' format, which
        // follows the display encoding, so it is keyed by that too.
        const DXGI_FORMAT swapchain_format = formats.swapchain ? m_swapchain.color_format() : DXGI_FORMAT_UNKNOWN;
        for (const d3d12_graphics_variant& variant : record.variants)
        {
            if (same_attachment_formats(variant.formats, formats) && variant.swapchain_format == swapchain_format)
            {
                return variant.state.Get();
            }
        }
        com_ptr<ID3D12PipelineState> state = compile_graphics_state(record, formats);
        if (!state)
        {
            record.failed = true;
            return nullptr;
        }
        if (recording)
        {
            ++m_compile_stats.compiled_while_recording;
            ++m_compile_stats.compiled_while_recording_this_frame;
        }
        else
        {
            ++m_compile_stats.compiled_ahead;
        }
        record.variants.push_back(d3d12_graphics_variant{formats, swapchain_format, state});
        return record.variants.back().state.Get();
    }

    void d3d12_device::destroy(pipeline handle)
    {
        d3d12_pipeline* record = m_pipelines.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        // The state objects and the root signature may still be named by
        // a list in flight.
        std::vector<com_ptr<ID3D12PipelineState>> states;
        for (d3d12_graphics_variant& variant : record->variants)
        {
            states.push_back(variant.state);
        }
        states.push_back(record->compute_state);
        std::shared_ptr<d3d12_root_signature> root = record->root;
        m_frame.defer(
            [states = std::move(states), root = std::move(root)]() mutable
            {
                states.clear();
                root.reset();
            });
        m_pipelines.remove(handle.id);
    }

    void d3d12_device::prewarm_attachment_formats(const attachment_formats& formats)
    {
        for (const attachment_formats& known : m_prewarm_formats)
        {
            if (same_attachment_formats(known, formats))
            {
                return;
            }
        }
        m_prewarm_formats.push_back(formats);
        // Every pipeline created before the set was named, and fitting it,
        // compiles for it now.
        m_pipelines.for_each(
            [&](d3d12_pipeline& record)
            {
                if (!record.compute && pipeline_prewarms_for(record.graphics, formats))
                {
                    graphics_state(record, formats, false);
                }
            });
    }

    void d3d12_device::set_pipeline_compile_jobs(core::job_pool* /*jobs*/) {}

    pipeline_compile_stats d3d12_device::compile_stats() const
    {
        return m_compile_stats;
    }

    void d3d12_device::set_debug_name(pipeline handle, const char* name)
    {
        d3d12_pipeline* record = m_pipelines.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        const std::wstring wide = widen(name);
        for (d3d12_graphics_variant& variant : record->variants)
        {
            variant.state->SetName(wide.c_str());
        }
        if (record->compute_state)
        {
            record->compute_state->SetName(wide.c_str());
        }
    }

    d3d12_pipeline* d3d12_device::lookup_pipeline(pipeline handle)
    {
        return m_pipelines.lookup(handle.id);
    }
} // namespace rendering_engine::gpu::backend::d3d12
