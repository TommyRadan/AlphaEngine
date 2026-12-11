// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/ray_traced_shadow_pass.hpp>

#include <cstring>

#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/passes/projection_jitter.hpp>
#include <rendering_engine/render_feature_plan.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // The kernel's workgroup side (numthreads(8, 8, 1)).
    constexpr uint32_t workgroup_side = 8;

    constexpr std::size_t params_size = rendering_engine::ray_traced_shadow_param_floats * sizeof(float);

    // The visibility, the view depth and the light's index.
    constexpr gpu::texture_format shadow_format = gpu::texture_format::rgba16_float;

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
            entry.storage_format = shadow_format;
            entry.storage_access_mode = gpu::storage_access::write_only;
        }
        if (kind == gpu::binding_kind::uniform_buffer)
        {
            entry.has_dynamic_offset = true;
        }
        if (kind == gpu::binding_kind::texture)
        {
            // The depth is read texel by texel, through no sampler.
            entry.own_sampler = false;
        }
        return entry;
    }
} // namespace

namespace rendering_engine
{
    std::array<float, ray_traced_shadow_param_floats>
    pack_ray_traced_shadow_params(const core::math::mat4& inverse_projection,
                                  const core::math::mat4& view_to_world,
                                  const core::math::vec3& light_direction,
                                  int light_index)
    {
        std::array<float, ray_traced_shadow_param_floats> params{};
        std::memcpy(params.data(), inverse_projection.data(), sizeof(core::math::mat4));
        std::memcpy(params.data() + 16, view_to_world.data(), sizeof(core::math::mat4));
        const core::math::vec3 toward = core::math::normalize(-light_direction);
        params[32] = toward.x;
        params[33] = toward.y;
        params[34] = toward.z;
        params[35] = static_cast<float>(light_index);
        params[36] = ray_traced_shadow_normal_offset;
        params[37] = ray_traced_shadow_min_offset;
        params[38] = ray_traced_shadow_ray_length;
        params[39] = 0.0f;
        return params;
    }

    // What the pass keeps for one view: its result and the group over it,
    // the scene depth and the structure the group was built with.
    struct ray_traced_shadow_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            release();
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        void release()
        {
            if (group.valid())
            {
                device->destroy(group);
                group = {};
            }
            if (output.valid())
            {
                device->destroy(output);
                output = {};
            }
            bound_depth = {};
            bound_scene = {};
            width = 0;
            height = 0;
        }

        bool build(const ray_traced_shadow_pass& owner,
                   gpu::texture depth,
                   gpu::acceleration_structure scene,
                   uint32_t view_width,
                   uint32_t view_height)
        {
            release();
            gpu::texture_descriptor descriptor{};
            descriptor.format = shadow_format;
            descriptor.width = view_width;
            descriptor.height = view_height;
            descriptor.min_filter = gpu::filter_mode::nearest;
            descriptor.mag_filter = gpu::filter_mode::nearest;
            descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
            output = device->create_texture(descriptor);
            if (!output.valid())
            {
                LOG_ERR("ray-traced shadows: could not create the target of a %ux%u view", view_width, view_height);
                return false;
            }
            device->set_debug_name(output, "ray-traced shadows");

            gpu::bind_group_descriptor group_descriptor{};
            group_descriptor.layout = owner.m_layout;
            gpu::binding_value params{};
            params.binding = 0;
            params.kind = gpu::binding_kind::uniform_buffer;
            params.buffer_value = device->upload_buffer();
            params.size = params_size;
            group_descriptor.entries.push_back(params);
            gpu::binding_value depth_slot{};
            depth_slot.binding = 1;
            depth_slot.kind = gpu::binding_kind::texture;
            depth_slot.texture_value = depth;
            group_descriptor.entries.push_back(depth_slot);
            gpu::binding_value scene_slot{};
            scene_slot.binding = 2;
            scene_slot.kind = gpu::binding_kind::acceleration_structure;
            scene_slot.acceleration_structure_value = scene;
            group_descriptor.entries.push_back(scene_slot);
            gpu::binding_value output_slot{};
            output_slot.binding = 3;
            output_slot.kind = gpu::binding_kind::storage_texture;
            output_slot.texture_value = output;
            group_descriptor.entries.push_back(output_slot);
            group = device->create_bind_group(group_descriptor);
            if (!group.valid())
            {
                release();
                return false;
            }
            bound_depth = depth;
            bound_scene = scene;
            width = view_width;
            height = view_height;
            return true;
        }

        gpu::device* device;
        gpu::texture output{};
        gpu::bind_group group{};
        gpu::texture bound_depth{};
        gpu::acceleration_structure bound_scene{};
        uint32_t width{0};
        uint32_t height{0};
    };

    ray_traced_shadow_pass::ray_traced_shadow_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;
        if (!plan_render_features(gpu).runs(render_feature::ray_traced_shadows))
        {
            LOG_INF("ray-traced shadows: the device has no ray queries; the pass never runs");
            return;
        }
        gpu::shader_module_descriptor shader_descriptor{};
        shader_descriptor.stage = gpu::shader_stage::compute;
        shader_descriptor.code = gpu::compile_library_shader(
            "passes/ray_traced_shadows.hlsl", gpu::shader_stage::compute, {}, gpu.shader_code_target());
        m_shader = gpu.create_shader_module(shader_descriptor);

        gpu::bind_group_layout_descriptor layout_descriptor{};
        layout_descriptor.entries = {compute_entry(0, gpu::binding_kind::uniform_buffer),
                                     compute_entry(1, gpu::binding_kind::texture),
                                     compute_entry(2, gpu::binding_kind::acceleration_structure),
                                     compute_entry(3, gpu::binding_kind::storage_texture)};
        m_layout = gpu.create_bind_group_layout(layout_descriptor);

        gpu::compute_pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.compute_shader = m_shader;
        pipeline_descriptor.bind_group_layouts.push_back(m_layout);
        m_pipeline = gpu.create_compute_pipeline(pipeline_descriptor);
        m_supported = m_pipeline.valid();
    }

    ray_traced_shadow_pass::~ray_traced_shadow_pass()
    {
        auto& gpu = *m_device;
        if (m_pipeline.valid())
        {
            gpu.destroy(m_pipeline);
        }
        if (m_layout.valid())
        {
            gpu.destroy(m_layout);
        }
        if (m_shader.valid())
        {
            gpu.destroy(m_shader);
        }
    }

    void ray_traced_shadow_pass::prepare(const frame_context& ctx)
    {
        m_runs = false;
        const gpu::texture depth = ctx.resources->get(frame_resources::scene_depth);
        const gpu::acceleration_structure scene = ctx.resources->get(frame_resources::ray_tracing_scene);
        if (!m_supported || !scene.valid() || ctx.active_camera == nullptr || ctx.selected_lights == nullptr ||
            ctx.resources->find(frame_resources::depth_prepass) == nullptr || !depth.valid() ||
            ctx.viewport_width == 0 || ctx.viewport_height == 0)
        {
            return;
        }
        const view_lights& lights = *ctx.selected_lights;
        const int32_t caster = lights.directional_shadow_caster;
        if (caster < 0 || static_cast<size_t>(caster) >= lights.directional.size() ||
            lights.directional[static_cast<size_t>(caster)] == nullptr)
        {
            return;
        }

        view_state& state = ctx.view_state<view_state>(this, *m_device);
        if ((depth != state.bound_depth || scene != state.bound_scene || state.width != ctx.viewport_width ||
             state.height != ctx.viewport_height || !state.group.valid()) &&
            !state.build(*this, depth, scene, ctx.viewport_width, ctx.viewport_height))
        {
            return;
        }

        // The depth was rasterised through the jittered projection, which
        // the reconstruction inverts.
        const camera_proxy& camera = *ctx.active_camera;
        const core::math::mat4 projection = jitter_projection(camera.projection, ctx.jitter);
        const auto params = pack_ray_traced_shadow_params(core::math::inverse(projection),
                                                          core::math::inverse(camera.view),
                                                          lights.directional[static_cast<size_t>(caster)]->direction,
                                                          caster);
        m_params_offset = gpu::upload(*m_device, params.data(), params_size).dynamic_offset();
        m_group = state.group;
        m_width = ctx.viewport_width;
        m_height = ctx.viewport_height;
        m_runs = true;
        ctx.resources->publish(frame_resources::ray_traced_shadows, state.output);
    }

    void ray_traced_shadow_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_runs)
        {
            return;
        }
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_pipeline);
        pass->set_bind_group(0, m_group, {&m_params_offset, 1});
        pass->dispatch(groups(m_width), groups(m_height), 1);
        pass->end();
    }
} // namespace rendering_engine
