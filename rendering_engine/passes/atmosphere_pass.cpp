// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/atmosphere_pass.hpp>

#include <algorithm>
#include <cstddef>
#include <vector>

#include <core/math/half.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/lighting/atmosphere.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // A sampled, clamped, linearly filtered rgba16f texture of the given
    // size, for a table read between its texels.
    gpu::texture create_table(gpu::device& device, uint32_t width, uint32_t height, gpu::texture_usage usage)
    {
        gpu::texture_descriptor descriptor{};
        descriptor.format = gpu::texture_format::rgba16_float;
        descriptor.width = width;
        descriptor.height = height;
        descriptor.usage = usage;
        descriptor.min_filter = gpu::filter_mode::linear;
        descriptor.mag_filter = gpu::filter_mode::linear;
        descriptor.address_u = gpu::address_mode::clamp_edge;
        descriptor.address_v = gpu::address_mode::clamp_edge;
        descriptor.address_w = gpu::address_mode::clamp_edge;
        return device.create_texture(descriptor);
    }

    // Uploads an RGBA float table as the rgba16f texels @p texture stores.
    void upload_table(gpu::device& device, gpu::texture texture, std::span<const float> texels)
    {
        std::vector<uint16_t> halves(texels.size());
        std::transform(texels.begin(), texels.end(), halves.begin(), core::math::float_to_half);
        device.write_texture(texture, halves.data(), halves.size() * sizeof(uint16_t));
    }
} // namespace

namespace rendering_engine
{
    atmosphere_pass::atmosphere_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;

        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_fragment_shader =
            gpu::create_library_shader_module(gpu, "passes/atmosphere_sky_view.hlsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        m_transmittance = create_table(gpu,
                                       atmosphere_model::transmittance_width,
                                       atmosphere_model::transmittance_height,
                                       gpu::texture_usage_default);
        m_multiple_scattering = create_table(gpu,
                                             atmosphere_model::multiple_scattering_size,
                                             atmosphere_model::multiple_scattering_size,
                                             gpu::texture_usage_default);
        m_sky_view = create_table(gpu,
                                  atmosphere_model::sky_view_width,
                                  atmosphere_model::sky_view_height,
                                  gpu::texture_usage_sampled | gpu::texture_usage_render_attachment);
        gpu.set_debug_name(m_transmittance, "atmosphere transmittance");
        gpu.set_debug_name(m_multiple_scattering, "atmosphere multiple scattering");
        gpu.set_debug_name(m_sky_view, "atmosphere sky view");

        gpu::render_target_descriptor target{};
        gpu::attachment_desc color{};
        color.format = gpu::texture_format::rgba16_float;
        color.texture = m_sky_view;
        target.color.push_back(color);
        target.width = atmosphere_model::sky_view_width;
        target.height = atmosphere_model::sky_view_height;
        m_sky_view_target = gpu.create_render_target(target);

        gpu::bind_group_layout_descriptor layout{};
        gpu::bind_group_layout_entry block_entry{0, gpu::binding_kind::uniform_buffer};
        block_entry.has_dynamic_offset = true;
        layout.entries.push_back(block_entry);
        layout.entries.push_back({1, gpu::binding_kind::texture});
        layout.entries.push_back({2, gpu::binding_kind::texture});
        m_layout = gpu.create_bind_group_layout(layout);

        gpu::bind_group_descriptor group{};
        group.layout = m_layout;
        gpu::binding_value block_slot{};
        block_slot.binding = 0;
        block_slot.kind = gpu::binding_kind::uniform_buffer;
        block_slot.buffer_value = gpu.upload_buffer();
        block_slot.size = atmosphere_block_floats * sizeof(float);
        group.entries.push_back(block_slot);
        gpu::binding_value transmittance_slot{};
        transmittance_slot.binding = 1;
        transmittance_slot.kind = gpu::binding_kind::texture;
        transmittance_slot.texture_value = m_transmittance;
        group.entries.push_back(transmittance_slot);
        gpu::binding_value multiple_slot{};
        multiple_slot.binding = 2;
        multiple_slot.kind = gpu::binding_kind::texture;
        multiple_slot.texture_value = m_multiple_scattering;
        group.entries.push_back(multiple_slot);
        m_bind_group = gpu.create_bind_group(group);

        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

        gpu::depth_state depth{};
        depth.test_enabled = false;
        depth.write_enabled = false;

        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        gpu::pipeline_descriptor pipeline{};
        pipeline.vertex_shader = m_vertex_shader;
        pipeline.fragment_shader = m_fragment_shader;
        pipeline.vertex_buffers.push_back(vertex_layout);
        pipeline.depth = depth;
        pipeline.rasterizer = rasterizer;
        pipeline.bind_group_layouts.push_back(m_layout);
        pipeline.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float)};
        m_pipeline = gpu.create_pipeline(pipeline);
    }

    atmosphere_pass::~atmosphere_pass()
    {
        auto& gpu = *m_device;
        const auto release = [&gpu](auto& handle)
        {
            if (handle.valid())
            {
                gpu.destroy(handle);
                handle = {};
            }
        };
        release(m_pipeline);
        release(m_bind_group);
        release(m_layout);
        release(m_sky_view_target);
        release(m_sky_view);
        release(m_multiple_scattering);
        release(m_transmittance);
        release(m_vertex_buffer);
        release(m_fragment_shader);
        release(m_vertex_shader);
    }

    void atmosphere_pass::prepare(const frame_context& ctx)
    {
        const atmosphere_view& view = ctx.atmosphere;
        m_draws = view.model != nullptr && ctx.active_camera != nullptr;
        if (!m_draws)
        {
            return;
        }

        auto& gpu = *m_device;
        if (view.revision != m_revision)
        {
            upload_table(gpu, m_transmittance, view.model->transmittance_texels());
            upload_table(gpu, m_multiple_scattering, view.model->multiple_scattering_texels());
            m_revision = view.revision;
        }

        const auto block = pack_atmosphere_block(view.model->settings(), view.view_radius, view.sun);
        m_block_offset = gpu::upload(gpu, block.data(), block.size() * sizeof(float)).dynamic_offset();

        atmosphere_data data{};
        data.transmittance = m_transmittance;
        data.multiple_scattering = m_multiple_scattering;
        data.sky_view = m_sky_view;
        ctx.resources->publish(frame_resources::atmosphere, data);
    }

    void atmosphere_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draws)
        {
            return;
        }

        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_sky_view_target;
        // Every texel is drawn, so what the table held is not loaded.
        descriptor.color[0].load = gpu::load_op::dont_care;

        auto pass_encoder = encoder.begin_render_pass(descriptor);
        pass_encoder->set_pipeline(m_pipeline);
        pass_encoder->set_bind_group(0, m_bind_group, {&m_block_offset, 1});
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }
} // namespace rendering_engine
