// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/scene_color_copy.hpp>

#include <algorithm>
#include <initializer_list>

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

    // The kernels' workgroup side (numthreads(8, 8, 1)).
    constexpr uint32_t workgroup_side = 8;

    constexpr gpu::texture_format copy_format = gpu::texture_format::rgba16_float;

    uint32_t groups(uint32_t texels)
    {
        return (texels + workgroup_side - 1) / workgroup_side;
    }

    gpu::bind_group_layout_entry compute_entry(uint32_t binding,
                                               gpu::binding_kind kind,
                                               gpu::storage_access access = gpu::storage_access::write_only)
    {
        gpu::bind_group_layout_entry entry{binding, kind};
        entry.stages = gpu::shader_stages_compute;
        if (kind == gpu::binding_kind::storage_texture)
        {
            entry.storage_format = copy_format;
            entry.storage_access_mode = access;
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
    scene_color_copy::scene_color_copy(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;
        if (!plan_render_features(gpu).runs(render_feature::scene_color_copy))
        {
            return;
        }
        m_copy_pipeline = make_pipeline(
            gpu,
            m_copy_shader,
            m_copy_layout,
            "passes/scene_color_copy.hlsl",
            {compute_entry(gpu::shader_bindings::scene_color_copy_source, gpu::binding_kind::texture),
             compute_entry(gpu::shader_bindings::scene_color_copy_target, gpu::binding_kind::storage_texture),
             compute_entry(gpu::shader_bindings::scene_color_copy_depth, gpu::binding_kind::texture)});
        m_downsample_pipeline = make_pipeline(
            gpu,
            m_downsample_shader,
            m_downsample_layout,
            "passes/scene_color_downsample.hlsl",
            {compute_entry(gpu::shader_bindings::scene_color_copy_previous,
                           gpu::binding_kind::storage_texture,
                           gpu::storage_access::read_only),
             compute_entry(gpu::shader_bindings::scene_color_copy_target, gpu::binding_kind::storage_texture)});
    }

    scene_color_copy::~scene_color_copy()
    {
        auto& gpu = *m_device;
        release_targets();
        for (gpu::pipeline pipeline : {m_copy_pipeline, m_downsample_pipeline})
        {
            if (pipeline.valid())
            {
                gpu.destroy(pipeline);
            }
        }
        for (gpu::bind_group_layout layout : {m_copy_layout, m_downsample_layout})
        {
            if (layout.valid())
            {
                gpu.destroy(layout);
            }
        }
        for (gpu::shader_module shader : {m_copy_shader, m_downsample_shader})
        {
            if (shader.valid())
            {
                gpu.destroy(shader);
            }
        }
    }

    bool scene_color_copy::supported() const noexcept
    {
        return m_copy_pipeline.valid() && m_downsample_pipeline.valid();
    }

    void scene_color_copy::release_copy_group()
    {
        if (m_copy_group.valid())
        {
            m_device->destroy(m_copy_group);
            m_copy_group = {};
        }
        m_source = {};
        m_depth_source = {};
    }

    void scene_color_copy::release_targets()
    {
        auto& gpu = *m_device;
        release_copy_group();
        for (gpu::bind_group group : m_downsample_groups)
        {
            if (group.valid())
            {
                gpu.destroy(group);
            }
        }
        m_downsample_groups.clear();
        if (m_texture.valid())
        {
            gpu.destroy(m_texture);
            m_texture = {};
        }
        m_width = 0;
        m_height = 0;
        m_levels = 0;
    }

    bool scene_color_copy::resize(uint32_t width, uint32_t height)
    {
        if (m_texture.valid() && width == m_width && height == m_height)
        {
            return true;
        }
        release_targets();
        const uint32_t levels = scene_color_copy_levels(width, height);
        if (!supported() || levels == 0)
        {
            return false;
        }

        auto& gpu = *m_device;
        gpu::texture_descriptor descriptor{};
        descriptor.format = copy_format;
        descriptor.width = width;
        descriptor.height = height;
        descriptor.mip_level_count = levels;
        descriptor.min_filter = gpu::filter_mode::linear;
        descriptor.mag_filter = gpu::filter_mode::linear;
        descriptor.mipmap_filter = gpu::mipmap_mode::linear;
        descriptor.address_u = gpu::address_mode::clamp_edge;
        descriptor.address_v = gpu::address_mode::clamp_edge;
        descriptor.address_w = gpu::address_mode::clamp_edge;
        descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
        m_texture = gpu.create_texture(descriptor);
        if (!m_texture.valid())
        {
            LOG_ERR("scene colour copy: could not create the copy of a %ux%u view", width, height);
            return false;
        }
        gpu.set_debug_name(m_texture, "scene colour copy");

        for (uint32_t level = 1; level < levels; ++level)
        {
            gpu::bind_group_descriptor downsample{};
            downsample.layout = m_downsample_layout;
            downsample.entries.push_back(
                level_slot(gpu::shader_bindings::scene_color_copy_previous, m_texture, level - 1));
            downsample.entries.push_back(level_slot(gpu::shader_bindings::scene_color_copy_target, m_texture, level));
            m_downsample_groups.push_back(gpu.create_bind_group(downsample));
        }
        m_width = width;
        m_height = height;
        m_levels = levels;
        return true;
    }

    bool scene_color_copy::record(gpu::command_encoder& encoder, gpu::texture scene_color, gpu::texture scene_depth)
    {
        if (!m_texture.valid() || !scene_color.valid() || !scene_depth.valid())
        {
            return false;
        }
        if (!m_copy_group.valid() || scene_color != m_source || scene_depth != m_depth_source)
        {
            release_copy_group();
            gpu::bind_group_descriptor copy{};
            copy.layout = m_copy_layout;
            gpu::binding_value source{};
            source.binding = gpu::shader_bindings::scene_color_copy_source;
            source.kind = gpu::binding_kind::texture;
            source.texture_value = scene_color;
            copy.entries.push_back(source);
            copy.entries.push_back(level_slot(gpu::shader_bindings::scene_color_copy_target, m_texture, 0));
            gpu::binding_value depth{};
            depth.binding = gpu::shader_bindings::scene_color_copy_depth;
            depth.kind = gpu::binding_kind::texture;
            depth.texture_value = scene_depth;
            copy.entries.push_back(depth);
            m_copy_group = m_device->create_bind_group(copy);
            if (!m_copy_group.valid())
            {
                return false;
            }
            m_source = scene_color;
            m_depth_source = scene_depth;
        }

        // One compute pass per level: each reads what the one before it
        // wrote, which the backend orders at the pass boundary.
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(m_copy_pipeline);
            pass->set_bind_group(0, m_copy_group);
            pass->dispatch(groups(m_width), groups(m_height), 1);
            pass->end();
        }
        for (uint32_t level = 1; level < m_levels; ++level)
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(m_downsample_pipeline);
            pass->set_bind_group(0, m_downsample_groups[level - 1]);
            pass->dispatch(groups(std::max(m_width >> level, 1u)), groups(std::max(m_height >> level, 1u)), 1);
            pass->end();
        }
        return true;
    }
} // namespace rendering_engine
