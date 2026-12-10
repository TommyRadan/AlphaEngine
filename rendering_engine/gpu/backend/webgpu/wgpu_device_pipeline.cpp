// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/webgpu/wgpu_device.hpp>
#include <rendering_engine/gpu/backend/webgpu/wgpu_translate.hpp>
#include <rendering_engine/gpu/pipeline_limits.hpp>
#include <rendering_engine/gpu/wgsl.hpp>

namespace rendering_engine::gpu::backend::webgpu
{
    namespace
    {
        bool is_float32_format(texture_format format)
        {
            return format == texture_format::r32_float || format == texture_format::rg32_float ||
                   format == texture_format::rgba32_float;
        }

        bool sampler_filters(const sampler_descriptor& descriptor)
        {
            return descriptor.min_filter == filter_mode::linear || descriptor.mag_filter == filter_mode::linear ||
                   descriptor.mipmap == mipmap_mode::linear;
        }

        const binding_value* find_value(const bind_group_descriptor& descriptor, uint32_t binding, binding_kind kind)
        {
            for (const binding_value& value : descriptor.entries)
            {
                if (value.binding == binding && value.kind == kind)
                {
                    return &value;
                }
            }
            return nullptr;
        }

        void append(std::string& key, uint64_t value)
        {
            key += std::to_string(value);
            key += ',';
        }

        // The source file a SPIR-V module was compiled from, as its debug
        // information names it (OpString / OpSource), for the log; empty
        // without one.
        std::string spirv_source_name(const std::vector<uint32_t>& spirv)
        {
            constexpr uint32_t op_string = 7;
            for (size_t at = 5; at < spirv.size();)
            {
                const uint32_t count = spirv[at] >> 16;
                if (count == 0)
                {
                    break;
                }
                if ((spirv[at] & 0xFFFFu) == op_string && count > 2 && at + count <= spirv.size())
                {
                    const auto* text = reinterpret_cast<const char*>(&spirv[at + 2]);
                    std::string name{text, strnlen(text, (count - 2) * sizeof(uint32_t))};
                    const size_t slash = name.find_last_of("/\\");
                    return slash == std::string::npos ? name : name.substr(slash + 1);
                }
                at += count;
            }
            return {};
        }

        std::string formats_key(const attachment_formats& formats, wgpu::TextureFormat swapchain)
        {
            std::string key = "f";
            append(key, formats.color_count);
            for (uint32_t i = 0; i < formats.color_count && i < max_color_attachments; ++i)
            {
                append(key,
                       formats.swapchain ? static_cast<uint64_t>(swapchain)
                                         : static_cast<uint64_t>(to_wgpu_format(formats.color[i])));
            }
            append(key, formats.has_depth ? static_cast<uint64_t>(to_wgpu_format(formats.depth)) + 1 : 0);
            append(key, formats.sample_count);
            return key;
        }
    } // namespace

    shader_module wgpu_device::create_shader_module(const shader_module_descriptor& descriptor)
    {
        if (descriptor.code.empty())
        {
            return {};
        }
        // WGSL (shader_target::wgsl), or SPIR-V a caller compiled itself,
        // which Tint translates here.
        std::string wgsl{wgsl_text(descriptor.code)};
        if (wgsl.empty())
        {
            const std::string source_name = spirv_source_name(descriptor.code);
            const char* name = source_name.empty() ? "a shader module" : source_name.c_str();
            LOG_DBG("webgpu: translating %s to WGSL", name);
            std::string error;
            std::optional<std::string> translated = wgsl_from_spirv(descriptor.code, error);
            if (!translated.has_value())
            {
                LOG_ERR("webgpu: %s does not translate to WGSL: %s", name, error.c_str());
                return {};
            }
            wgsl = std::move(*translated);
        }
        module_record record{};
        record.stage = descriptor.stage;
        record.bindings = reflect_wgsl(wgsl);
        record.push_constants = std::any_of(record.bindings.begin(),
                                            record.bindings.end(),
                                            [](const wgsl_binding& binding) {
                                                return binding.group == wgsl_push_constant_group &&
                                                       binding.binding == wgsl_push_constant_binding;
                                            });
        wgpu::ShaderSourceWGSL source{};
        source.code = wgpu::StringView{wgsl.data(), wgsl.size()};
        wgpu::ShaderModuleDescriptor native{};
        native.nextInChain = &source;
        record.module = m_device.CreateShaderModule(&native);
        if (!record.module)
        {
            return {};
        }
        return shader_module{m_modules.insert(std::move(record))};
    }

    void wgpu_device::destroy(shader_module handle)
    {
        m_modules.remove(handle.id);
    }

    bind_group_layout wgpu_device::create_bind_group_layout(const bind_group_layout_descriptor& descriptor)
    {
        return bind_group_layout{m_layouts.insert(descriptor)};
    }

    void wgpu_device::destroy(bind_group_layout handle)
    {
        m_layouts.remove(handle.id);
    }

    namespace
    {
        // What a stage's WGSL binds, by kind, as WebGPU's per-stage limits count it: the push constants' uniform
        // among the uniform buffers.
        stage_binding_counts count_wgsl_bindings(shader_stage stage, const std::vector<wgsl_binding>& bindings)
        {
            stage_binding_counts counts{};
            counts.stage = stage;
            for (const wgsl_binding& binding : bindings)
            {
                switch (binding.kind)
                {
                case wgsl_resource_kind::uniform_buffer:
                    ++counts.uniform_buffers;
                    break;
                case wgsl_resource_kind::storage_buffer:
                case wgsl_resource_kind::read_only_storage:
                    ++counts.storage_buffers;
                    break;
                case wgsl_resource_kind::sampler:
                case wgsl_resource_kind::comparison_sampler:
                    ++counts.samplers;
                    break;
                case wgsl_resource_kind::texture:
                    ++counts.sampled_textures;
                    break;
                case wgsl_resource_kind::storage_texture:
                    ++counts.storage_textures;
                    break;
                case wgsl_resource_kind::acceleration_structure:
                    break;
                }
            }
            return counts;
        }

        // Adds the declarations of `module`, used by `stage`, to `record`.
        void
        declare(wgpu_device::pipeline_record& record, const wgpu_device::module_record& module, shader_stages stage)
        {
            for (const wgsl_binding& binding : module.bindings)
            {
                if (binding.group == wgsl_push_constant_group && binding.binding == wgsl_push_constant_binding)
                {
                    record.push_constant_stages |= stage;
                    continue;
                }
                bool merged = false;
                for (auto& [declared, stages] : record.declared)
                {
                    if (declared.group == binding.group && declared.binding == binding.binding)
                    {
                        stages |= stage;
                        merged = true;
                        break;
                    }
                }
                if (!merged)
                {
                    record.declared.emplace_back(binding, stage);
                }
            }
        }
    } // namespace

    pipeline wgpu_device::create_pipeline(const pipeline_descriptor& descriptor)
    {
        if (descriptor.geometry_shader.valid() || descriptor.tessellation_control_shader.valid() ||
            descriptor.tessellation_evaluation_shader.valid() || is_mesh_pipeline(descriptor))
        {
            LOG_ERR("webgpu: a pipeline with geometry, tessellation or mesh shaders; WebGPU has none");
            return {};
        }
        const module_record* vertex = m_modules.lookup(descriptor.vertex_shader.id);
        const module_record* fragment =
            descriptor.fragment_shader.valid() ? m_modules.lookup(descriptor.fragment_shader.id) : nullptr;
        if (vertex == nullptr || (descriptor.fragment_shader.valid() && fragment == nullptr))
        {
            LOG_ERR("webgpu: create_pipeline: a shader module is not live");
            return {};
        }
        std::vector<stage_binding_counts> counts{count_wgsl_bindings(vertex->stage, vertex->bindings)};
        if (fragment != nullptr)
        {
            counts.push_back(count_wgsl_bindings(fragment->stage, fragment->bindings));
        }
        if (const std::string problems = check_pipeline_limits("the pipeline", counts, m_limits); !problems.empty())
        {
            LOG_ERR("webgpu: create_pipeline: the shaders bind more than the device lets a stage reach; the pipeline "
                    "is not created:\n%s",
                    problems.c_str());
            return {};
        }
        pipeline_record record{};
        record.graphics = descriptor;
        declare(record, *vertex, shader_stages_vertex);
        if (fragment != nullptr)
        {
            declare(record, *fragment, shader_stages_fragment);
        }
        record.group_count =
            static_cast<uint32_t>(std::min<size_t>(descriptor.bind_group_layouts.size(), max_bind_groups));
        if (record.push_constant_stages != 0u)
        {
            record.group_count = max_bind_groups;
        }
        ++m_compile_stats.compiled_ahead;
        return pipeline{m_pipelines.insert(std::move(record))};
    }

    pipeline wgpu_device::create_compute_pipeline(const compute_pipeline_descriptor& descriptor)
    {
        const module_record* compute = m_modules.lookup(descriptor.compute_shader.id);
        if (compute == nullptr)
        {
            LOG_ERR("webgpu: create_compute_pipeline: the shader module is not live");
            return {};
        }
        const stage_binding_counts counts = count_wgsl_bindings(compute->stage, compute->bindings);
        if (const std::string problems =
                check_pipeline_limits("the pipeline", std::span<const stage_binding_counts>{&counts, 1}, m_limits);
            !problems.empty())
        {
            LOG_ERR("webgpu: create_compute_pipeline: the shader binds more than the device lets a stage reach; the "
                    "pipeline is not created:\n%s",
                    problems.c_str());
            return {};
        }
        pipeline_record record{};
        record.compute = true;
        record.compute_descriptor = descriptor;
        declare(record, *compute, shader_stages_compute);
        record.group_count =
            static_cast<uint32_t>(std::min<size_t>(descriptor.bind_group_layouts.size(), max_bind_groups));
        if (record.push_constant_stages != 0u)
        {
            record.group_count = max_bind_groups;
        }
        ++m_compile_stats.compiled_ahead;
        return pipeline{m_pipelines.insert(std::move(record))};
    }

    void wgpu_device::destroy(pipeline handle)
    {
        m_pipelines.remove(handle.id);
    }

    bind_group wgpu_device::create_bind_group(const bind_group_descriptor& descriptor)
    {
        if (m_layouts.lookup(descriptor.layout.id) == nullptr)
        {
            LOG_ERR("webgpu: create_bind_group: the layout is not live");
            return {};
        }
        bind_group_record record{};
        record.descriptor = descriptor;
        return bind_group{m_bind_groups.insert(std::move(record))};
    }

    void wgpu_device::destroy(bind_group handle)
    {
        m_bind_groups.remove(handle.id);
    }

    wgpu_device::resolved_layout wgpu_device::layout_for(const pipeline_record& record,
                                                         uint32_t group,
                                                         const bind_group_record* bound,
                                                         const bind_group_layout_descriptor* engine_layout)
    {
        std::vector<wgpu::BindGroupLayoutEntry> entries;
        std::string key = "g";
        auto declared_at = [&](uint32_t binding) -> const std::pair<wgsl_binding, shader_stages>*
        {
            for (const auto& entry : record.declared)
            {
                if (entry.first.group == group && entry.first.binding == binding)
                {
                    return &entry;
                }
            }
            return nullptr;
        };
        // A sampler entry for `binding`, of the type the shader declares or
        // the sampler it is bound to filters with.
        auto add_sampler = [&](uint32_t binding, const sampler_record* bound_sampler)
        {
            const auto* declared = declared_at(binding);
            wgpu::BindGroupLayoutEntry entry{};
            entry.binding = binding;
            entry.visibility = declared != nullptr ? to_wgpu_stages(declared->second) : wgpu::ShaderStage::None;
            const bool comparison =
                (declared != nullptr && declared->first.kind == wgsl_resource_kind::comparison_sampler) ||
                (bound_sampler != nullptr && bound_sampler->descriptor.compare_enabled);
            if (comparison)
            {
                entry.sampler.type = wgpu::SamplerBindingType::Comparison;
            }
            else if (bound_sampler != nullptr && !sampler_filters(bound_sampler->descriptor))
            {
                entry.sampler.type = wgpu::SamplerBindingType::NonFiltering;
            }
            else
            {
                entry.sampler.type = wgpu::SamplerBindingType::Filtering;
            }
            append(key, binding);
            append(key, 10 + static_cast<uint64_t>(entry.sampler.type));
            append(key, static_cast<uint64_t>(entry.visibility));
            entries.push_back(entry);
        };
        if (engine_layout != nullptr)
        {
            for (const bind_group_layout_entry& engine_entry : engine_layout->entries)
            {
                const auto* declared = declared_at(engine_entry.binding);
                const wgpu::ShaderStage visibility =
                    declared != nullptr ? to_wgpu_stages(declared->second) : wgpu::ShaderStage::None;
                wgpu::BindGroupLayoutEntry entry{};
                entry.binding = engine_entry.binding;
                entry.visibility = visibility;
                switch (engine_entry.kind)
                {
                case binding_kind::uniform_buffer:
                    entry.buffer.type = wgpu::BufferBindingType::Uniform;
                    entry.buffer.hasDynamicOffset = engine_entry.has_dynamic_offset;
                    break;
                case binding_kind::storage_buffer:
                    entry.buffer.type =
                        declared != nullptr && declared->first.kind == wgsl_resource_kind::storage_buffer
                            ? wgpu::BufferBindingType::Storage
                            : wgpu::BufferBindingType::ReadOnlyStorage;
                    entry.buffer.hasDynamicOffset = engine_entry.has_dynamic_offset;
                    break;
                case binding_kind::texture:
                {
                    const binding_value* value =
                        bound != nullptr ? find_value(bound->descriptor, engine_entry.binding, binding_kind::texture)
                                         : nullptr;
                    texture_record* texture_value =
                        value != nullptr ? m_textures.lookup(value->texture_value.id) : nullptr;
                    if (texture_value == nullptr)
                    {
                        texture_value = m_textures.lookup(placeholder_texture(engine_entry.dimension).id);
                    }
                    const texture_format format =
                        texture_value != nullptr ? texture_value->descriptor.format : texture_format::rgba8_unorm;
                    const wgsl_sample_type declared_type =
                        declared != nullptr ? declared->first.sample_type : wgsl_sample_type::float_type;
                    switch (declared_type)
                    {
                    case wgsl_sample_type::depth:
                        entry.texture.sampleType = wgpu::TextureSampleType::Depth;
                        break;
                    case wgsl_sample_type::sint_type:
                        entry.texture.sampleType = wgpu::TextureSampleType::Sint;
                        break;
                    case wgsl_sample_type::uint_type:
                        entry.texture.sampleType = wgpu::TextureSampleType::Uint;
                        break;
                    case wgsl_sample_type::float_type:
                        entry.texture.sampleType =
                            is_depth_texture_format(format) || (is_float32_format(format) && !m_float32_filterable)
                                ? wgpu::TextureSampleType::UnfilterableFloat
                                : wgpu::TextureSampleType::Float;
                        if (declared == nullptr && format == texture_format::r32_uint)
                        {
                            entry.texture.sampleType = wgpu::TextureSampleType::Uint;
                        }
                        break;
                    }
                    entry.texture.viewDimension = to_wgpu_view_dimension(
                        texture_value != nullptr ? texture_value->descriptor.dimension : engine_entry.dimension);
                    entry.texture.multisampled = texture_value != nullptr && texture_value->descriptor.sample_count > 1;
                    append(key, entry.binding);
                    append(key, 20 + static_cast<uint64_t>(entry.texture.sampleType));
                    append(key, static_cast<uint64_t>(entry.texture.viewDimension));
                    append(key, entry.texture.multisampled ? 1 : 0);
                    append(key, static_cast<uint64_t>(entry.visibility));
                    entries.push_back(entry);
                    if (has_sampler_binding(engine_entry))
                    {
                        const binding_value* standalone =
                            bound != nullptr
                                ? find_value(bound->descriptor, engine_entry.binding, binding_kind::sampler)
                                : nullptr;
                        const sampler_record* chosen =
                            standalone != nullptr ? m_samplers.lookup(standalone->sampler_value.id) : nullptr;
                        if (chosen == nullptr && texture_value != nullptr)
                        {
                            chosen = m_samplers.lookup(texture_value->texture_sampler.id);
                        }
                        add_sampler(sampler_binding(engine_entry.binding), chosen);
                    }
                    continue;
                }
                case binding_kind::sampler:
                {
                    const binding_value* value =
                        bound != nullptr ? find_value(bound->descriptor, engine_entry.binding, binding_kind::sampler)
                                         : nullptr;
                    add_sampler(engine_entry.binding,
                                value != nullptr ? m_samplers.lookup(value->sampler_value.id) : nullptr);
                    continue;
                }
                case binding_kind::storage_texture:
                {
                    entry.storageTexture.access = to_wgpu_storage_access(
                        declared != nullptr ? declared->first.access : engine_entry.storage_access_mode);
                    entry.storageTexture.format = declared != nullptr && !declared->first.storage_format.empty()
                                                      ? storage_format_from_wgsl(declared->first.storage_format.c_str())
                                                      : to_wgpu_format(engine_entry.storage_format);
                    entry.storageTexture.viewDimension = to_wgpu_view_dimension(engine_entry.dimension);
                    if (engine_entry.dimension == texture_dimension::cube)
                    {
                        entry.storageTexture.viewDimension = wgpu::TextureViewDimension::e2DArray;
                    }
                    append(key, entry.binding);
                    append(key, 40 + static_cast<uint64_t>(entry.storageTexture.access));
                    append(key, static_cast<uint64_t>(entry.storageTexture.format));
                    append(key, static_cast<uint64_t>(entry.storageTexture.viewDimension));
                    append(key, static_cast<uint64_t>(entry.visibility));
                    entries.push_back(entry);
                    continue;
                }
                case binding_kind::acceleration_structure:
                    // WebGPU has no ray queries (device_features::ray_query is
                    // off), so no pipeline binds one.
                    continue;
                }
                append(key, entry.binding);
                append(key, 1 + static_cast<uint64_t>(entry.buffer.type));
                append(key, entry.buffer.hasDynamicOffset ? 1 : 0);
                append(key, static_cast<uint64_t>(entry.visibility));
                entries.push_back(entry);
            }
        }
        if (group == wgsl_push_constant_group && record.push_constant_stages != 0u)
        {
            wgpu::BindGroupLayoutEntry entry{};
            entry.binding = wgsl_push_constant_binding;
            entry.visibility = to_wgpu_stages(record.push_constant_stages);
            entry.buffer.type = wgpu::BufferBindingType::Uniform;
            entry.buffer.hasDynamicOffset = true;
            append(key, entry.binding);
            append(key, 99);
            append(key, static_cast<uint64_t>(entry.visibility));
            entries.push_back(entry);
        }

        resolved_layout out{};
        out.key = std::move(key);
        wgpu::BindGroupLayout& cached = m_layout_cache[out.key];
        if (!cached)
        {
            wgpu::BindGroupLayoutDescriptor descriptor{};
            descriptor.entryCount = entries.size();
            descriptor.entries = entries.data();
            cached = m_device.CreateBindGroupLayout(&descriptor);
        }
        out.layout = cached;
        return out;
    }

    wgpu::BindGroup wgpu_device::bind_group_for(const resolved_layout& layout,
                                                uint32_t group,
                                                const bind_group_record* bound,
                                                const bind_group_layout_descriptor* engine_layout)
    {
        std::vector<wgpu::BindGroupEntry> entries;
        // Views made for this bind group, kept alive until it is made.
        std::vector<wgpu::TextureView> views;
        if (engine_layout != nullptr && bound != nullptr)
        {
            for (const bind_group_layout_entry& engine_entry : engine_layout->entries)
            {
                wgpu::BindGroupEntry entry{};
                entry.binding = engine_entry.binding;
                switch (engine_entry.kind)
                {
                case binding_kind::uniform_buffer:
                case binding_kind::storage_buffer:
                {
                    const binding_value* value = find_value(bound->descriptor, engine_entry.binding, engine_entry.kind);
                    const buffer_record* source = value != nullptr ? m_buffers.lookup(value->buffer_value.id) : nullptr;
                    if (source == nullptr)
                    {
                        LOG_ERR("webgpu: bind group binding %u names no live buffer", engine_entry.binding);
                        return nullptr;
                    }
                    entry.buffer = source->buffer;
                    entry.offset = value->offset;
                    entry.size = value->size != 0 ? value->size : wgpu::kWholeSize;
                    entries.push_back(entry);
                    break;
                }
                case binding_kind::texture:
                {
                    const binding_value* value =
                        find_value(bound->descriptor, engine_entry.binding, binding_kind::texture);
                    const texture_record* source =
                        value != nullptr ? m_textures.lookup(value->texture_value.id) : nullptr;
                    if (source == nullptr)
                    {
                        source = m_textures.lookup(placeholder_texture(engine_entry.dimension).id);
                    }
                    if (source == nullptr)
                    {
                        LOG_ERR("webgpu: bind group binding %u names no live texture", engine_entry.binding);
                        return nullptr;
                    }
                    entry.textureView = source->view;
                    entries.push_back(entry);
                    if (has_sampler_binding(engine_entry))
                    {
                        const binding_value* standalone =
                            find_value(bound->descriptor, engine_entry.binding, binding_kind::sampler);
                        const sampler_record* chosen =
                            standalone != nullptr ? m_samplers.lookup(standalone->sampler_value.id) : nullptr;
                        if (chosen == nullptr)
                        {
                            chosen = m_samplers.lookup(source->texture_sampler.id);
                        }
                        if (chosen == nullptr)
                        {
                            chosen = m_samplers.lookup(cached_sampler(sampler_descriptor{}).id);
                        }
                        wgpu::BindGroupEntry sampler_entry{};
                        sampler_entry.binding = sampler_binding(engine_entry.binding);
                        sampler_entry.sampler = chosen != nullptr ? chosen->sampler : nullptr;
                        entries.push_back(sampler_entry);
                    }
                    break;
                }
                case binding_kind::sampler:
                {
                    const binding_value* value =
                        find_value(bound->descriptor, engine_entry.binding, binding_kind::sampler);
                    const sampler_record* chosen =
                        value != nullptr ? m_samplers.lookup(value->sampler_value.id) : nullptr;
                    if (chosen == nullptr)
                    {
                        LOG_ERR("webgpu: bind group binding %u names no live sampler", engine_entry.binding);
                        return nullptr;
                    }
                    entry.sampler = chosen->sampler;
                    entries.push_back(entry);
                    break;
                }
                case binding_kind::storage_texture:
                {
                    const binding_value* value =
                        find_value(bound->descriptor, engine_entry.binding, binding_kind::storage_texture);
                    const texture_record* source =
                        value != nullptr ? m_textures.lookup(value->texture_value.id) : nullptr;
                    if (source == nullptr || value->storage_level >= source->mip_levels)
                    {
                        LOG_ERR("webgpu: bind group binding %u names no live storage texture level",
                                engine_entry.binding);
                        return nullptr;
                    }
                    wgpu::TextureViewDescriptor view{};
                    view.dimension = source->descriptor.dimension == texture_dimension::d3
                                         ? wgpu::TextureViewDimension::e3D
                                     : source->layers > 1 ? wgpu::TextureViewDimension::e2DArray
                                                          : wgpu::TextureViewDimension::e2D;
                    view.baseMipLevel = value->storage_level;
                    view.mipLevelCount = 1;
                    views.push_back(source->texture.CreateView(&view));
                    entry.textureView = views.back();
                    entries.push_back(entry);
                    break;
                }
                case binding_kind::acceleration_structure:
                    break;
                }
            }
        }
        if (group == wgsl_push_constant_group && layout.key.find(",99,") != std::string::npos)
        {
            wgpu::BindGroupEntry entry{};
            entry.binding = wgsl_push_constant_binding;
            entry.buffer = m_push_buffer;
            entry.offset = 0;
            entry.size = push_constant_slot;
            entries.push_back(entry);
        }
        wgpu::BindGroupDescriptor descriptor{};
        descriptor.layout = layout.layout;
        descriptor.entryCount = entries.size();
        descriptor.entries = entries.data();
        return m_device.CreateBindGroup(&descriptor);
    }

    wgpu::RenderPipeline wgpu_device::make_render_pipeline(const pipeline_record& record,
                                                           const std::vector<wgpu::BindGroupLayout>& layouts,
                                                           const attachment_formats& formats,
                                                           std::span<const uint32_t> vertex_strides)
    {
        const pipeline_descriptor& descriptor = record.graphics;
        const module_record* vertex = m_modules.lookup(descriptor.vertex_shader.id);
        const module_record* fragment =
            descriptor.fragment_shader.valid() ? m_modules.lookup(descriptor.fragment_shader.id) : nullptr;
        if (vertex == nullptr)
        {
            return nullptr;
        }
        wgpu::PipelineLayoutDescriptor layout_descriptor{};
        layout_descriptor.bindGroupLayoutCount = layouts.size();
        layout_descriptor.bindGroupLayouts = layouts.data();
        const wgpu::PipelineLayout layout = m_device.CreatePipelineLayout(&layout_descriptor);

        // The vertex buffers and their attributes.
        std::vector<wgpu::VertexBufferLayout> buffers;
        std::vector<std::vector<wgpu::VertexAttribute>> attributes;
        attributes.reserve(descriptor.vertex_buffers.size());
        for (const vertex_buffer_layout& source : descriptor.vertex_buffers)
        {
            std::vector<wgpu::VertexAttribute>& out = attributes.emplace_back();
            for (const vertex_attribute& attribute : source.attributes)
            {
                wgpu::VertexAttribute native{};
                native.format = to_wgpu_vertex_format(attribute.type, attribute.components, attribute.normalized);
                native.offset = attribute.offset;
                native.shaderLocation = attribute.location;
                if (native.format == no_vertex_format)
                {
                    LOG_ERR("webgpu: vertex attribute %u has no WebGPU format", attribute.location);
                    continue;
                }
                out.push_back(native);
            }
            // The stride the buffer is bound with, else the pipeline's, as
            // Vulkan's dynamic stride: a pipeline with a stride of 0 leaves
            // it to the binding.
            const size_t slot = buffers.size();
            const uint32_t bound_stride = slot < vertex_strides.size() ? vertex_strides[slot] : 0u;
            wgpu::VertexBufferLayout buffer{};
            buffer.arrayStride = bound_stride != 0 ? bound_stride : source.stride;
            buffer.stepMode = source.step_mode == vertex_step_mode::instance ? wgpu::VertexStepMode::Instance
                                                                             : wgpu::VertexStepMode::Vertex;
            buffer.attributeCount = out.size();
            buffer.attributes = out.data();
            buffers.push_back(buffer);
        }

        wgpu::RenderPipelineDescriptor native{};
        native.layout = layout;
        native.vertex.module = vertex->module;
        native.vertex.bufferCount = buffers.size();
        native.vertex.buffers = buffers.data();
        native.primitive.topology = to_wgpu_topology(descriptor.topology);
        native.primitive.frontFace = to_wgpu_front_face(descriptor.rasterizer.front);
        native.primitive.cullMode = to_wgpu_cull(descriptor.rasterizer.cull);
        native.multisample.count = formats.sample_count;

        wgpu::DepthStencilState depth_stencil{};
        if (formats.has_depth)
        {
            depth_stencil.format = to_wgpu_format(formats.depth);
            depth_stencil.depthWriteEnabled = descriptor.depth.test_enabled && descriptor.depth.write_enabled
                                                  ? wgpu::OptionalBool::True
                                                  : wgpu::OptionalBool::False;
            depth_stencil.depthCompare = descriptor.depth.test_enabled ? to_wgpu_compare(descriptor.depth.compare)
                                                                       : wgpu::CompareFunction::Always;
            if (descriptor.stencil.test_enabled && has_stencil_plane(formats.depth))
            {
                auto face = [](const stencil_face_state& state)
                {
                    wgpu::StencilFaceState out{};
                    out.compare = to_wgpu_compare(state.compare);
                    out.failOp = to_wgpu_stencil_op(state.fail_op);
                    out.depthFailOp = to_wgpu_stencil_op(state.depth_fail_op);
                    out.passOp = to_wgpu_stencil_op(state.pass_op);
                    return out;
                };
                depth_stencil.stencilFront = face(descriptor.stencil.front);
                depth_stencil.stencilBack = face(descriptor.stencil.back);
                depth_stencil.stencilReadMask = descriptor.stencil.read_mask;
                depth_stencil.stencilWriteMask = descriptor.stencil.write_mask;
            }
            if (descriptor.depth_bias.enabled)
            {
                depth_stencil.depthBias = static_cast<int32_t>(descriptor.depth_bias.constant);
                depth_stencil.depthBiasSlopeScale = descriptor.depth_bias.slope;
                depth_stencil.depthBiasClamp = descriptor.depth_bias.clamp;
            }
            native.depthStencil = &depth_stencil;
        }

        std::array<wgpu::ColorTargetState, max_color_attachments> targets{};
        std::array<wgpu::BlendState, max_color_attachments> blends{};
        wgpu::FragmentState fragment_state{};
        if (fragment != nullptr)
        {
            for (uint32_t i = 0; i < formats.color_count && i < max_color_attachments; ++i)
            {
                const blend_state& blend =
                    i < descriptor.attachment_blend.size() ? descriptor.attachment_blend[i] : descriptor.blend;
                targets[i].format = formats.swapchain ? m_surface_format : to_wgpu_format(formats.color[i]);
                targets[i].writeMask = to_wgpu_write_mask(blend.write_mask);
                if (blend.enabled)
                {
                    blends[i].color.srcFactor = to_wgpu_blend_factor(blend.src);
                    blends[i].color.dstFactor = to_wgpu_blend_factor(blend.dst);
                    blends[i].color.operation = to_wgpu_blend_op(blend.op);
                    blends[i].alpha = blends[i].color;
                    targets[i].blend = &blends[i];
                }
            }
            fragment_state.module = fragment->module;
            fragment_state.targetCount = formats.color_count;
            fragment_state.targets = targets.data();
            native.fragment = &fragment_state;
        }
        ++m_compile_stats.compiled_while_recording;
        ++m_compile_stats.compiled_while_recording_this_frame;
        return m_device.CreateRenderPipeline(&native);
    }

    wgpu::ComputePipeline wgpu_device::make_compute_pipeline(const pipeline_record& record,
                                                             const std::vector<wgpu::BindGroupLayout>& layouts)
    {
        const module_record* compute = m_modules.lookup(record.compute_descriptor.compute_shader.id);
        if (compute == nullptr)
        {
            return nullptr;
        }
        wgpu::PipelineLayoutDescriptor layout_descriptor{};
        layout_descriptor.bindGroupLayoutCount = layouts.size();
        layout_descriptor.bindGroupLayouts = layouts.data();
        wgpu::ComputePipelineDescriptor native{};
        native.layout = m_device.CreatePipelineLayout(&layout_descriptor);
        native.compute.module = compute->module;
        ++m_compile_stats.compiled_while_recording;
        ++m_compile_stats.compiled_while_recording_this_frame;
        return m_device.CreateComputePipeline(&native);
    }

    wgpu_device::resolved_draw wgpu_device::resolve(pipeline_record& record,
                                                    const std::array<bind_group, max_bind_groups>& groups,
                                                    const attachment_formats* formats,
                                                    std::span<const uint32_t> vertex_strides)
    {
        resolved_draw out{};
        std::string key = formats != nullptr ? formats_key(*formats, m_surface_format) : std::string{"c"};
        if (!record.compute)
        {
            key += 's';
            for (size_t slot = 0; slot < record.graphics.vertex_buffers.size() && slot < vertex_strides.size(); ++slot)
            {
                append(key, vertex_strides[slot]);
            }
        }
        std::vector<wgpu::BindGroupLayout> layouts;
        const std::vector<bind_group_layout>& engine_layouts =
            record.compute ? record.compute_descriptor.bind_group_layouts : record.graphics.bind_group_layouts;
        for (uint32_t group = 0; group < record.group_count; ++group)
        {
            const bind_group_layout_descriptor* engine_layout =
                group < engine_layouts.size() ? m_layouts.lookup(engine_layouts[group].id) : nullptr;
            const bind_group_record* bound = groups[group].valid() ? m_bind_groups.lookup(groups[group].id) : nullptr;
            if (engine_layout != nullptr && !engine_layout->entries.empty() && bound == nullptr)
            {
                LOG_TRC("webgpu: a draw leaves group %u of its pipeline unbound; skipped", group);
                return out;
            }
            const resolved_layout layout = layout_for(record, group, bound, engine_layout);
            key += layout.key;
            key += '|';
            layouts.push_back(layout.layout);
            if (bound != nullptr)
            {
                // The bind group as this layout sees it, made once.
                auto* mutable_bound = m_bind_groups.lookup(groups[group].id);
                wgpu::BindGroup& made = mutable_bound->made[layout.key];
                if (!made)
                {
                    made = bind_group_for(layout, group, bound, engine_layout);
                }
                out.groups[group] = made;
            }
            else
            {
                wgpu::BindGroup& supplied = m_supplied_groups[layout.key];
                if (!supplied)
                {
                    supplied = bind_group_for(layout, group, nullptr, nullptr);
                }
                out.groups[group] = supplied;
            }
            if (!out.groups[group])
            {
                return out;
            }
        }
        out.group_count = record.group_count;
        if (record.compute)
        {
            wgpu::ComputePipeline& variant = record.compute_variants[key];
            if (!variant)
            {
                variant = make_compute_pipeline(record, layouts);
            }
            out.compute = variant;
            out.valid = static_cast<bool>(variant);
        }
        else
        {
            wgpu::RenderPipeline& variant = record.render_variants[key];
            if (!variant)
            {
                variant = make_render_pipeline(
                    record, layouts, formats != nullptr ? *formats : attachment_formats{}, vertex_strides);
            }
            out.render = variant;
            out.valid = static_cast<bool>(variant);
        }
        return out;
    }
} // namespace rendering_engine::gpu::backend::webgpu
