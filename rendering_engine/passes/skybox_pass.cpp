// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/skybox_pass.hpp>

#include <algorithm>
#include <array>
#include <string>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/lighting/atmosphere.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/passes/projection_jitter.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/view_depth.hpp>

namespace
{
    // The sky is shaders/passes/skybox.hlsl drawn over the
    // shared fullscreen triangle, pinned to the far plane so the depth
    // test rejects it wherever scene geometry already wrote a nearer depth.

    // std140 size of the Skybox UBO: a single mat4.
    constexpr size_t sky_ubo_size = sizeof(core::math::mat4);

    // std140 size of the atmosphere's sky block: the atmosphere block, then
    // the inverse view-projection.
    constexpr size_t atmosphere_sky_ubo_size =
        rendering_engine::atmosphere_block_floats * sizeof(float) + sizeof(core::math::mat4);
} // namespace

namespace rendering_engine
{
    skybox_pass::skybox_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;

        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/skybox.hlsl", gpu::shader_stage::vertex);
        m_fragment_shader = gpu::create_library_shader_module(gpu, "passes/skybox.hlsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        // The sky block is a per-frame upload slice, bound by offset.
        gpu::bind_group_layout_descriptor input_layout{};
        gpu::bind_group_layout_entry sky_entry{0, gpu::binding_kind::uniform_buffer};
        sky_entry.has_dynamic_offset = true;
        input_layout.entries.push_back(sky_entry);
        input_layout.entries.push_back({1, gpu::binding_kind::texture});
        m_input_layout = gpu.create_bind_group_layout(input_layout);

        rebuild_bind_group();

        // Sky behind everything: its fragments lie on the far plane and are
        // tested against the loaded scene depth so that they pass where the
        // scene left it cleared, but never write depth. No
        // culling — the oversized triangle's winding is irrelevant.
        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

        gpu::depth_state depth{};
        depth.test_enabled = true;
        depth.write_enabled = false;
        depth.compare = view_depth_compare_equal;

        gpu::blend_state blend{};
        blend.enabled = false;

        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        gpu::pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.vertex_shader = m_vertex_shader;
        pipeline_descriptor.fragment_shader = m_fragment_shader;
        pipeline_descriptor.vertex_buffers.push_back(vertex_layout);
        pipeline_descriptor.depth = depth;
        pipeline_descriptor.blend = blend;
        pipeline_descriptor.rasterizer = rasterizer;
        pipeline_descriptor.bind_group_layouts.push_back(m_input_layout);

        m_pipeline = gpu.create_pipeline(pipeline_descriptor);

        // The atmosphere's sky: the same triangle and states, its own
        // shaders and group.
        m_atmosphere_vertex_shader =
            gpu::create_library_shader_module(gpu, "passes/atmosphere_sky.hlsl", gpu::shader_stage::vertex);
        m_atmosphere_fragment_shader =
            gpu::create_library_shader_module(gpu, "passes/atmosphere_sky.hlsl", gpu::shader_stage::fragment);
        gpu::bind_group_layout_descriptor atmosphere_layout{};
        gpu::bind_group_layout_entry atmosphere_entry{0, gpu::binding_kind::uniform_buffer};
        atmosphere_entry.has_dynamic_offset = true;
        atmosphere_layout.entries.push_back(atmosphere_entry);
        atmosphere_layout.entries.push_back({1, gpu::binding_kind::texture});
        atmosphere_layout.entries.push_back({2, gpu::binding_kind::texture});
        m_atmosphere_layout = gpu.create_bind_group_layout(atmosphere_layout);

        gpu::pipeline_descriptor atmosphere_pipeline = pipeline_descriptor;
        atmosphere_pipeline.vertex_shader = m_atmosphere_vertex_shader;
        atmosphere_pipeline.fragment_shader = m_atmosphere_fragment_shader;
        atmosphere_pipeline.bind_group_layouts = {m_atmosphere_layout};
        m_atmosphere_pipeline = gpu.create_pipeline(atmosphere_pipeline);
    }

    skybox_pass::~skybox_pass()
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
        release(m_atmosphere_pipeline);
        release(m_atmosphere_bind_group);
        release(m_atmosphere_layout);
        release(m_atmosphere_fragment_shader);
        release(m_atmosphere_vertex_shader);
        if (m_pipeline.valid())
        {
            gpu.destroy(m_pipeline);
            m_pipeline = {};
        }
        if (m_input_bind_group.valid())
        {
            gpu.destroy(m_input_bind_group);
            m_input_bind_group = {};
        }
        if (m_input_layout.valid())
        {
            gpu.destroy(m_input_layout);
            m_input_layout = {};
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
            m_vertex_buffer = {};
        }
        if (m_fragment_shader.valid())
        {
            gpu.destroy(m_fragment_shader);
            m_fragment_shader = {};
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
            m_vertex_shader = {};
        }
    }

    void skybox_pass::rebuild_bind_group()
    {
        auto& gpu = *m_device;
        if (m_input_bind_group.valid())
        {
            gpu.destroy(m_input_bind_group);
            m_input_bind_group = {};
        }

        gpu::bind_group_descriptor descriptor{};
        descriptor.layout = m_input_layout;

        gpu::binding_value sky_slot{};
        sky_slot.binding = 0;
        sky_slot.kind = gpu::binding_kind::uniform_buffer;
        sky_slot.buffer_value = gpu.upload_buffer();
        sky_slot.size = sky_ubo_size;
        descriptor.entries.push_back(sky_slot);

        gpu::binding_value cube_slot{};
        cube_slot.binding = 1;
        cube_slot.kind = gpu::binding_kind::texture;
        cube_slot.texture_value = m_cubemap;
        descriptor.entries.push_back(cube_slot);

        m_input_bind_group = gpu.create_bind_group(descriptor);
    }

    void skybox_pass::rebuild_atmosphere_bind_group(const atmosphere_data& data)
    {
        auto& gpu = *m_device;
        if (m_atmosphere_bind_group.valid())
        {
            gpu.destroy(m_atmosphere_bind_group);
            m_atmosphere_bind_group = {};
        }

        gpu::bind_group_descriptor descriptor{};
        descriptor.layout = m_atmosphere_layout;

        gpu::binding_value block_slot{};
        block_slot.binding = 0;
        block_slot.kind = gpu::binding_kind::uniform_buffer;
        block_slot.buffer_value = gpu.upload_buffer();
        block_slot.size = atmosphere_sky_ubo_size;
        descriptor.entries.push_back(block_slot);

        gpu::binding_value transmittance_slot{};
        transmittance_slot.binding = 1;
        transmittance_slot.kind = gpu::binding_kind::texture;
        transmittance_slot.texture_value = data.transmittance;
        descriptor.entries.push_back(transmittance_slot);

        gpu::binding_value sky_view_slot{};
        sky_view_slot.binding = 2;
        sky_view_slot.kind = gpu::binding_kind::texture;
        sky_view_slot.texture_value = data.sky_view;
        descriptor.entries.push_back(sky_view_slot);

        m_atmosphere_bind_group = gpu.create_bind_group(descriptor);
        m_atmosphere_tables = data;
    }

    void skybox_pass::prepare(const frame_context& ctx)
    {
        // Follow the world's environment: a new probe, or none, swaps the
        // cube map the input bind group samples.
        const environment_probe* environment = ctx.world != nullptr ? ctx.world->environment() : nullptr;
        const gpu::texture cubemap = environment != nullptr ? environment->skybox() : gpu::texture{};
        if (cubemap != m_cubemap)
        {
            m_cubemap = cubemap;
            rebuild_bind_group();
        }
        m_target = ctx.resources->get(frame_resources::scene_color).target;

        // The view's atmosphere, when the atmosphere pass drew its tables,
        // takes the cube's place.
        const atmosphere_data* atmosphere = ctx.resources->find(frame_resources::atmosphere);
        m_draws_atmosphere = atmosphere != nullptr && ctx.atmosphere.model != nullptr && ctx.active_camera != nullptr;
        if (m_draws_atmosphere && (atmosphere->transmittance != m_atmosphere_tables.transmittance ||
                                   atmosphere->sky_view != m_atmosphere_tables.sky_view))
        {
            rebuild_atmosphere_bind_group(*atmosphere);
        }

        // Dormant without a cube map or an atmosphere, and a no-camera
        // frame has no view ray to reconstruct — leave the scene colour
        // untouched.
        m_draws = (m_cubemap.valid() || m_draws_atmosphere) && ctx.active_camera != nullptr;
        if (!m_draws)
        {
            return;
        }

        auto& gpu = *m_device;

        // Strip the translation from the view matrix so the sky rotates
        // with the camera but never translates, then invert
        // projection * view so the vertex shader can unproject screen
        // corners into world-space ray directions. The projection carries
        // the frame's temporal-AA jitter, exactly as the scene pass
        // rasterised the depth this sky is tested against: the sky is then
        // sampled a sub-pixel apart each frame like the geometry, so the
        // TAA accumulation supersamples it too and silhouettes against it
        // line up. A zero jitter (TAA off) leaves the matrix untouched.
        core::math::mat4 view = ctx.active_camera->view;
        view.data()[12] = 0.0f;
        view.data()[13] = 0.0f;
        view.data()[14] = 0.0f;
        const core::math::mat4 projection = jitter_projection(ctx.active_camera->projection, ctx.jitter);
        const core::math::mat4 inv_view_proj = core::math::inverse(projection * view);
        if (m_draws_atmosphere)
        {
            const atmosphere_view& view = ctx.atmosphere;
            std::array<float, atmosphere_sky_ubo_size / sizeof(float)> block{};
            const auto atmosphere_block = pack_atmosphere_block(view.model->settings(), view.view_radius, view.sun);
            std::copy(atmosphere_block.begin(), atmosphere_block.end(), block.begin());
            std::copy(inv_view_proj.data(), inv_view_proj.data() + 16, block.begin() + atmosphere_block_floats);
            m_sky_offset = gpu::upload(gpu, block.data(), atmosphere_sky_ubo_size).dynamic_offset();
            return;
        }
        m_sky_offset = gpu::upload(gpu, inv_view_proj.data(), sky_ubo_size).dynamic_offset();
    }

    void skybox_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draws)
        {
            return;
        }

        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        // Load the scene pass's colour and depth: the sky composites behind
        // the geometry it already drew rather than wiping it.
        descriptor.color[0].load = gpu::load_op::load;
        descriptor.use_depth = true;
        descriptor.depth.load = gpu::load_op::load;

        auto pass_encoder = encoder.begin_render_pass(descriptor);
        if (m_draws_atmosphere)
        {
            pass_encoder->set_pipeline(m_atmosphere_pipeline);
            pass_encoder->set_bind_group(0, m_atmosphere_bind_group, {&m_sky_offset, 1});
        }
        else
        {
            pass_encoder->set_pipeline(m_pipeline);
            pass_encoder->set_bind_group(0, m_input_bind_group, {&m_sky_offset, 1});
        }
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }
} // namespace rendering_engine
