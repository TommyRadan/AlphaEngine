// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/aerial_perspective_pass.hpp>

#include <algorithm>

#include <core/log.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/render_feature_plan.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // The columns a workgroup of the shader marches each way.
    constexpr uint32_t group_size = 8;

    gpu::bind_group_layout_entry compute_entry(uint32_t binding, gpu::binding_kind kind)
    {
        gpu::bind_group_layout_entry entry{binding, kind};
        entry.stages = gpu::shader_stages_compute;
        entry.has_dynamic_offset = kind == gpu::binding_kind::uniform_buffer;
        if (kind == gpu::binding_kind::storage_texture)
        {
            entry.storage_format = gpu::texture_format::rgba16_float;
            entry.storage_access_mode = gpu::storage_access::write_only;
            entry.dimension = gpu::texture_dimension::d3;
        }
        return entry;
    }

    gpu::binding_value texture_slot(uint32_t binding, gpu::binding_kind kind, gpu::texture texture)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = kind;
        value.texture_value = texture;
        return value;
    }
} // namespace

std::array<float, rendering_engine::aerial_perspective_block_floats> rendering_engine::pack_aerial_perspective_block(
    const atmosphere_view& view, const aerial_perspective_rays& rays, const aerial_perspective_range& range) noexcept
{
    std::array<float, aerial_perspective_block_floats> block{};
    const auto atmosphere = pack_atmosphere_block(view.model->settings(), view.view_radius, view.sun);
    auto out = std::copy(atmosphere.begin(), atmosphere.end(), block.begin());
    for (const core::math::vec4& row :
         {rays.center, rays.right, rays.up, core::math::vec4{range.reach, range.end, 0.0f, 0.0f}})
    {
        *out++ = row.x;
        *out++ = row.y;
        *out++ = row.z;
        *out++ = row.w;
    }
    return block;
}

namespace rendering_engine
{
    aerial_perspective_pass::aerial_perspective_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;
        if (!plan_render_features(gpu).runs(render_feature::aerial_perspective))
        {
            return;
        }

        gpu::texture_descriptor volume{};
        volume.dimension = gpu::texture_dimension::d3;
        volume.format = gpu::texture_format::rgba16_float;
        volume.width = aerial_perspective_size;
        volume.height = aerial_perspective_size;
        volume.depth = aerial_perspective_slices * 2;
        volume.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
        volume.min_filter = gpu::filter_mode::linear;
        volume.mag_filter = gpu::filter_mode::linear;
        volume.address_u = gpu::address_mode::clamp_edge;
        volume.address_v = gpu::address_mode::clamp_edge;
        volume.address_w = gpu::address_mode::clamp_edge;
        m_volume = gpu.create_texture(volume);
        gpu.set_debug_name(m_volume, "aerial perspective");

        gpu::shader_module_descriptor shader{};
        shader.stage = gpu::shader_stage::compute;
        shader.code = gpu::compile_library_shader(
            "passes/aerial_perspective.hlsl", gpu::shader_stage::compute, {}, gpu.shader_code_target());
        m_shader = gpu.create_shader_module(shader);

        gpu::bind_group_layout_descriptor layout{};
        layout.entries = {compute_entry(0, gpu::binding_kind::uniform_buffer),
                          compute_entry(1, gpu::binding_kind::texture),
                          compute_entry(2, gpu::binding_kind::texture),
                          compute_entry(3, gpu::binding_kind::storage_texture)};
        m_layout = gpu.create_bind_group_layout(layout);

        gpu::compute_pipeline_descriptor pipeline{};
        pipeline.compute_shader = m_shader;
        pipeline.bind_group_layouts.push_back(m_layout);
        m_pipeline = gpu.create_compute_pipeline(pipeline);
        m_supported = m_volume.valid() && m_pipeline.valid();
        if (!m_supported)
        {
            LOG_ERR("aerial perspective: the pipeline could not be made; the surfaces are drawn without the "
                    "atmosphere's air");
        }
    }

    aerial_perspective_pass::~aerial_perspective_pass()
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
        release(m_group);
        release(m_pipeline);
        release(m_layout);
        release(m_shader);
        release(m_volume);
    }

    bool aerial_perspective_pass::bind(gpu::texture transmittance, gpu::texture multiple_scattering)
    {
        if (m_group.valid() && transmittance == m_bound_transmittance &&
            multiple_scattering == m_bound_multiple_scattering)
        {
            return true;
        }
        auto& gpu = *m_device;
        if (m_group.valid())
        {
            gpu.destroy(m_group);
        }
        gpu::bind_group_descriptor group{};
        group.layout = m_layout;
        gpu::binding_value block{};
        block.binding = 0;
        block.kind = gpu::binding_kind::uniform_buffer;
        block.buffer_value = gpu.upload_buffer();
        block.size = aerial_perspective_block_floats * sizeof(float);
        group.entries = {block,
                         texture_slot(1, gpu::binding_kind::texture, transmittance),
                         texture_slot(2, gpu::binding_kind::texture, multiple_scattering),
                         texture_slot(3, gpu::binding_kind::storage_texture, m_volume)};
        m_group = gpu.create_bind_group(group);
        m_bound_transmittance = transmittance;
        m_bound_multiple_scattering = multiple_scattering;
        return m_group.valid();
    }

    void aerial_perspective_pass::prepare(const frame_context& ctx)
    {
        m_marches = false;
        const atmosphere_view& view = ctx.atmosphere;
        if (!m_supported || view.model == nullptr || !view.model->settings().aerial_perspective ||
            ctx.active_camera == nullptr)
        {
            return;
        }
        const atmosphere_data* tables = ctx.resources->find(frame_resources::atmosphere);
        if (tables == nullptr || !bind(tables->transmittance, tables->multiple_scattering))
        {
            return;
        }
        m_marches = true;

        const core::math::mat4& projection = ctx.active_camera->projection;
        const aerial_perspective_range range = aerial_perspective_range_of(view.model->settings(), view.view_radius);
        const auto block = pack_aerial_perspective_block(
            view, make_aerial_perspective_rays(ctx.active_camera->view, projection), range);
        m_block_offset = gpu::upload(*m_device, block.data(), block.size() * sizeof(float)).dynamic_offset();

        aerial_perspective_data data{};
        data.volume = m_volume;
        // An orthographic projection's w row is constant.
        const float orthographic = projection.data()[11] == 0.0f ? 1.0f : 0.0f;
        data.params = core::math::vec4{range.reach, range.end, orthographic, 0.0f};
        data.estimate = make_aerial_perspective_estimate(*view.model, view.view_radius, view.sun);
        ctx.resources->publish(frame_resources::aerial_perspective, data);
    }

    void aerial_perspective_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_marches)
        {
            return;
        }
        constexpr uint32_t groups = aerial_perspective_size / group_size;
        static_assert(aerial_perspective_size % group_size == 0);
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_pipeline);
        pass->set_bind_group(0, m_group, {&m_block_offset, 1});
        pass->dispatch(groups, groups, 1);
        pass->end();
    }
} // namespace rendering_engine
