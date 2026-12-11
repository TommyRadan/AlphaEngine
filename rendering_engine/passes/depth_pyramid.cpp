// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/depth_pyramid.hpp>

#include <algorithm>

#include <core/log.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/render_feature_plan.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // The kernels' workgroup size, a side (local_size_x / _y).
    constexpr uint32_t workgroup_side = 8;

    uint32_t groups(uint32_t texels)
    {
        return (texels + workgroup_side - 1) / workgroup_side;
    }

    gpu::bind_group_layout_entry compute_entry(uint32_t binding, gpu::binding_kind kind)
    {
        gpu::bind_group_layout_entry entry{binding, kind};
        entry.stages = gpu::shader_stages_compute;
        if (kind == gpu::binding_kind::storage_texture)
        {
            entry.storage_format = gpu::texture_format::r32_float;
        }
        return entry;
    }

    gpu::binding_value level_slot(uint32_t binding, gpu::texture texture, uint32_t level)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::storage_texture;
        value.texture_value = texture;
        value.storage_level = level;
        return value;
    }

    gpu::pipeline make_pipeline(gpu::device& device,
                                gpu::shader_module& shader,
                                gpu::bind_group_layout& layout,
                                const char* path,
                                std::initializer_list<gpu::bind_group_layout_entry> entries)
    {
        gpu::shader_module_descriptor shader_descriptor{};
        shader_descriptor.stage = gpu::shader_stage::compute;
        shader_descriptor.code =
            gpu::compile_library_shader(path, gpu::shader_stage::compute, {}, device.shader_code_target());
        shader = device.create_shader_module(shader_descriptor);

        gpu::bind_group_layout_descriptor layout_descriptor{};
        layout_descriptor.entries.assign(entries.begin(), entries.end());
        layout = device.create_bind_group_layout(layout_descriptor);

        gpu::compute_pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.compute_shader = shader;
        pipeline_descriptor.bind_group_layouts.push_back(layout);
        return device.create_compute_pipeline(pipeline_descriptor);
    }
} // namespace

namespace rendering_engine
{
    depth_pyramid::depth_pyramid(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;
        if (!plan_render_features(gpu).runs(render_feature::screen_space_effects))
        {
            return;
        }
        auto read_level =
            compute_entry(gpu::shader_bindings::depth_pyramid_previous, gpu::binding_kind::storage_texture);
        read_level.storage_access_mode = gpu::storage_access::read_only;
        auto write_level =
            compute_entry(gpu::shader_bindings::depth_pyramid_target, gpu::binding_kind::storage_texture);
        write_level.storage_access_mode = gpu::storage_access::write_only;
        m_copy_pipeline = make_pipeline(
            gpu,
            m_copy_shader,
            m_copy_layout,
            "passes/depth_pyramid_copy.hlsl",
            {compute_entry(gpu::shader_bindings::depth_pyramid_source, gpu::binding_kind::texture), write_level});
        m_reduce_pipeline = make_pipeline(
            gpu, m_reduce_shader, m_reduce_layout, "passes/depth_pyramid_reduce.hlsl", {read_level, write_level});
    }

    depth_pyramid::~depth_pyramid()
    {
        auto& gpu = *m_device;
        release_targets();
        for (gpu::pipeline pipeline : {m_copy_pipeline, m_reduce_pipeline})
        {
            if (pipeline.valid())
            {
                gpu.destroy(pipeline);
            }
        }
        for (gpu::bind_group_layout layout : {m_copy_layout, m_reduce_layout})
        {
            if (layout.valid())
            {
                gpu.destroy(layout);
            }
        }
        for (gpu::shader_module shader : {m_copy_shader, m_reduce_shader})
        {
            if (shader.valid())
            {
                gpu.destroy(shader);
            }
        }
    }

    void depth_pyramid::release_targets()
    {
        auto& gpu = *m_device;
        if (m_copy_group.valid())
        {
            gpu.destroy(m_copy_group);
            m_copy_group = {};
        }
        for (gpu::bind_group group : m_reduce_groups)
        {
            if (group.valid())
            {
                gpu.destroy(group);
            }
        }
        m_reduce_groups.clear();
        if (m_texture.valid())
        {
            gpu.destroy(m_texture);
            m_texture = {};
        }
        m_levels = 0;
    }

    bool depth_pyramid::rebuild(gpu::texture depth, uint32_t width, uint32_t height)
    {
        auto& gpu = *m_device;
        release_targets();
        m_source = depth;
        m_width = width;
        m_height = height;

        uint32_t levels = 1;
        for (uint32_t side = std::max(width, height); side > 1; side >>= 1)
        {
            ++levels;
        }

        gpu::texture_descriptor descriptor{};
        descriptor.format = gpu::texture_format::r32_float;
        descriptor.width = width;
        descriptor.height = height;
        descriptor.mip_level_count = levels;
        descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
        m_texture = gpu.create_texture(descriptor);
        if (!m_texture.valid())
        {
            LOG_ERR("depth pyramid: could not create a %ux%u pyramid", width, height);
            return false;
        }
        gpu.set_debug_name(m_texture, "depth pyramid");

        gpu::bind_group_descriptor copy{};
        copy.layout = m_copy_layout;
        gpu::binding_value source{};
        source.binding = gpu::shader_bindings::depth_pyramid_source;
        source.kind = gpu::binding_kind::texture;
        source.texture_value = depth;
        copy.entries.push_back(source);
        copy.entries.push_back(level_slot(gpu::shader_bindings::depth_pyramid_target, m_texture, 0));
        m_copy_group = gpu.create_bind_group(copy);

        for (uint32_t level = 1; level < levels; ++level)
        {
            gpu::bind_group_descriptor reduce{};
            reduce.layout = m_reduce_layout;
            reduce.entries.push_back(level_slot(gpu::shader_bindings::depth_pyramid_previous, m_texture, level - 1));
            reduce.entries.push_back(level_slot(gpu::shader_bindings::depth_pyramid_target, m_texture, level));
            m_reduce_groups.push_back(gpu.create_bind_group(reduce));
        }
        m_levels = levels;
        return m_copy_group.valid();
    }

    bool depth_pyramid::build(gpu::command_encoder& encoder, gpu::texture depth, uint32_t width, uint32_t height)
    {
        if (!m_copy_pipeline.valid() || !m_reduce_pipeline.valid() || !depth.valid() || width == 0 || height == 0)
        {
            return false;
        }
        if (depth != m_source || width != m_width || height != m_height || !m_texture.valid())
        {
            if (!rebuild(depth, width, height))
            {
                return false;
            }
        }

        // One compute pass per level: each reads what the one before it
        // wrote, which the backend orders at the pass boundary.
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(m_copy_pipeline);
            pass->set_bind_group(0, m_copy_group);
            pass->dispatch(groups(width), groups(height), 1);
            pass->end();
        }
        for (uint32_t level = 1; level < m_levels; ++level)
        {
            const uint32_t level_width = std::max(width >> level, 1u);
            const uint32_t level_height = std::max(height >> level, 1u);
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(m_reduce_pipeline);
            pass->set_bind_group(0, m_reduce_groups[level - 1]);
            pass->dispatch(groups(level_width), groups(level_height), 1);
            pass->end();
        }
        return true;
    }
} // namespace rendering_engine
