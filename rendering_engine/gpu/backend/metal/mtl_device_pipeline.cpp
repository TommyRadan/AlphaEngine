// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_device_pipeline.cpp
 * @brief Shader modules, bind groups and pipelines of the Metal device.
 *
 * A shader module keeps its SPIR-V. A pipeline translates each of its
 * stages to MSL against the argument layouts of the bind groups it names
 * (mtl_shader_translate.hpp), compiles the MSL into a library (shared by
 * every stage that translates to the same source) and builds a pipeline
 * state per set of attachment formats, as the Vulkan backend builds a
 * variant: ahead of the draw for the formats the descriptor names, or for
 * each pre-warmed set a material pipeline fits, else when a pass first
 * binds it. Its vertex descriptor declares the attributes of its vertex
 * buffer layouts at the locations the vertex stage's SPIR-V reads
 * (vertex_input.hpp), each buffer keeping its stride. A mesh pipeline's
 * task stage becomes an object function and its mesh stage a mesh
 * function, built into a mesh render pipeline state per set of attachment
 * formats, with the payload the object function hands on.
 *
 * The pipeline cache is a Metal binary archive in the shader cache
 * directory (@ref gpu::shader_cache_directory, so @c ALPHAENGINE_SHADER_CACHE
 * turns it off too): every pipeline state is built against it and added
 * to it, and the device writes it back at shutdown when it grew.
 *
 * A bind group is an argument buffer written once, in the layout the
 * translation gives it: the GPU address of each buffer slot (at its
 * bound offset; a dynamic offset is added by the shader), and the
 * resource ID of each texture and sampler.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/metal/mtl_device.hpp>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <core/log.hpp>
#include <core/profiler.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_translate.hpp>
#include <rendering_engine/gpu/pipeline_cache_sharing.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/spirv_reflection.hpp>
#include <rendering_engine/gpu/vertex_input.hpp>

namespace rendering_engine::gpu::backend::metal
{
    namespace
    {
        const char* error_text(const NS::Error* error)
        {
            return error != nullptr && error->localizedDescription() != nullptr
                       ? error->localizedDescription()->utf8String()
                       : "no reason given";
        }

        NS::String* ns_string(const std::string& text)
        {
            return NS::String::string(text.c_str(), NS::UTF8StringEncoding);
        }

        // The resource IDs and addresses a group's arguments, starting at @p arguments, hold.
        void write_member(std::byte* arguments, uint32_t member, uint64_t value)
        {
            std::memcpy(arguments + static_cast<size_t>(member) * argument_member_size, &value, sizeof(value));
        }

        uint64_t resource_id(MTL::ResourceID id)
        {
            uint64_t value = 0;
            static_assert(sizeof(id) == sizeof(value));
            std::memcpy(&value, &id, sizeof(value));
            return value;
        }

        void describe_blend(MTL::RenderPipelineColorAttachmentDescriptor* attachment, const blend_state& blend)
        {
            attachment->setWriteMask(to_mtl_color_write_mask(blend.write_mask));
            attachment->setBlendingEnabled(blend.enabled);
            if (!blend.enabled)
            {
                return;
            }
            attachment->setSourceRGBBlendFactor(to_mtl_blend_factor(blend.src));
            attachment->setSourceAlphaBlendFactor(to_mtl_blend_factor(blend.src));
            attachment->setDestinationRGBBlendFactor(to_mtl_blend_factor(blend.dst));
            attachment->setDestinationAlphaBlendFactor(to_mtl_blend_factor(blend.dst));
            attachment->setRgbBlendOperation(to_mtl_blend_operation(blend.op));
            attachment->setAlphaBlendOperation(to_mtl_blend_operation(blend.op));
        }

        void
        describe_stencil(MTL::StencilDescriptor* face, const stencil_face_state& state, const stencil_state& stencil)
        {
            face->setStencilCompareFunction(to_mtl_compare_function(state.compare));
            face->setStencilFailureOperation(to_mtl_stencil_operation(state.fail_op));
            face->setDepthFailureOperation(to_mtl_stencil_operation(state.depth_fail_op));
            face->setDepthStencilPassOperation(to_mtl_stencil_operation(state.pass_op));
            face->setReadMask(stencil.read_mask);
            face->setWriteMask(stencil.write_mask);
        }

        // The vertex buffers a pipeline over @p vertex declares in its vertex
        // descriptor: the descriptor's, with the attributes the module's
        // SPIR-V reads (every one, when it cannot be reflected).
        vertex_input_selection vertex_input_of(const pipeline_descriptor& descriptor, const mtl_shader_module& vertex)
        {
            const std::optional<shader_reflection> reflection = reflect_spirv(vertex.spirv);
            if (!reflection.has_value())
            {
                vertex_input_selection all;
                all.buffers = descriptor.vertex_buffers;
                return all;
            }
            return select_vertex_input(descriptor.vertex_buffers, reflection->input_locations);
        }

        // Whether a vertex buffer slot of @p descriptor leaves its stride to
        // the draw (a stride of 0, set per draw by set_vertex_buffer).
        bool has_draw_time_stride(const pipeline_descriptor& descriptor)
        {
            return std::any_of(descriptor.vertex_buffers.begin(),
                               descriptor.vertex_buffers.end(),
                               [](const vertex_buffer_layout& layout) { return layout.stride == 0; });
        }

        // The buffer indices below 32 that the reflected @p bindings of a
        // function read.
        uint32_t used_buffer_indices(const NS::Array* bindings)
        {
            uint32_t indices = 0;
            for (NS::UInteger i = 0; bindings != nullptr && i < bindings->count(); ++i)
            {
                const auto* binding = bindings->object<MTL::Binding>(i);
                if (binding->type() == MTL::BindingTypeBuffer && binding->used() && binding->index() < 32)
                {
                    indices |= 1u << binding->index();
                }
            }
            return indices;
        }
    } // namespace

    // -- Shader modules and layouts ----------------------------------------------

    shader_module mtl_device::create_shader_module(const shader_module_descriptor& descriptor)
    {
        if (descriptor.code.empty())
        {
            LOG_ERR("metal: create_shader_module with no SPIR-V");
            return {};
        }
        const bool mesh_stage = descriptor.stage == shader_stage::task || descriptor.stage == shader_stage::mesh;
        if (descriptor.stage != shader_stage::vertex && descriptor.stage != shader_stage::fragment &&
            descriptor.stage != shader_stage::compute && !(mesh_stage && m_features.mesh_shader))
        {
            LOG_ERR("metal: only vertex, fragment and compute shaders, and task and mesh shaders on a device with "
                    "mesh shaders, run on Metal");
            return {};
        }
        return shader_module{m_shader_modules.insert({descriptor.stage, descriptor.code})};
    }

    void mtl_device::destroy(shader_module handle)
    {
        m_shader_modules.remove(handle.id);
    }

    bind_group_layout mtl_device::create_bind_group_layout(const bind_group_layout_descriptor& descriptor)
    {
        for (const bind_group_layout_entry& entry : descriptor.entries)
        {
            if (entry.binding >= max_binding_number)
            {
                LOG_ERR("metal: bind group layout binding %u is not below %u", entry.binding, max_binding_number);
                return {};
            }
        }
        std::string error;
        std::optional<argument_layout> arguments = make_argument_layout(descriptor, error);
        if (!arguments.has_value())
        {
            LOG_ERR("metal: create_bind_group_layout: %s", error.c_str());
            return {};
        }
        return bind_group_layout{m_bind_group_layouts.insert({descriptor, std::move(*arguments)})};
    }

    void mtl_device::destroy(bind_group_layout handle)
    {
        m_bind_group_layouts.remove(handle.id);
    }

    // -- Bind groups -----------------------------------------------------------------

    bind_group mtl_device::create_bind_group(const bind_group_descriptor& descriptor)
    {
        PROFILE_SCOPE("metal: create_bind_group");
        const mtl_bind_group_layout* layout = m_bind_group_layouts.lookup(descriptor.layout.id);
        if (layout == nullptr)
        {
            LOG_ERR("metal: create_bind_group with an unknown layout");
            return {};
        }
        const auto find = [&descriptor](uint32_t binding, binding_kind kind) -> const binding_value*
        {
            for (const binding_value& value : descriptor.entries)
            {
                if (value.binding == binding && value.kind == kind)
                {
                    return &value;
                }
            }
            return nullptr;
        };

        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        mtl_bind_group record{};
        record.layout = descriptor.layout;
        record.dynamic_count = layout->arguments.dynamic_count;
        const size_t bytes = std::max<size_t>(layout->arguments.member_count, 1) * argument_member_size;
        if (record.block = m_argument_slabs.allocate(bytes); record.block)
        {
            if (record.block->new_page)
            {
                // Kept at the page's index even when it could not be made, so the indices stay the pages'.
                m_argument_pages.push_back(m_device->newBuffer(k_argument_page_size, MTL::ResourceStorageModeShared));
            }
            record.arguments = m_argument_pages[record.block->page];
            record.arguments_offset = record.block->offset;
            if (record.arguments == nullptr)
            {
                m_argument_slabs.free(*record.block);
            }
        }
        else
        {
            record.arguments = m_device->newBuffer(bytes, MTL::ResourceStorageModeShared);
        }
        if (record.arguments == nullptr)
        {
            pool->release();
            LOG_ERR("metal: no argument buffer for a bind group");
            return {};
        }
        std::byte* const arguments = static_cast<std::byte*>(record.arguments->contents()) + record.arguments_offset;
        record.argument_data = arguments;
        std::memset(arguments, 0, bytes);
        bool ok = true;
        for (const argument_slot& slot : layout->arguments.slots)
        {
            const binding_value* value = find(slot.binding, slot.kind);
            switch (slot.kind)
            {
            case binding_kind::uniform_buffer:
            case binding_kind::storage_buffer:
            {
                const mtl_buffer* source = value != nullptr ? m_buffers.lookup(value->buffer_value.id) : nullptr;
                if (source == nullptr || source->buffer == nullptr)
                {
                    LOG_ERR("metal: bind group slot %u names no live buffer", slot.binding);
                    ok = false;
                    break;
                }
                write_member(arguments, slot.member, source->buffer->gpuAddress() + source->offset + value->offset);
                record.resources.push_back({source->buffer, slot.kind == binding_kind::storage_buffer, slot.stages});
                break;
            }
            case binding_kind::texture:
            {
                mtl_texture* source = value != nullptr ? m_textures.lookup(value->texture_value.id) : nullptr;
                if (source == nullptr)
                {
                    source = m_textures.lookup(placeholder_texture(slot.dimension).id);
                }
                if (source == nullptr || source->texture == nullptr)
                {
                    LOG_ERR("metal: bind group slot %u names no live texture", slot.binding);
                    ok = false;
                    break;
                }
                MTL::SamplerState* sampler = source->sampler;
                if (const binding_value* standalone = find(slot.binding, binding_kind::sampler); standalone != nullptr)
                {
                    if (const mtl_sampler* named = m_samplers.lookup(standalone->sampler_value.id); named != nullptr)
                    {
                        sampler = named->state;
                    }
                }
                write_member(arguments, slot.member, resource_id(source->texture->gpuResourceID()));
                if (slot.has_sampler && sampler != nullptr)
                {
                    write_member(arguments, slot.sampler_member, resource_id(sampler->gpuResourceID()));
                }
                record.resources.push_back({source->texture, false, slot.stages});
                break;
            }
            case binding_kind::storage_texture:
            {
                mtl_texture* source = value != nullptr ? m_textures.lookup(value->texture_value.id) : nullptr;
                MTL::Texture* const view = source != nullptr ? level_view(*source, value->storage_level) : nullptr;
                if (view == nullptr)
                {
                    LOG_ERR("metal: bind group slot %u names no live storage texture level", slot.binding);
                    ok = false;
                    break;
                }
                write_member(arguments, slot.member, resource_id(view->gpuResourceID()));
                record.resources.push_back({view, slot.access != storage_access::read_only, slot.stages});
                break;
            }
            case binding_kind::acceleration_structure:
            {
                const mtl_acceleration_structure* structure =
                    value != nullptr ? m_acceleration_structures.lookup(value->acceleration_structure_value.id)
                                     : nullptr;
                if (structure == nullptr || structure->structure == nullptr)
                {
                    LOG_ERR("metal: bind group slot %u names no live acceleration structure", slot.binding);
                    ok = false;
                    break;
                }
                write_member(arguments, slot.member, resource_id(structure->structure->gpuResourceID()));
                // Made resident, with the structures it names, when bound.
                record.acceleration_structures.emplace_back(value->acceleration_structure_value.id, slot.stages);
                break;
            }
            case binding_kind::sampler:
                break;
            }
        }
        pool->release();
        if (!ok)
        {
            // Never bound, so free at once.
            if (record.block)
            {
                m_argument_slabs.free(*record.block);
            }
            else
            {
                record.arguments->release();
            }
            return {};
        }
        return bind_group{m_bind_groups.insert(std::move(record))};
    }

    void mtl_device::destroy(bind_group handle)
    {
        if (mtl_bind_group* record = m_bind_groups.lookup(handle.id); record != nullptr)
        {
            if (record->block)
            {
                // Frame m_frame_number is the one being recorded, or the last one between frames: once it has
                // completed nothing reads the block.
                m_slab_garbage.push_back({m_frame_number, &m_argument_slabs, *record->block});
            }
            else
            {
                release_deferred(record->arguments);
            }
            m_bind_groups.remove(handle.id);
        }
    }

    // -- Pipelines -------------------------------------------------------------------

    MTL::Function* mtl_device::make_function(const mtl_shader_module& module,
                                             const std::array<std::optional<argument_layout>, max_bind_groups>& groups,
                                             msl_shader* info)
    {
        std::array<const argument_layout*, max_bind_groups> layouts{};
        for (uint32_t i = 0; i < max_bind_groups; ++i)
        {
            layouts[i] = groups[i].has_value() ? &*groups[i] : nullptr;
        }
        std::string error;
        std::optional<msl_shader> shader = translate_to_msl(module.spirv, module.stage, layouts, error);
        if (!shader.has_value())
        {
            LOG_ERR("metal: a shader could not be translated to MSL: %s", error.c_str());
            return nullptr;
        }
        MTL::Library*& library = m_libraries[shader->source];
        if (library == nullptr)
        {
            MTL::CompileOptions* const options = MTL::CompileOptions::alloc()->init();
            options->setLanguageVersion(MTL::LanguageVersion3_0);
            NS::Error* compile_error = nullptr;
            library = m_device->newLibrary(ns_string(shader->source), options, &compile_error);
            options->release();
            if (library == nullptr)
            {
                LOG_ERR("metal: MSL did not compile: %s", error_text(compile_error));
                LOG_DBG("metal: the MSL that did not compile:\n%s", shader->source.c_str());
                m_libraries.erase(shader->source);
                return nullptr;
            }
        }
        MTL::Function* const function = library->newFunction(ns_string(shader->entry_point));
        if (function == nullptr)
        {
            LOG_ERR("metal: the library has no function '%s'", shader->entry_point.c_str());
            return nullptr;
        }
        if (info != nullptr)
        {
            *info = std::move(*shader);
        }
        return function;
    }

    bool
    mtl_device::make_mesh_functions(mtl_pipeline& record, const mtl_shader_module* task, const mtl_shader_module& mesh)
    {
        msl_shader info{};
        record.object = nullptr;
        record.object_buffer_indices = 0;
        record.object_threads = {1, 1, 1};
        record.payload_size = 0;
        if (task != nullptr)
        {
            record.object = make_function(*task, record.groups, &info);
            if (record.object == nullptr)
            {
                return false;
            }
            record.needs_buffer_sizes = info.needs_buffer_sizes;
            record.object_buffer_indices = info.buffer_indices;
            record.object_threads = info.workgroup_size;
            record.payload_size = info.payload_size;
        }
        record.mesh = make_function(mesh, record.groups, &info);
        if (record.mesh == nullptr)
        {
            return false;
        }
        record.needs_buffer_sizes = record.needs_buffer_sizes || info.needs_buffer_sizes;
        record.mesh_buffer_indices = info.buffer_indices;
        record.mesh_threads = info.workgroup_size;
        return true;
    }

    pipeline mtl_device::create_pipeline(const pipeline_descriptor& descriptor)
    {
        if (descriptor.geometry_shader.valid() || descriptor.tessellation_control_shader.valid() ||
            descriptor.tessellation_evaluation_shader.valid())
        {
            LOG_ERR("metal: create_pipeline: geometry and tessellation stages are not supported");
            return {};
        }
        if (const std::string problems = mesh_pipeline_problems(descriptor); !problems.empty())
        {
            LOG_ERR("metal: create_pipeline: %s", problems.c_str());
            return {};
        }
        const bool mesh = is_mesh_pipeline(descriptor);
        if (mesh && !m_features.mesh_shader)
        {
            LOG_ERR("metal: create_pipeline: the device has no mesh shaders (device_features::mesh_shader)");
            return {};
        }
        const mtl_shader_module* vertex = m_shader_modules.lookup(descriptor.vertex_shader.id);
        const mtl_shader_module* fragment = m_shader_modules.lookup(descriptor.fragment_shader.id);
        const mtl_shader_module* task = m_shader_modules.lookup(descriptor.task_shader.id);
        const mtl_shader_module* mesh_module = m_shader_modules.lookup(descriptor.mesh_shader.id);
        const bool stages_live =
            mesh ? mesh_module != nullptr && mesh_module->stage == shader_stage::mesh &&
                       (!descriptor.task_shader.valid() || (task != nullptr && task->stage == shader_stage::task))
                 : vertex != nullptr && vertex->stage == shader_stage::vertex;
        if (!stages_live ||
            (descriptor.fragment_shader.valid() && (fragment == nullptr || fragment->stage != shader_stage::fragment)))
        {
            LOG_ERR("metal: create_pipeline: the shader stages are not live modules of their stage");
            return {};
        }
        if (descriptor.bind_group_layouts.size() > max_bind_groups ||
            descriptor.vertex_buffers.size() > max_vertex_buffers)
        {
            LOG_ERR("metal: create_pipeline: more bind groups or vertex buffers than Metal takes");
            return {};
        }
        vertex_input_selection input = mesh ? vertex_input_selection{} : vertex_input_of(descriptor, *vertex);
        if (!input.problems.empty())
        {
            LOG_ERR("metal: create_pipeline: the vertex buffer layouts do not match the vertex shader; the pipeline "
                    "is not created:\n%s",
                    input.problems.c_str());
            return {};
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        mtl_pipeline record{};
        record.descriptor = descriptor;
        record.mesh_pipeline = mesh;
        record.vertex_input = std::move(input.buffers);
        for (size_t i = 0; i < descriptor.bind_group_layouts.size(); ++i)
        {
            if (const mtl_bind_group_layout* layout = m_bind_group_layouts.lookup(descriptor.bind_group_layouts[i].id);
                layout != nullptr)
            {
                record.groups[i] = layout->arguments;
            }
        }
        msl_shader info{};
        bool built = false;
        if (mesh)
        {
            built = make_mesh_functions(record, task, *mesh_module);
        }
        else
        {
            record.vertex = make_function(*vertex, record.groups, &info);
            record.needs_buffer_sizes = info.needs_buffer_sizes;
            record.vertex_buffer_indices = info.buffer_indices;
            built = record.vertex != nullptr;
        }
        if (built && fragment != nullptr)
        {
            record.fragment = make_function(*fragment, record.groups, &info);
            record.needs_buffer_sizes = record.needs_buffer_sizes || info.needs_buffer_sizes;
            record.fragment_buffer_indices = info.buffer_indices;
        }
        if (!built || (fragment != nullptr && record.fragment == nullptr))
        {
            release_pipeline(record);
            pool->release();
            return {};
        }

        MTL::DepthStencilDescriptor* const depth = MTL::DepthStencilDescriptor::alloc()->init();
        depth->setDepthCompareFunction(descriptor.depth.test_enabled ? to_mtl_compare_function(descriptor.depth.compare)
                                                                     : MTL::CompareFunctionAlways);
        depth->setDepthWriteEnabled(descriptor.depth.test_enabled && descriptor.depth.write_enabled);
        if (descriptor.stencil.test_enabled)
        {
            MTL::StencilDescriptor* const front = MTL::StencilDescriptor::alloc()->init();
            MTL::StencilDescriptor* const back = MTL::StencilDescriptor::alloc()->init();
            describe_stencil(front, descriptor.stencil.front, descriptor.stencil);
            describe_stencil(back, descriptor.stencil.back, descriptor.stencil);
            depth->setFrontFaceStencil(front);
            depth->setBackFaceStencil(back);
            front->release();
            back->release();
        }
        record.depth_stencil = m_device->newDepthStencilState(depth);
        depth->release();

        // A slot whose stride the draw supplies (set_vertex_buffer) has no
        // stride until then, and Metal bakes strides into the state, so
        // such a pipeline compiles at its first draw instead of ahead.
        const bool strides_known = !has_draw_time_stride(descriptor);
        for (const attachment_formats& formats : descriptor.attachments)
        {
            if (strides_known && compile_variant(record, formats, descriptor_strides(record)) != nullptr)
            {
                ++m_compile_stats.compiled_ahead;
            }
        }
        if (strides_known && descriptor.attachments.empty())
        {
            for (const attachment_formats& formats : m_prewarm)
            {
                if (pipeline_prewarms_for(descriptor, formats) &&
                    compile_variant(record, formats, descriptor_strides(record)) != nullptr)
                {
                    ++m_compile_stats.compiled_ahead;
                }
            }
        }
        pool->release();
        return pipeline{m_pipelines.insert(std::move(record))};
    }

    vertex_strides mtl_device::descriptor_strides(const mtl_pipeline& record)
    {
        vertex_strides strides{};
        for (size_t slot = 0; slot < record.descriptor.vertex_buffers.size() && slot < strides.size(); ++slot)
        {
            strides[slot] = record.descriptor.vertex_buffers[slot].stride;
        }
        return strides;
    }

    MTL::RenderPipelineState*
    mtl_device::compile_variant(mtl_pipeline& record, const attachment_formats& formats, const vertex_strides& strides)
    {
        // A swapchain variant is built for the drawable's pixel format,
        // which follows the display encoding, so it is keyed by that too.
        const uint64_t drawable_format = formats.swapchain ? m_drawable_format : 0;
        for (const mtl_pipeline_variant& variant : record.variants)
        {
            if (same_attachment_formats(variant.formats, formats) && variant.strides == strides &&
                variant.drawable_format == drawable_format)
            {
                return variant.state;
            }
        }
        const pipeline_descriptor& descriptor = record.descriptor;
        for (size_t slot = 0; slot < descriptor.vertex_buffers.size() && slot < strides.size(); ++slot)
        {
            if (strides[slot] == 0)
            {
                LOG_ERR("metal: a draw left vertex buffer slot %zu without a stride; set_vertex_buffer gives a "
                        "pipeline that declares none its stride",
                        slot);
                return nullptr;
            }
        }
        if (record.mesh_pipeline)
        {
            return compile_mesh_variant(record, formats);
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        MTL::RenderPipelineDescriptor* const state = MTL::RenderPipelineDescriptor::alloc()->init();
        state->setVertexFunction(record.vertex);
        state->setFragmentFunction(record.fragment);
        state->setRasterSampleCount(std::max(formats.sample_count, 1u));
        state->setInputPrimitiveTopology(to_mtl_topology_class(descriptor.topology));

        if (!record.vertex_input.empty())
        {
            MTL::VertexDescriptor* const vertex = MTL::VertexDescriptor::vertexDescriptor();
            for (size_t slot = 0; slot < record.vertex_input.size(); ++slot)
            {
                const vertex_buffer_layout& buffer_layout = record.vertex_input[slot];
                // A slot the vertex function reads nothing from needs no layout.
                if (buffer_layout.attributes.empty())
                {
                    continue;
                }
                const auto index = static_cast<NS::UInteger>(vertex_buffer_base_index + slot);
                MTL::VertexBufferLayoutDescriptor* const layout = vertex->layouts()->object(index);
                layout->setStride(strides[slot]);
                layout->setStepFunction(buffer_layout.step_mode == vertex_step_mode::instance
                                            ? MTL::VertexStepFunctionPerInstance
                                            : MTL::VertexStepFunctionPerVertex);
                layout->setStepRate(1);
                for (const vertex_attribute& attribute : buffer_layout.attributes)
                {
                    MTL::VertexAttributeDescriptor* const target = vertex->attributes()->object(attribute.location);
                    target->setFormat(to_mtl_vertex_format(attribute));
                    target->setOffset(attribute.offset);
                    target->setBufferIndex(index);
                }
            }
            state->setVertexDescriptor(vertex);
        }

        for (uint32_t i = 0; i < formats.color_count && i < max_color_attachments; ++i)
        {
            MTL::RenderPipelineColorAttachmentDescriptor* const attachment = state->colorAttachments()->object(i);
            attachment->setPixelFormat(formats.swapchain ? static_cast<MTL::PixelFormat>(m_drawable_format)
                                                         : to_mtl_pixel_format(formats.color[i]));
            describe_blend(attachment,
                           i < descriptor.attachment_blend.size() ? descriptor.attachment_blend[i] : descriptor.blend);
        }
        if (formats.has_depth)
        {
            const MTL::PixelFormat depth_format =
                formats.swapchain ? swapchain_depth_pixel_format : to_mtl_pixel_format(formats.depth);
            state->setDepthAttachmentPixelFormat(depth_format);
            if (has_mtl_stencil(depth_format))
            {
                state->setStencilAttachmentPixelFormat(depth_format);
            }
        }
        if (m_archive != nullptr)
        {
            state->setBinaryArchives(NS::Array::array(m_archive));
        }

        NS::Error* error = nullptr;
        MTL::RenderPipelineReflection* reflection = nullptr;
        MTL::RenderPipelineState* const compiled =
            m_device->newRenderPipelineState(state, MTL::PipelineOptionBindingInfo, &reflection, &error);
        if (compiled == nullptr)
        {
            LOG_ERR("metal: a pipeline state could not be compiled: %s", error_text(error));
        }
        else
        {
            // A function may take a buffer it never reads, such as an offset
            // table for a group whose dynamic buffer it leaves alone: Metal's
            // reflection says which it reads.
            mtl_pipeline_variant variant{formats, strides, compiled};
            variant.drawable_format = drawable_format;
            variant.vertex_buffer_indices =
                record.vertex_buffer_indices &
                (reflection != nullptr ? used_buffer_indices(reflection->vertexBindings()) : ~0u);
            variant.fragment_buffer_indices =
                record.fragment_buffer_indices &
                (reflection != nullptr ? used_buffer_indices(reflection->fragmentBindings()) : ~0u);
            record.variants.push_back(variant);
            if (m_archive != nullptr)
            {
                NS::Error* archive_error = nullptr;
                if (m_archive->addRenderPipelineFunctions(state, &archive_error))
                {
                    m_archive_dirty = true;
                }
                else
                {
                    LOG_DBG("metal: a pipeline was not added to the binary archive: %s", error_text(archive_error));
                }
            }
        }
        state->release();
        pool->release();
        return compiled;
    }

    MTL::RenderPipelineState* mtl_device::compile_mesh_variant(mtl_pipeline& record, const attachment_formats& formats)
    {
        const pipeline_descriptor& descriptor = record.descriptor;
        const uint64_t drawable_format = formats.swapchain ? m_drawable_format : 0;
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        MTL::MeshRenderPipelineDescriptor* const state = MTL::MeshRenderPipelineDescriptor::alloc()->init();
        state->setObjectFunction(record.object);
        state->setMeshFunction(record.mesh);
        state->setFragmentFunction(record.fragment);
        if (record.object != nullptr && record.payload_size != 0)
        {
            state->setPayloadMemoryLength(record.payload_size);
        }
        state->setRasterSampleCount(std::max(formats.sample_count, 1u));
        for (uint32_t i = 0; i < formats.color_count && i < max_color_attachments; ++i)
        {
            MTL::RenderPipelineColorAttachmentDescriptor* const attachment = state->colorAttachments()->object(i);
            attachment->setPixelFormat(formats.swapchain ? static_cast<MTL::PixelFormat>(m_drawable_format)
                                                         : to_mtl_pixel_format(formats.color[i]));
            describe_blend(attachment,
                           i < descriptor.attachment_blend.size() ? descriptor.attachment_blend[i] : descriptor.blend);
        }
        if (formats.has_depth)
        {
            const MTL::PixelFormat depth_format =
                formats.swapchain ? swapchain_depth_pixel_format : to_mtl_pixel_format(formats.depth);
            state->setDepthAttachmentPixelFormat(depth_format);
            if (has_mtl_stencil(depth_format))
            {
                state->setStencilAttachmentPixelFormat(depth_format);
            }
        }
        if (m_archive != nullptr)
        {
            state->setBinaryArchives(NS::Array::array(m_archive));
        }

        NS::Error* error = nullptr;
        MTL::RenderPipelineReflection* reflection = nullptr;
        MTL::RenderPipelineState* const compiled =
            m_device->newRenderPipelineState(state, MTL::PipelineOptionBindingInfo, &reflection, &error);
        if (compiled == nullptr)
        {
            LOG_ERR("metal: a mesh pipeline state could not be compiled: %s", error_text(error));
        }
        else
        {
            mtl_pipeline_variant variant{formats, vertex_strides{}, compiled};
            variant.drawable_format = drawable_format;
            variant.object_buffer_indices =
                record.object_buffer_indices &
                (reflection != nullptr ? used_buffer_indices(reflection->objectBindings()) : ~0u);
            variant.mesh_buffer_indices =
                record.mesh_buffer_indices &
                (reflection != nullptr ? used_buffer_indices(reflection->meshBindings()) : ~0u);
            variant.fragment_buffer_indices =
                record.fragment_buffer_indices &
                (reflection != nullptr ? used_buffer_indices(reflection->fragmentBindings()) : ~0u);
            record.variants.push_back(variant);
            if (m_archive != nullptr)
            {
                NS::Error* archive_error = nullptr;
                if (m_archive->addMeshRenderPipelineFunctions(state, &archive_error))
                {
                    m_archive_dirty = true;
                }
                else
                {
                    LOG_DBG("metal: a mesh pipeline was not added to the binary archive: %s",
                            error_text(archive_error));
                }
            }
        }
        state->release();
        pool->release();
        return compiled;
    }

    mtl_pipeline_variant
    mtl_device::pipeline_variant(mtl_pipeline& record, const attachment_formats& formats, const vertex_strides& strides)
    {
        const std::lock_guard lock{m_variant_mutex};
        const uint64_t drawable_format = formats.swapchain ? m_drawable_format : 0;
        for (const mtl_pipeline_variant& variant : record.variants)
        {
            if (same_attachment_formats(variant.formats, formats) && variant.strides == strides &&
                variant.drawable_format == drawable_format)
            {
                return variant;
            }
        }
        if (compile_variant(record, formats, strides) == nullptr)
        {
            return {};
        }
        ++m_compile_stats.compiled_while_recording;
        ++m_compile_stats.compiled_while_recording_this_frame;
        return record.variants.back();
    }

    pipeline mtl_device::create_compute_pipeline(const compute_pipeline_descriptor& descriptor)
    {
        const mtl_shader_module* module = m_shader_modules.lookup(descriptor.compute_shader.id);
        if (module == nullptr || module->stage != shader_stage::compute)
        {
            LOG_ERR("metal: create_compute_pipeline without a live compute shader");
            return {};
        }
        if (descriptor.bind_group_layouts.size() > max_bind_groups)
        {
            LOG_ERR("metal: create_compute_pipeline: more bind groups than Metal takes");
            return {};
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        mtl_pipeline record{};
        record.compute = true;
        for (size_t i = 0; i < descriptor.bind_group_layouts.size(); ++i)
        {
            if (const mtl_bind_group_layout* layout = m_bind_group_layouts.lookup(descriptor.bind_group_layouts[i].id);
                layout != nullptr)
            {
                record.groups[i] = layout->arguments;
            }
        }
        msl_shader info{};
        MTL::Function* const function = make_function(*module, record.groups, &info);
        if (function == nullptr)
        {
            pool->release();
            return {};
        }
        record.compute_shader = descriptor.compute_shader;
        record.workgroup_size = info.workgroup_size;
        record.needs_buffer_sizes = info.needs_buffer_sizes;
        record.compute_buffer_indices = info.buffer_indices;
        MTL::ComputePipelineDescriptor* const state = MTL::ComputePipelineDescriptor::alloc()->init();
        state->setComputeFunction(function);
        if (m_archive != nullptr)
        {
            state->setBinaryArchives(NS::Array::array(m_archive));
        }
        NS::Error* error = nullptr;
        MTL::ComputePipelineReflection* reflection = nullptr;
        record.compute_state =
            m_device->newComputePipelineState(state, MTL::PipelineOptionBindingInfo, &reflection, &error);
        if (reflection != nullptr)
        {
            record.compute_buffer_indices &= used_buffer_indices(reflection->bindings());
        }
        if (record.compute_state == nullptr)
        {
            LOG_ERR("metal: a compute pipeline state could not be compiled: %s", error_text(error));
        }
        else if (m_archive != nullptr)
        {
            NS::Error* archive_error = nullptr;
            if (m_archive->addComputePipelineFunctions(state, &archive_error))
            {
                m_archive_dirty = true;
            }
        }
        state->release();
        function->release();
        pool->release();
        if (record.compute_state == nullptr)
        {
            return {};
        }
        return pipeline{m_pipelines.insert(std::move(record))};
    }

    void mtl_device::release_pipeline(mtl_pipeline& record)
    {
        for (mtl_pipeline_variant& variant : record.variants)
        {
            release_deferred(variant.state);
        }
        record.variants.clear();
        release_deferred(record.vertex);
        release_deferred(record.fragment);
        release_deferred(record.object);
        release_deferred(record.mesh);
        release_deferred(record.depth_stencil);
        release_deferred(record.compute_state);
        record.vertex = nullptr;
        record.fragment = nullptr;
        record.object = nullptr;
        record.mesh = nullptr;
        record.depth_stencil = nullptr;
        record.compute_state = nullptr;
    }

    void mtl_device::destroy(pipeline handle)
    {
        if (mtl_pipeline* record = m_pipelines.lookup(handle.id); record != nullptr)
        {
            release_pipeline(*record);
            m_pipelines.remove(handle.id);
        }
    }

    void mtl_device::set_debug_name(pipeline /*handle*/, const char* /*name*/)
    {
        // A pipeline state's label is fixed at creation.
    }

    void mtl_device::prewarm_attachment_formats(const attachment_formats& formats)
    {
        for (const attachment_formats& known : m_prewarm)
        {
            if (same_attachment_formats(known, formats))
            {
                return;
            }
        }
        m_prewarm.push_back(formats);
    }

    void mtl_device::set_pipeline_compile_jobs(core::job_pool* /*jobs*/)
    {
        // Pipeline states compile on the calling thread; the binary
        // archive makes the compiles after the first run cheap.
    }

    pipeline_compile_stats mtl_device::compile_stats() const
    {
        return m_compile_stats;
    }

#if defined(ALPHAENGINE_TOOLS)
    bool mtl_device::shader_module_live(shader_module module)
    {
        return m_shader_modules.lookup(module.id) != nullptr;
    }

    bool mtl_device::reload_shader_modules(const std::vector<shader_module_update>& updates)
    {
        // The new code of every live module, as the modules it replaces.
        std::unordered_map<uint64_t, mtl_shader_module> replaced;
        for (const shader_module_update& update : updates)
        {
            if (const mtl_shader_module* module = m_shader_modules.lookup(update.module.id);
                module != nullptr && !update.code.empty())
            {
                replaced[update.module.id] = mtl_shader_module{module->stage, update.code};
            }
        }
        if (replaced.empty())
        {
            return true;
        }
        const auto module_of = [&](shader_module handle) -> const mtl_shader_module*
        {
            const auto found = replaced.find(handle.id);
            return found != replaced.end() ? &found->second : m_shader_modules.lookup(handle.id);
        };

        // Build every affected pipeline's new functions and compute states
        // first; nothing changes unless all of them build.
        struct rebuilt
        {
            mtl_pipeline* record{nullptr};
            MTL::Function* vertex{nullptr};
            MTL::Function* fragment{nullptr};
            MTL::ComputePipelineState* compute_state{nullptr};
            uint32_t vertex_buffer_indices{0};
            uint32_t fragment_buffer_indices{0};
            uint32_t compute_buffer_indices{0};
            std::vector<vertex_buffer_layout> vertex_input;
            // A mesh pipeline's new object and mesh functions, with what
            // goes with them.
            mtl_pipeline mesh_stages{};
        };
        std::vector<rebuilt> pipelines;
        bool ok = true;
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        m_pipelines.for_each(
            [&](mtl_pipeline& record)
            {
                if (!ok)
                {
                    return;
                }
                const bool affected = record.compute ? replaced.count(record.compute_shader.id) != 0
                                                     : replaced.count(record.descriptor.vertex_shader.id) != 0 ||
                                                           replaced.count(record.descriptor.fragment_shader.id) != 0 ||
                                                           replaced.count(record.descriptor.task_shader.id) != 0 ||
                                                           replaced.count(record.descriptor.mesh_shader.id) != 0;
                if (!affected)
                {
                    return;
                }
                rebuilt entry{&record};
                msl_shader info{};
                if (record.compute)
                {
                    MTL::Function* const function =
                        make_function(*module_of(record.compute_shader), record.groups, &info);
                    entry.compute_buffer_indices = info.buffer_indices;
                    if (function != nullptr)
                    {
                        MTL::ComputePipelineDescriptor* const state = MTL::ComputePipelineDescriptor::alloc()->init();
                        state->setComputeFunction(function);
                        NS::Error* error = nullptr;
                        MTL::ComputePipelineReflection* reflection = nullptr;
                        entry.compute_state = m_device->newComputePipelineState(
                            state, MTL::PipelineOptionBindingInfo, &reflection, &error);
                        if (reflection != nullptr)
                        {
                            entry.compute_buffer_indices &= used_buffer_indices(reflection->bindings());
                        }
                        if (entry.compute_state == nullptr)
                        {
                            LOG_ERR("metal: a reloaded compute pipeline did not build: %s", error_text(error));
                        }
                        state->release();
                        function->release();
                    }
                    ok = entry.compute_state != nullptr;
                }
                else if (record.mesh_pipeline)
                {
                    entry.mesh_stages.groups = record.groups;
                    const mtl_shader_module* task =
                        record.descriptor.task_shader.valid() ? module_of(record.descriptor.task_shader) : nullptr;
                    ok = make_mesh_functions(entry.mesh_stages, task, *module_of(record.descriptor.mesh_shader));
                    if (ok && record.descriptor.fragment_shader.valid())
                    {
                        entry.fragment =
                            make_function(*module_of(record.descriptor.fragment_shader), record.groups, &info);
                        entry.fragment_buffer_indices = info.buffer_indices;
                        ok = entry.fragment != nullptr;
                    }
                }
                else
                {
                    vertex_input_selection input =
                        vertex_input_of(record.descriptor, *module_of(record.descriptor.vertex_shader));
                    if (!input.problems.empty())
                    {
                        LOG_ERR("metal: a reloaded vertex shader does not match its pipeline's vertex buffer "
                                "layouts:\n%s",
                                input.problems.c_str());
                        ok = false;
                        return;
                    }
                    entry.vertex_input = std::move(input.buffers);
                    entry.vertex = make_function(*module_of(record.descriptor.vertex_shader), record.groups, &info);
                    entry.vertex_buffer_indices = info.buffer_indices;
                    if (record.descriptor.fragment_shader.valid())
                    {
                        entry.fragment =
                            make_function(*module_of(record.descriptor.fragment_shader), record.groups, &info);
                        entry.fragment_buffer_indices = info.buffer_indices;
                    }
                    ok = entry.vertex != nullptr &&
                         (entry.fragment != nullptr || !record.descriptor.fragment_shader.valid());
                }
                pipelines.push_back(entry);
            });
        if (!ok)
        {
            for (rebuilt& entry : pipelines)
            {
                release_deferred(entry.vertex);
                release_deferred(entry.fragment);
                release_deferred(entry.compute_state);
                release_deferred(entry.mesh_stages.object);
                release_deferred(entry.mesh_stages.mesh);
            }
            pool->release();
            LOG_ERR("metal: the shader reload was not applied; the pipelines keep their code");
            return false;
        }

        for (auto& [id, module] : replaced)
        {
            m_shader_modules.lookup(id)->spirv = std::move(module.spirv);
        }
        for (rebuilt& entry : pipelines)
        {
            mtl_pipeline& record = *entry.record;
            if (record.compute)
            {
                release_deferred(record.compute_state);
                record.compute_state = entry.compute_state;
                record.compute_buffer_indices = entry.compute_buffer_indices;
                continue;
            }
            // The variants the pipeline had are rebuilt against the new functions.
            std::vector<mtl_pipeline_variant> variants = std::move(record.variants);
            record.variants.clear();
            release_deferred(record.vertex);
            release_deferred(record.fragment);
            release_deferred(record.object);
            release_deferred(record.mesh);
            record.vertex = entry.vertex;
            record.fragment = entry.fragment;
            record.vertex_buffer_indices = entry.vertex_buffer_indices;
            record.fragment_buffer_indices = entry.fragment_buffer_indices;
            record.vertex_input = std::move(entry.vertex_input);
            record.object = entry.mesh_stages.object;
            record.mesh = entry.mesh_stages.mesh;
            record.object_buffer_indices = entry.mesh_stages.object_buffer_indices;
            record.mesh_buffer_indices = entry.mesh_stages.mesh_buffer_indices;
            record.object_threads = entry.mesh_stages.object_threads;
            record.mesh_threads = entry.mesh_stages.mesh_threads;
            record.payload_size = entry.mesh_stages.payload_size;
            for (mtl_pipeline_variant& variant : variants)
            {
                release_deferred(variant.state);
                compile_variant(record, variant.formats, variant.strides);
            }
        }
        pool->release();
        LOG_INF("metal: reloaded %zu shader module(s), rebuilt %zu pipeline(s)", replaced.size(), pipelines.size());
        return true;
    }
#endif

    // -- The binary archive ----------------------------------------------------------

    void mtl_device::open_archive()
    {
        const std::filesystem::path& directory = shader_cache_directory();
        if (directory.empty())
        {
            return;
        }
        std::error_code ignored;
        std::filesystem::create_directories(directory, ignored);
        const std::filesystem::path file = directory / "metal_pipelines.bin";
        m_archive_path = file.string();
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        // A teammate's archive for this device and OS, where this machine has none; one the device cannot read is
        // started over below.
        m_archive_key =
            shared_pipeline_cache_key("metal",
                                      std::string{"metal:"} + m_device->name()->utf8String() + ":" +
                                          NS::ProcessInfo::processInfo()->operatingSystemVersionString()->utf8String());
        if (fetch_shared_pipeline_cache_file(file, m_archive_key))
        {
            LOG_INF("metal: the pipeline archive starts from the shared copy");
        }
        MTL::BinaryArchiveDescriptor* const description = MTL::BinaryArchiveDescriptor::alloc()->init();
        const bool exists = std::filesystem::exists(file, ignored);
        if (exists)
        {
            description->setUrl(NS::URL::fileURLWithPath(ns_string(m_archive_path)));
        }
        NS::Error* error = nullptr;
        m_archive = m_device->newBinaryArchive(description, &error);
        if (m_archive == nullptr && exists)
        {
            // An archive another device or OS version wrote: start a new one.
            LOG_INF("metal: the pipeline archive could not be read (%s); starting a new one", error_text(error));
            description->setUrl(nullptr);
            m_archive = m_device->newBinaryArchive(description, &error);
        }
        description->release();
        pool->release();
        if (m_archive == nullptr)
        {
            LOG_WRN("metal: no pipeline archive: %s", error_text(error));
            return;
        }
        LOG_INF("metal: pipeline archive %s%s", m_archive_path.c_str(), exists ? "" : " (new)");
    }

    void mtl_device::save_archive()
    {
        if (m_archive == nullptr)
        {
            return;
        }
        if (m_archive_dirty)
        {
            NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
            NS::Error* error = nullptr;
            if (!m_archive->serializeToURL(NS::URL::fileURLWithPath(ns_string(m_archive_path)), &error))
            {
                LOG_WRN("metal: the pipeline archive was not written: %s", error_text(error));
            }
            else
            {
                share_pipeline_cache_file(m_archive_path, m_archive_key);
            }
            pool->release();
        }
        m_archive->release();
        m_archive = nullptr;
        m_archive_dirty = false;
    }
} // namespace rendering_engine::gpu::backend::metal
