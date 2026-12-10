// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/distance_field_lighting_pass.hpp>

#include <array>
#include <cstring>

#include <core/log.hpp>
#include <core/math/half.hpp>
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
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    namespace
    {
        constexpr gpu::texture_format output_format = gpu::texture_format::rgba16_float;
        constexpr uint32_t workgroup_side = 8;
        constexpr std::size_t params_floats = distance_field_lighting_param_floats + global_distance_field_param_floats;

        uint32_t groups(uint32_t texels)
        {
            return (texels + workgroup_side - 1) / workgroup_side;
        }

        gpu::bind_group_layout_entry entry_of(uint32_t binding, gpu::binding_kind kind)
        {
            gpu::bind_group_layout_entry entry{binding, kind};
            entry.stages = gpu::shader_stages_compute;
            if (kind == gpu::binding_kind::uniform_buffer)
            {
                entry.has_dynamic_offset = true;
            }
            if (kind == gpu::binding_kind::texture)
            {
                entry.own_sampler = false;
            }
            if (kind == gpu::binding_kind::storage_texture)
            {
                entry.storage_format = output_format;
                entry.storage_access_mode = gpu::storage_access::write_only;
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

    // What the pass keeps for one view: its two results and the group over
    // them and what it was handed.
    struct distance_field_lighting_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            release();
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        struct inputs
        {
            gpu::texture depth{};
            gpu::texture screen_occlusion{};
            std::array<gpu::texture, global_distance_field_levels> levels{};

            bool operator==(const inputs&) const = default;
        };

        void release()
        {
            if (group.valid())
            {
                device->destroy(group);
                group = {};
            }
            for (gpu::texture* texture : {&occlusion, &shadow})
            {
                if (texture->valid())
                {
                    device->destroy(*texture);
                    *texture = {};
                }
            }
            bound = {};
            width = 0;
            height = 0;
        }

        bool
        build(const distance_field_lighting_pass& owner, const inputs& with, uint32_t view_width, uint32_t view_height)
        {
            if (width != view_width || height != view_height || !occlusion.valid())
            {
                release();
                gpu::texture_descriptor descriptor{};
                descriptor.format = output_format;
                descriptor.width = view_width;
                descriptor.height = view_height;
                descriptor.min_filter = gpu::filter_mode::nearest;
                descriptor.mag_filter = gpu::filter_mode::nearest;
                descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
                occlusion = device->create_texture(descriptor);
                shadow = device->create_texture(descriptor);
                if (!occlusion.valid() || !shadow.valid())
                {
                    LOG_ERR("distance field lighting: could not create the targets of a %ux%u view",
                            view_width,
                            view_height);
                    release();
                    return false;
                }
                device->set_debug_name(occlusion, "distance field occlusion");
                device->set_debug_name(shadow, "distance field shadow");
                width = view_width;
                height = view_height;
            }
            if (group.valid())
            {
                device->destroy(group);
                group = {};
            }
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = owner.m_layout;
            gpu::binding_value params{};
            params.binding = 0;
            params.kind = gpu::binding_kind::uniform_buffer;
            params.buffer_value = device->upload_buffer();
            params.size = params_floats * sizeof(float);
            descriptor.entries.push_back(params);
            descriptor.entries.push_back(texture_slot(1, gpu::binding_kind::texture, with.depth));
            descriptor.entries.push_back(texture_slot(2, gpu::binding_kind::texture, with.screen_occlusion));
            for (uint32_t level = 0; level < global_distance_field_levels; ++level)
            {
                descriptor.entries.push_back(texture_slot(3 + level, gpu::binding_kind::texture, with.levels[level]));
            }
            descriptor.entries.push_back(texture_slot(7, gpu::binding_kind::storage_texture, occlusion));
            descriptor.entries.push_back(texture_slot(8, gpu::binding_kind::storage_texture, shadow));
            group = device->create_bind_group(descriptor);
            bound = with;
            return group.valid();
        }

        gpu::device* device;
        gpu::texture occlusion{};
        gpu::texture shadow{};
        gpu::bind_group group{};
        inputs bound{};
        uint32_t width{0};
        uint32_t height{0};
    };

    distance_field_lighting_pass::distance_field_lighting_pass(gpu::device& device,
                                                               float shadow_from,
                                                               bool occlusion,
                                                               bool shadow)
        : m_device(&device), m_shadow_from(shadow_from), m_occlusion(occlusion), m_shadow(shadow)
    {
        if (!plan_render_features(device).runs(render_feature::distance_fields))
        {
            return;
        }
        gpu::shader_module_descriptor shader{};
        shader.stage = gpu::shader_stage::compute;
        shader.code = gpu::compile_library_shader(
            "passes/distance_field_lighting.hlsl", gpu::shader_stage::compute, {}, device.shader_code_target());
        m_shader = device.create_shader_module(shader);

        gpu::bind_group_layout_descriptor layout{};
        layout.entries.push_back(entry_of(0, gpu::binding_kind::uniform_buffer));
        layout.entries.push_back(entry_of(1, gpu::binding_kind::texture));
        layout.entries.push_back(entry_of(2, gpu::binding_kind::texture));
        for (uint32_t level = 0; level < global_distance_field_levels; ++level)
        {
            gpu::bind_group_layout_entry entry = entry_of(3 + level, gpu::binding_kind::texture);
            entry.dimension = gpu::texture_dimension::d3;
            layout.entries.push_back(entry);
        }
        layout.entries.push_back(entry_of(7, gpu::binding_kind::storage_texture));
        layout.entries.push_back(entry_of(8, gpu::binding_kind::storage_texture));
        m_layout = device.create_bind_group_layout(layout);
        if (m_shader.valid() && m_layout.valid())
        {
            gpu::compute_pipeline_descriptor pipeline{};
            pipeline.compute_shader = m_shader;
            pipeline.bind_group_layouts.push_back(m_layout);
            m_pipeline = device.create_compute_pipeline(pipeline);
        }

        // No screen-space occlusion: full visibility at a view depth no
        // fragment has.
        gpu::texture_descriptor stand_in{};
        stand_in.format = output_format;
        stand_in.width = 1;
        stand_in.height = 1;
        stand_in.min_filter = gpu::filter_mode::nearest;
        stand_in.mag_filter = gpu::filter_mode::nearest;
        m_no_occlusion = device.create_texture(stand_in);
        if (m_no_occlusion.valid())
        {
            const std::array<uint16_t, 4> texel{core::math::float_to_half(1.0f),
                                                core::math::float_to_half(0.0f),
                                                core::math::float_to_half(0.0f),
                                                core::math::float_to_half(1.0f)};
            device.write_texture(m_no_occlusion, texel.data(), sizeof(texel));
            device.set_debug_name(m_no_occlusion, "distance field no screen occlusion");
        }
        m_supported = m_pipeline.valid() && m_no_occlusion.valid();
    }

    distance_field_lighting_pass::~distance_field_lighting_pass()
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
        if (m_no_occlusion.valid())
        {
            gpu.destroy(m_no_occlusion);
        }
    }

    void distance_field_lighting_pass::prepare(const frame_context& ctx)
    {
        m_runs = false;
        const gpu::texture depth = ctx.resources->get(frame_resources::scene_depth);
        const global_distance_field_data* field = ctx.resources->find(frame_resources::global_distance_field);
        if (!m_supported || field == nullptr || ctx.active_camera == nullptr ||
            ctx.resources->find(frame_resources::depth_prepass) == nullptr || !depth.valid() ||
            ctx.viewport_width == 0 || ctx.viewport_height == 0)
        {
            return;
        }

        // The sun's shadow, unless the ray-traced shadow pass traced it.
        int32_t caster = -1;
        core::math::vec3 light_direction{0.0f, 0.0f, -1.0f};
        if (m_shadow && ctx.selected_lights != nullptr &&
            !ctx.resources->get(frame_resources::ray_traced_shadows).valid())
        {
            const view_lights& lights = *ctx.selected_lights;
            if (lights.directional_shadow_caster >= 0 &&
                static_cast<std::size_t>(lights.directional_shadow_caster) < lights.directional.size() &&
                lights.directional[static_cast<std::size_t>(lights.directional_shadow_caster)] != nullptr)
            {
                caster = lights.directional_shadow_caster;
                light_direction = lights.directional[static_cast<std::size_t>(caster)]->direction;
            }
        }
        const bool shadow = caster >= 0;
        if (!m_occlusion && !shadow)
        {
            return;
        }

        const gpu::texture screen = ctx.resources->get(frame_resources::ambient_occlusion);
        view_state& state = ctx.view_state<view_state>(this, *m_device);
        const view_state::inputs with{depth, screen.valid() ? screen : m_no_occlusion, field->levels};
        if ((!(with == state.bound) || state.width != ctx.viewport_width || state.height != ctx.viewport_height ||
             !state.group.valid()) &&
            !state.build(*this, with, ctx.viewport_width, ctx.viewport_height))
        {
            return;
        }

        // The depth was rasterised through the jittered projection, which
        // the reconstruction inverts.
        const camera_proxy& camera = *ctx.active_camera;
        const core::math::mat4 projection = jitter_projection(camera.projection, ctx.jitter);
        std::array<float, params_floats> block{};
        const auto lighting = pack_distance_field_lighting_params(core::math::inverse(projection),
                                                                  core::math::inverse(camera.view),
                                                                  light_direction,
                                                                  caster,
                                                                  m_shadow_from,
                                                                  m_occlusion,
                                                                  shadow);
        std::memcpy(block.data(), lighting.data(), sizeof(lighting));
        const auto levels = pack_global_distance_field_params(*field);
        std::memcpy(block.data() + lighting.size(), levels.data(), sizeof(levels));
        m_offset = gpu::upload(*m_device, block.data(), sizeof(block)).dynamic_offset();
        m_group = state.group;
        m_width = ctx.viewport_width;
        m_height = ctx.viewport_height;
        m_runs = true;
        if (m_occlusion)
        {
            ctx.resources->publish(frame_resources::ambient_occlusion, state.occlusion);
        }
        if (shadow)
        {
            ctx.resources->publish(frame_resources::ray_traced_shadows, state.shadow);
        }
    }

    void distance_field_lighting_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_runs)
        {
            return;
        }
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_pipeline);
        pass->set_bind_group(0, m_group, {&m_offset, 1});
        pass->dispatch(groups(m_width), groups(m_height), 1);
        pass->end();
    }
} // namespace rendering_engine
