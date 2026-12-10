// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/ambient_occlusion_pass.hpp>

#include <array>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <limits>

#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/passes/ambient_occlusion.hpp>
#include <rendering_engine/passes/projection_jitter.hpp>
#include <rendering_engine/render_feature_plan.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // The kernels' workgroup side (numthreads(8, 8, 1)).
    constexpr uint32_t workgroup_side = 8;

    // The std140 AmbientOcclusion block (shaders/include/gtao.hlsli): two
    // mat4 and two vec4, 160 bytes.
    constexpr std::size_t params_floats = 16 + 16 + 4 + 4;
    constexpr std::size_t params_size = params_floats * sizeof(float);

    // The noise moves along a sequence of this many frames while temporal AA
    // runs, keeping the float the shaders add exact.
    constexpr uint64_t noise_frame_period = 64;

    // What every stage writes and the next one reads: the visibility, the
    // view depth and, in the history, the frames accumulated.
    constexpr gpu::texture_format occlusion_format = gpu::texture_format::rgba16_float;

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
            entry.storage_format = occlusion_format;
            entry.storage_access_mode = gpu::storage_access::write_only;
        }
        if (kind == gpu::binding_kind::uniform_buffer)
        {
            entry.has_dynamic_offset = true;
        }
        return entry;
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

    gpu::binding_value texture_slot(uint32_t binding, gpu::texture texture)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::texture;
        value.texture_value = texture;
        return value;
    }

    gpu::binding_value storage_slot(uint32_t binding, gpu::texture texture)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::storage_texture;
        value.texture_value = texture;
        return value;
    }

    gpu::binding_value params_slot(gpu::device& device)
    {
        gpu::binding_value value{};
        value.binding = 0;
        value.kind = gpu::binding_kind::uniform_buffer;
        value.buffer_value = device.upload_buffer();
        value.size = params_size;
        return value;
    }
} // namespace

namespace rendering_engine
{
    // What the pass keeps for one view: its half-resolution search result,
    // its two histories, its full-resolution result, and the groups over
    // them and the scene depth they were built with.
    struct ambient_occlusion_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            release();
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        // Releases every group and texture; the device defers each destroy
        // until no frame in flight uses it.
        void release()
        {
            for (gpu::bind_group* group :
                 {&search_group, &temporal_groups[0], &temporal_groups[1], &upsample_groups[0], &upsample_groups[1]})
            {
                if (group->valid())
                {
                    device->destroy(*group);
                    *group = {};
                }
            }
            for (gpu::texture* texture : {&raw, &histories[0], &histories[1], &output})
            {
                if (texture->valid())
                {
                    device->destroy(*texture);
                    *texture = {};
                }
            }
            bound_depth = {};
            width = 0;
            height = 0;
            has_history = false;
        }

        // Creates the textures for a @p full_width x @p full_height view
        // and the groups over them and @p depth; false when a texture could
        // not be made.
        bool build(const ambient_occlusion_pass& owner, gpu::texture depth, uint32_t full_width, uint32_t full_height)
        {
            release();
            const uint32_t half_width = ambient_occlusion_extent(full_width);
            const uint32_t half_height = ambient_occlusion_extent(full_height);
            const auto make = [this](uint32_t w, uint32_t h, const char* name)
            {
                gpu::texture_descriptor descriptor{};
                descriptor.format = occlusion_format;
                descriptor.width = w;
                descriptor.height = h;
                descriptor.min_filter = gpu::filter_mode::nearest;
                descriptor.mag_filter = gpu::filter_mode::nearest;
                descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
                const gpu::texture texture = device->create_texture(descriptor);
                if (texture.valid())
                {
                    device->set_debug_name(texture, name);
                }
                return texture;
            };
            raw = make(half_width, half_height, "ambient occlusion search");
            histories[0] = make(half_width, half_height, "ambient occlusion history 0");
            histories[1] = make(half_width, half_height, "ambient occlusion history 1");
            output = make(full_width, full_height, "ambient occlusion");
            if (!raw.valid() || !histories[0].valid() || !histories[1].valid() || !output.valid())
            {
                LOG_ERR("ambient occlusion: could not create the targets of a %ux%u view", full_width, full_height);
                release();
                return false;
            }

            gpu::bind_group_descriptor search{};
            search.layout = owner.m_search_layout;
            search.entries.push_back(params_slot(*device));
            search.entries.push_back(texture_slot(1, depth));
            search.entries.push_back(storage_slot(2, raw));
            search_group = device->create_bind_group(search);

            // Group i writes history i from the other one, and the upsample
            // reads what it wrote.
            for (size_t i = 0; i < 2; ++i)
            {
                gpu::bind_group_descriptor temporal{};
                temporal.layout = owner.m_temporal_layout;
                temporal.entries.push_back(params_slot(*device));
                temporal.entries.push_back(texture_slot(1, raw));
                temporal.entries.push_back(texture_slot(2, histories[1 - i]));
                temporal.entries.push_back(texture_slot(3, depth));
                temporal.entries.push_back(storage_slot(4, histories[i]));
                temporal_groups[i] = device->create_bind_group(temporal);

                gpu::bind_group_descriptor upsample{};
                upsample.layout = owner.m_upsample_layout;
                upsample.entries.push_back(params_slot(*device));
                upsample.entries.push_back(texture_slot(1, histories[i]));
                upsample.entries.push_back(texture_slot(2, depth));
                upsample.entries.push_back(storage_slot(3, output));
                upsample_groups[i] = device->create_bind_group(upsample);
            }

            bound_depth = depth;
            width = full_width;
            height = full_height;
            return true;
        }

        gpu::device* device;
        gpu::texture raw{};
        std::array<gpu::texture, 2> histories{};
        gpu::texture output{};
        gpu::bind_group search_group{};
        std::array<gpu::bind_group, 2> temporal_groups{};
        std::array<gpu::bind_group, 2> upsample_groups{};

        // The scene depth and the view size the groups were built for.
        gpu::texture bound_depth{};
        uint32_t width{0};
        uint32_t height{0};

        // The history the last frame wrote, whether it holds one, and the
        // frame it was written.
        size_t written{0};
        bool has_history{false};
        uint64_t last_frame{std::numeric_limits<uint64_t>::max()};
    };

    ambient_occlusion_pass::ambient_occlusion_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;
        if (!plan_render_features(gpu).runs(render_feature::screen_space_effects))
        {
            LOG_INF("ambient occlusion: the device has no compute; the pass never runs");
            return;
        }
        m_search_pipeline = make_pipeline(gpu,
                                          m_search_shader,
                                          m_search_layout,
                                          "passes/gtao.hlsl",
                                          {compute_entry(0, gpu::binding_kind::uniform_buffer),
                                           compute_entry(1, gpu::binding_kind::texture),
                                           compute_entry(2, gpu::binding_kind::storage_texture)});
        m_temporal_pipeline = make_pipeline(gpu,
                                            m_temporal_shader,
                                            m_temporal_layout,
                                            "passes/gtao_temporal.hlsl",
                                            {compute_entry(0, gpu::binding_kind::uniform_buffer),
                                             compute_entry(1, gpu::binding_kind::texture),
                                             compute_entry(2, gpu::binding_kind::texture),
                                             compute_entry(3, gpu::binding_kind::texture),
                                             compute_entry(4, gpu::binding_kind::storage_texture)});
        m_upsample_pipeline = make_pipeline(gpu,
                                            m_upsample_shader,
                                            m_upsample_layout,
                                            "passes/gtao_upsample.hlsl",
                                            {compute_entry(0, gpu::binding_kind::uniform_buffer),
                                             compute_entry(1, gpu::binding_kind::texture),
                                             compute_entry(2, gpu::binding_kind::texture),
                                             compute_entry(3, gpu::binding_kind::storage_texture)});
        m_supported = m_search_pipeline.valid() && m_temporal_pipeline.valid() && m_upsample_pipeline.valid();
    }

    ambient_occlusion_pass::~ambient_occlusion_pass()
    {
        auto& gpu = *m_device;
        for (gpu::pipeline pipeline : {m_search_pipeline, m_temporal_pipeline, m_upsample_pipeline})
        {
            if (pipeline.valid())
            {
                gpu.destroy(pipeline);
            }
        }
        for (gpu::bind_group_layout layout : {m_search_layout, m_temporal_layout, m_upsample_layout})
        {
            if (layout.valid())
            {
                gpu.destroy(layout);
            }
        }
        for (gpu::shader_module shader : {m_search_shader, m_temporal_shader, m_upsample_shader})
        {
            if (shader.valid())
            {
                gpu.destroy(shader);
            }
        }
    }

    void ambient_occlusion_pass::upload_params(const frame_context& ctx, uint32_t full_height, bool history_valid)
    {
        const camera_proxy& camera = *ctx.active_camera;
        const ambient_occlusion_settings& settings = ctx.post.ambient_occlusion;
        const ambient_occlusion_sampling sampling = ambient_occlusion_sampling_for(settings.quality);

        // The depth was rasterised through the jittered projection, which
        // the reconstruction inverts; the reprojection goes to the previous
        // frame's unjittered clip space, as the velocity pass's does.
        const core::math::mat4 projection = jitter_projection(camera.projection, ctx.jitter);
        const core::math::mat4 inverse_projection = core::math::inverse(projection);
        const core::math::mat4 reprojection = ctx.has_prev_view_projection
                                                  ? ctx.prev_view_projection * core::math::inverse(camera.view)
                                                  : core::math::mat4{1.0f};
        const float* lens = camera.projection.data();

        std::array<float, params_floats> params{};
        std::memcpy(params.data(), inverse_projection.data(), sizeof(core::math::mat4));
        std::memcpy(params.data() + 16, reprojection.data(), sizeof(core::math::mat4));
        params[32] = settings.radius;
        params[33] = settings.intensity;
        params[34] = static_cast<float>(sampling.slices);
        params[35] = static_cast<float>(sampling.steps);
        params[36] = ctx.post.taa.enabled ? static_cast<float>(ctx.frame_index % noise_frame_period) : 0.0f;
        params[37] = history_valid ? 1.0f : 0.0f;
        // projection[1][1] scales a view-space height at unit depth to NDC,
        // half the target's height in pixels; a perspective projection has
        // no constant term in w.
        params[38] = lens[5] * static_cast<float>(full_height) * 0.5f;
        params[39] = lens[15] == 0.0f ? 1.0f : 0.0f;
        m_params_offset = gpu::upload(*m_device, params.data(), params_size).dynamic_offset();
    }

    void ambient_occlusion_pass::prepare(const frame_context& ctx)
    {
        m_runs = false;
        const gpu::texture depth = ctx.resources->get(frame_resources::scene_depth);
        if (!m_supported || ctx.active_camera == nullptr || !ambient_occlusion_active(ctx.post.ambient_occlusion) ||
            ctx.resources->find(frame_resources::depth_prepass) == nullptr || !depth.valid() ||
            ctx.viewport_width == 0 || ctx.viewport_height == 0)
        {
            return;
        }

        view_state& state = ctx.view_state<view_state>(this, *m_device);
        const bool rebuilt = depth != state.bound_depth || state.width != ctx.viewport_width ||
                             state.height != ctx.viewport_height || !state.search_group.valid();
        if (rebuilt && !state.build(*this, depth, ctx.viewport_width, ctx.viewport_height))
        {
            return;
        }

        // The history carries over only from the view's previous frame,
        // drawn by the same camera with no cut, at the same size, and only
        // while temporal AA moves the noise it averages.
        const bool history_valid = state.has_history && !rebuilt && ctx.post.taa.enabled &&
                                   ctx.has_prev_view_projection && !ctx.camera_cut &&
                                   state.last_frame + 1 == ctx.frame_index;
        const size_t write = 1 - state.written;
        state.written = write;
        state.has_history = true;
        state.last_frame = ctx.frame_index;

        upload_params(ctx, ctx.viewport_height, history_valid);
        m_search_group = state.search_group;
        m_temporal_group = state.temporal_groups[write];
        m_upsample_group = state.upsample_groups[write];
        m_full_width = ctx.viewport_width;
        m_full_height = ctx.viewport_height;
        m_half_width = ambient_occlusion_extent(m_full_width);
        m_half_height = ambient_occlusion_extent(m_full_height);
        m_runs = true;
        ctx.resources->publish(frame_resources::ambient_occlusion, state.output);
    }

    void ambient_occlusion_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_runs)
        {
            return;
        }
        // One compute pass per stage: each reads what the one before wrote,
        // which the backend orders at the pass boundary.
        const auto dispatch = [&](gpu::pipeline pipeline, gpu::bind_group group, uint32_t width, uint32_t height)
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(pipeline);
            pass->set_bind_group(0, group, {&m_params_offset, 1});
            pass->dispatch(groups(width), groups(height), 1);
            pass->end();
        };
        dispatch(m_search_pipeline, m_search_group, m_half_width, m_half_height);
        dispatch(m_temporal_pipeline, m_temporal_group, m_half_width, m_half_height);
        dispatch(m_upsample_pipeline, m_upsample_group, m_full_width, m_full_height);
    }
} // namespace rendering_engine
