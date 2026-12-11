// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/copy_frame_generator.hpp>

#include <stdexcept>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>

namespace rendering_engine
{
    copy_frame_generator::copy_frame_generator(gpu::device& device) : frame_generator(device)
    {
        m_shader = gpu::create_library_shader_module(device, "passes/copy_image.hlsl", gpu::shader_stage::compute);
        gpu::bind_group_layout_descriptor layout{};
        gpu::bind_group_layout_entry source{0, gpu::binding_kind::texture};
        source.stages = gpu::shader_stages_compute;
        gpu::bind_group_layout_entry destination{1, gpu::binding_kind::storage_texture};
        destination.stages = gpu::shader_stages_compute;
        destination.storage_format = gpu::texture_format::rgba16_float;
        destination.storage_access_mode = gpu::storage_access::write_only;
        layout.entries = {source, destination};
        m_layout = device.create_bind_group_layout(layout);
        gpu::compute_pipeline_descriptor descriptor{};
        descriptor.compute_shader = m_shader;
        descriptor.bind_group_layouts.push_back(m_layout);
        m_pipeline = device.create_compute_pipeline(descriptor);
        if (!m_shader.valid() || !m_layout.valid() || !m_pipeline.valid())
        {
            release();
            throw std::runtime_error("copy frame generator: no pipeline for passes/copy_image.hlsl");
        }
        device.set_debug_name(m_pipeline, "passes/copy_image.hlsl");
    }

    copy_frame_generator::~copy_frame_generator()
    {
        release();
    }

    void copy_frame_generator::release()
    {
        auto& gpu = device();
        if (m_group.valid())
        {
            gpu.destroy(m_group);
            m_group = {};
        }
        if (m_pipeline.valid())
        {
            gpu.destroy(m_pipeline);
            m_pipeline = {};
        }
        if (m_layout.valid())
        {
            gpu.destroy(m_layout);
            m_layout = {};
        }
        if (m_shader.valid())
        {
            gpu.destroy(m_shader);
            m_shader = {};
        }
    }

    std::string copy_frame_generator::device_problem(const gpu::device& device) const
    {
        if (!device.features().compute)
        {
            return "the device has no compute shaders";
        }
        if ((device.format_support(gpu::texture_format::rgba16_float) & gpu::texture_usage_storage) == 0)
        {
            return "the device cannot write rgba16_float storage images";
        }
        return {};
    }

    bool copy_frame_generator::prepare_generation(const frame_generator_frame& frame)
    {
        const gpu::texture output = this->output().texture;
        if (frame.color != m_bound_color || output != m_bound_output || !m_group.valid())
        {
            auto& gpu = device();
            if (m_group.valid())
            {
                gpu.destroy(m_group);
                m_group = {};
            }
            gpu::binding_value source{};
            source.binding = 0;
            source.kind = gpu::binding_kind::texture;
            source.texture_value = frame.color;
            gpu::binding_value destination{};
            destination.binding = 1;
            destination.kind = gpu::binding_kind::storage_texture;
            destination.texture_value = output;
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_layout;
            descriptor.entries = {source, destination};
            m_group = gpu.create_bind_group(descriptor);
            m_bound_color = frame.color;
            m_bound_output = output;
        }
        m_width = frame.width;
        m_height = frame.height;
        // Like a generator that interpolates, it has nothing to show on a
        // frame with no frame before it.
        return m_group.valid() && !frame.reset;
    }

    void copy_frame_generator::record_generation(gpu::command_encoder& encoder,
                                                 const frame_generator_frame& /*frame*/,
                                                 bool generates)
    {
        if (!generates)
        {
            return;
        }
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_pipeline);
        pass->set_bind_group(0, m_group);
        pass->dispatch((m_width + 7) / 8, (m_height + 7) / 8, 1);
        pass->end();
    }
} // namespace rendering_engine
