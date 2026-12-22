// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/screen_space_reflection_pass.hpp>

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <vector>

#include <core/log.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/passes/screen_space_reflections.hpp>
#include <rendering_engine/render_feature_plan.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // The kernels' workgroup side (numthreads(8, 8, 1)).
    constexpr uint32_t workgroup_side = 8;

    // The copy kernel's HistoryParams block: the lens, one vec4.
    constexpr std::size_t copy_params_size = 4 * sizeof(float);

    constexpr gpu::texture_format history_format = gpu::texture_format::rgba16_float;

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
            entry.storage_format = history_format;
            entry.storage_access_mode = access;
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

    gpu::binding_value level_slot(uint32_t binding, gpu::texture texture, uint32_t level)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::storage_texture;
        value.texture_value = texture;
        value.storage_level = level;
        return value;
    }

    uint32_t chain_levels(uint32_t width, uint32_t height)
    {
        uint32_t levels = 1;
        for (uint32_t side = std::max(width, height); side > 1; side >>= 1)
        {
            ++levels;
        }
        return levels;
    }
} // namespace

namespace rendering_engine
{
    // What the pass keeps for one view: the reflection history, the groups
    // over it and the targets it copies, and the frame and lens it was
    // last written with.
    struct screen_space_reflection_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            release();
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        // Releases the history and its groups; the device defers each
        // destroy until no frame in flight uses it.
        void release()
        {
            release_copy_group();
            for (gpu::bind_group group : downsample_groups)
            {
                if (group.valid())
                {
                    device->destroy(group);
                }
            }
            downsample_groups.clear();
            if (history.valid())
            {
                device->destroy(history);
                history = {};
            }
            width = 0;
            height = 0;
            levels = 0;
            written = false;
        }

        void release_copy_group()
        {
            if (copy_group.valid())
            {
                device->destroy(copy_group);
                copy_group = {};
            }
            bound_color = {};
            bound_depth = {};
        }

        // Creates the history of a @p view_width x @p view_height view and
        // the groups over its levels; false when a resource could not be
        // made. The copy's group follows in @ref bind_sources.
        bool build(const screen_space_reflection_pass& owner, uint32_t view_width, uint32_t view_height)
        {
            release();
            const uint32_t chain = chain_levels(view_width, view_height);
            gpu::texture_descriptor descriptor{};
            descriptor.format = history_format;
            descriptor.width = view_width;
            descriptor.height = view_height;
            descriptor.mip_level_count = chain;
            descriptor.min_filter = gpu::filter_mode::linear;
            descriptor.mag_filter = gpu::filter_mode::linear;
            descriptor.mipmap_filter = gpu::mipmap_mode::linear;
            descriptor.address_u = gpu::address_mode::clamp_edge;
            descriptor.address_v = gpu::address_mode::clamp_edge;
            descriptor.address_w = gpu::address_mode::clamp_edge;
            descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
            history = device->create_texture(descriptor);
            if (!history.valid())
            {
                LOG_ERR(
                    "screen-space reflections: could not create the history of a %ux%u view", view_width, view_height);
                return false;
            }
            device->set_debug_name(history, "screen-space reflection history");

            for (uint32_t level = 1; level < chain; ++level)
            {
                gpu::bind_group_descriptor downsample{};
                downsample.layout = owner.m_downsample_layout;
                downsample.entries.push_back(level_slot(0, history, level - 1));
                downsample.entries.push_back(level_slot(1, history, level));
                downsample_groups.push_back(device->create_bind_group(downsample));
            }

            width = view_width;
            height = view_height;
            levels = chain;
            return true;
        }

        // (Re)builds the copy's group over @p color and @p depth when they
        // differ from the ones it was built with; false when it could not.
        bool bind_sources(const screen_space_reflection_pass& owner, gpu::texture color, gpu::texture depth)
        {
            if (copy_group.valid() && color == bound_color && depth == bound_depth)
            {
                return true;
            }
            release_copy_group();
            gpu::bind_group_descriptor copy{};
            copy.layout = owner.m_copy_layout;
            gpu::binding_value params_value{};
            params_value.binding = 0;
            params_value.kind = gpu::binding_kind::uniform_buffer;
            params_value.buffer_value = device->upload_buffer();
            params_value.size = copy_params_size;
            copy.entries.push_back(params_value);
            copy.entries.push_back(texture_slot(1, color));
            copy.entries.push_back(texture_slot(2, depth));
            copy.entries.push_back(level_slot(3, history, 0));
            copy_group = device->create_bind_group(copy);
            if (!copy_group.valid())
            {
                return false;
            }
            bound_color = color;
            bound_depth = depth;
            return true;
        }

        gpu::device* device;
        gpu::texture history{};
        gpu::bind_group copy_group{};
        std::vector<gpu::bind_group> downsample_groups;

        // The targets the copy's group reads, and the view size the history
        // was built for.
        gpu::texture bound_color{};
        gpu::texture bound_depth{};
        uint32_t width{0};
        uint32_t height{0};
        uint32_t levels{0};

        // Whether the history holds a frame, which frame, and the lens its
        // depths were linearised with.
        bool written{false};
        uint64_t written_frame{std::numeric_limits<uint64_t>::max()};
        core::math::vec4 written_lens{0.0f, 0.0f, 0.0f, 0.0f};
    };

    screen_space_reflection_pass::screen_space_reflection_pass(gpu::device& device) : m_device(&device)
    {
        auto& gpu = *m_device;
        const render_feature_plan plan = plan_render_features(gpu);
        if (!plan.runs(render_feature::screen_space_reflections))
        {
            LOG_INF("screen-space reflections: the device lacks %s; the pass never runs",
                    plan.entry(render_feature::screen_space_reflections).missing.c_str());
            return;
        }
        m_copy_pipeline = make_pipeline(gpu,
                                        m_copy_shader,
                                        m_copy_layout,
                                        "passes/screen_space_reflection_history.hlsl",
                                        {compute_entry(0, gpu::binding_kind::uniform_buffer),
                                         compute_entry(1, gpu::binding_kind::texture),
                                         compute_entry(2, gpu::binding_kind::texture),
                                         compute_entry(3, gpu::binding_kind::storage_texture)});
        m_downsample_pipeline =
            make_pipeline(gpu,
                          m_downsample_shader,
                          m_downsample_layout,
                          "passes/screen_space_reflection_downsample.hlsl",
                          {compute_entry(0, gpu::binding_kind::storage_texture, gpu::storage_access::read_only),
                           compute_entry(1, gpu::binding_kind::storage_texture)});
        m_supported = m_copy_pipeline.valid() && m_downsample_pipeline.valid();
    }

    screen_space_reflection_pass::~screen_space_reflection_pass()
    {
        auto& gpu = *m_device;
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

    void screen_space_reflection_pass::prepare(const frame_context& ctx)
    {
        m_state = nullptr;
        if (!m_supported || ctx.active_camera == nullptr ||
            !screen_space_reflection_active(ctx.post.screen_space_reflections) || ctx.viewport_width == 0 ||
            ctx.viewport_height == 0)
        {
            return;
        }
        view_state& state = ctx.view_state<view_state>(this, *m_device);
        const bool rebuilt =
            state.width != ctx.viewport_width || state.height != ctx.viewport_height || !state.history.valid();
        if (rebuilt && !state.build(*this, ctx.viewport_width, ctx.viewport_height))
        {
            state.release();
            return;
        }

        // The history holds the view's previous frame only when the history
        // pass wrote it the frame before, from the camera this frame's
        // reprojection starts at.
        const bool valid = state.written && state.written_frame + 1 == ctx.frame_index &&
                           ctx.has_prev_view_projection && !ctx.camera_cut;
        const gpu_screen_space_reflection_params params = pack_screen_space_reflection_params(
            ctx.post.screen_space_reflections, valid, state.levels, state.width, state.height, state.written_lens);

        // Jitter offsets x and y alone, so the unjittered lens linearises
        // the depth the scene was drawn with.
        m_lens = screen_space_reflection_lens(ctx.active_camera->projection);
        m_params_offset = gpu::upload(*m_device, &m_lens, copy_params_size).dynamic_offset();
        m_frame_index = ctx.frame_index;
        m_state = &state;

        screen_space_reflection_data data{};
        data.history = state.history;
        data.trace = params.trace;
        data.history_info = params.history;
        data.lens = params.lens;
        data.source = this;
        ctx.resources->publish(frame_resources::screen_space_reflections, data);
    }

    void screen_space_reflection_pass::record(gpu::command_encoder& /*encoder*/, const frame_context& /*ctx*/) {}

    void screen_space_reflection_pass::prepare_history(gpu::texture color, gpu::texture depth)
    {
        if (m_state == nullptr)
        {
            return;
        }
        if (!color.valid() || !depth.valid() || !m_state->bind_sources(*this, color, depth))
        {
            m_state = nullptr;
        }
    }

    void screen_space_reflection_pass::record_history(gpu::command_encoder& encoder)
    {
        if (m_state == nullptr || !m_state->copy_group.valid())
        {
            return;
        }
        view_state& state = *m_state;
        // One compute pass per level: each reads what the one before it
        // wrote, which the backend orders at the pass boundary.
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(m_copy_pipeline);
            pass->set_bind_group(0, state.copy_group, {&m_params_offset, 1});
            pass->dispatch(groups(state.width), groups(state.height), 1);
            pass->end();
        }
        for (uint32_t level = 1; level < state.levels; ++level)
        {
            auto pass = encoder.begin_compute_pass();
            pass->set_pipeline(m_downsample_pipeline);
            pass->set_bind_group(0, state.downsample_groups[level - 1]);
            pass->dispatch(groups(std::max(state.width >> level, 1u)), groups(std::max(state.height >> level, 1u)), 1);
            pass->end();
        }
        state.written = true;
        state.written_frame = m_frame_index;
        state.written_lens = m_lens;
        m_state = nullptr;
    }

    void reflection_history_pass::prepare(const frame_context& ctx)
    {
        const screen_space_reflection_data* data = ctx.resources->find(frame_resources::screen_space_reflections);
        if (data != nullptr && data->source != nullptr)
        {
            data->source->prepare_history(ctx.resources->get(frame_resources::scene_color).texture,
                                          ctx.resources->get(frame_resources::scene_depth));
        }
    }

    void reflection_history_pass::record(gpu::command_encoder& encoder, const frame_context& ctx)
    {
        const screen_space_reflection_data* data = ctx.resources->find(frame_resources::screen_space_reflections);
        if (data != nullptr && data->source != nullptr)
        {
            data->source->record_history(encoder);
        }
    }
} // namespace rendering_engine
