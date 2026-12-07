// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/depth_of_field_pass.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/depth_of_field.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace
{
    // The size of the params block (shaders/include/depth_of_field.hlsli).
    constexpr std::size_t params_ubo_size = rendering_engine::depth_of_field_params_floats * sizeof(float);

    // The textures a stage samples and the one it draws into.
    enum class image : uint8_t
    {
        scene_color,
        scene_depth,
        setup,
        far_field,
        near_field,
        tiles,
        dilate,
    };

    // The pass's transients, in the order the view keeps them.
    constexpr std::array<const char*, 5> transient_names = {
        rendering_engine::depth_of_field_pass::setup_transient,
        rendering_engine::depth_of_field_pass::far_transient,
        rendering_engine::depth_of_field_pass::near_transient,
        rendering_engine::depth_of_field_pass::tiles_transient,
        rendering_engine::depth_of_field_pass::dilate_transient,
    };

    // The view's transient an image is, as an index into transient_names.
    constexpr std::size_t transient_index(image which) noexcept
    {
        return static_cast<std::size_t>(which) - static_cast<std::size_t>(image::setup);
    }

    // One draw of the pass: its fragment stage (shaders/passes/), the define
    // that picks its variant, the textures it samples at bindings 0, 1 and 2
    // and its target. A slot the stage leaves unread binds the scene depth,
    // which no stage draws into.
    struct stage
    {
        const char* shader;
        const char* define;
        std::array<image, 3> inputs;
        image output;
    };

    constexpr std::array<stage, rendering_engine::depth_of_field_pass::stage_count> stages = {{
        {"passes/depth_of_field_setup.hlsl",
         nullptr,
         {image::scene_color, image::scene_depth, image::scene_depth},
         image::setup},
        {"passes/depth_of_field_tiles.hlsl",
         nullptr,
         {image::setup, image::scene_depth, image::scene_depth},
         image::tiles},
        {"passes/depth_of_field_dilate.hlsl",
         nullptr,
         {image::tiles, image::scene_depth, image::scene_depth},
         image::dilate},
        {"passes/depth_of_field_dilate.hlsl",
         "DILATE_VERTICAL",
         {image::dilate, image::scene_depth, image::scene_depth},
         image::tiles},
        {"passes/depth_of_field_far.hlsl",
         nullptr,
         {image::setup, image::scene_depth, image::scene_depth},
         image::far_field},
        {"passes/depth_of_field_near.hlsl",
         nullptr,
         {image::setup, image::tiles, image::scene_depth},
         image::near_field},
        {"passes/depth_of_field_postfilter.hlsl",
         nullptr,
         {image::far_field, image::scene_depth, image::scene_depth},
         image::setup},
        {"passes/depth_of_field_composite.hlsl",
         nullptr,
         {image::setup, image::near_field, image::scene_depth},
         image::scene_color},
    }};

    // The last stage, the composite, blends into the scene colour.
    constexpr std::size_t composite_stage = rendering_engine::depth_of_field_pass::stage_count - 1;
} // namespace

namespace rendering_engine
{
    // What the pass keeps for one view: targets over the view's transients
    // and a bind group per stage over them and the view's scene colour and
    // depth.
    struct depth_of_field_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            // Bind groups first, then the targets they reference.
            release_bind_groups();
            for (transient_target& target : transients)
            {
                target.release(*device);
            }
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        // Releases the bind groups and forgets what they were built
        // against, so the next drawn frame rebuilds them. Safe mid-frame:
        // the device defers each destroy until the command buffer that may
        // still reference the group has retired.
        void release_bind_groups()
        {
            for (gpu::bind_group& group : groups)
            {
                if (group.valid())
                {
                    device->destroy(group);
                    group = {};
                }
            }
            bound_color = {};
            bound_depth = {};
        }

        gpu::device* device;
        std::array<transient_target, transient_names.size()> transients{};
        std::array<gpu::bind_group, stage_count> groups{};
        // The scene colour and depth the groups were built against.
        gpu::texture bound_color{};
        gpu::texture bound_depth{};
    };

    depth_of_field_pass::depth_of_field_pass(gpu::device& device, uint32_t width, uint32_t height) : m_device(&device)
    {
        auto& gpu = *m_device;

        // Degenerate backbuffer (no settings, zero-sized window): leave the
        // pass disabled so the scene colour flows through untouched.
        if (width == 0 || height == 0)
        {
            return;
        }

        // -- Shaders --------------------------------------------------
        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        for (std::size_t i = 0; i < stage_count; ++i)
        {
            gpu::shader_variant variant{stages[i].shader, {}};
            if (stages[i].define != nullptr)
            {
                variant.defines.push_back({stages[i].define, "1"});
            }
            m_fragment_shaders[i] = gpu::create_library_shader_module(gpu, variant, gpu::shader_stage::fragment);
        }

        // -- Fullscreen-triangle vertex buffer ------------------------
        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        // -- Layout ---------------------------------------------------
        // The params follow the live settings and camera, so they are
        // uploaded every drawn frame and bound by offset.
        gpu::bind_group_layout_descriptor layout{};
        layout.entries.push_back({0, gpu::binding_kind::texture});
        layout.entries.push_back({1, gpu::binding_kind::texture});
        layout.entries.push_back({2, gpu::binding_kind::texture});
        gpu::bind_group_layout_entry params_entry{3, gpu::binding_kind::uniform_buffer};
        params_entry.has_dynamic_offset = true;
        layout.entries.push_back(params_entry);
        m_layout = gpu.create_bind_group_layout(layout);

        // -- Pipelines ------------------------------------------------
        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

        gpu::depth_state depth{};
        depth.test_enabled = false;
        depth.write_enabled = false;
        depth.compare = gpu::compare_function::always;

        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        // Every stage but the composite overwrites its own target.
        gpu::blend_state opaque_blend{};
        opaque_blend.enabled = false;

        // The composite blends its premultiplied layers over the scene:
        // dst = src.rgb + dst.rgb * (1 - src.a). Alpha is masked off so the
        // scene target's alpha stays as the passes before left it.
        gpu::blend_state composite_blend{};
        composite_blend.enabled = true;
        composite_blend.src = gpu::blend_factor::one;
        composite_blend.dst = gpu::blend_factor::one_minus_src_alpha;
        composite_blend.op = gpu::blend_op::add;
        composite_blend.write_mask = gpu::color_write_red | gpu::color_write_green | gpu::color_write_blue;

        for (std::size_t i = 0; i < stage_count; ++i)
        {
            gpu::pipeline_descriptor descriptor{};
            descriptor.vertex_shader = m_vertex_shader;
            descriptor.fragment_shader = m_fragment_shaders[i];
            descriptor.vertex_buffers.push_back(vertex_layout);
            descriptor.depth = depth;
            descriptor.blend = i == composite_stage ? composite_blend : opaque_blend;
            descriptor.rasterizer = rasterizer;
            descriptor.bind_group_layouts = {m_layout};
            // Every stage writes an rgba16f image without depth: the pass's
            // own transients or the HDR scene colour.
            descriptor.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float)};
            m_pipelines[i] = gpu.create_pipeline(descriptor);
        }

        m_enabled = true;
    }

    depth_of_field_pass::~depth_of_field_pass()
    {
        auto& gpu = *m_device;

        // The views' bind groups and targets go with the views; then the
        // pipelines, the layout, the vertex buffer and the shaders.
        for (gpu::pipeline& pipeline : m_pipelines)
        {
            if (pipeline.valid())
            {
                gpu.destroy(pipeline);
                pipeline = {};
            }
        }
        if (m_layout.valid())
        {
            gpu.destroy(m_layout);
            m_layout = {};
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
            m_vertex_buffer = {};
        }
        for (gpu::shader_module& shader : m_fragment_shaders)
        {
            if (shader.valid())
            {
                gpu.destroy(shader);
                shader = {};
            }
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
            m_vertex_shader = {};
        }
    }

    void depth_of_field_pass::rebuild_bind_groups(view_state& state, gpu::texture scene_color, gpu::texture scene_depth)
    {
        auto& gpu = *m_device;

        state.release_bind_groups();

        const auto texture_of = [&](image which)
        {
            switch (which)
            {
            case image::scene_color:
                return scene_color;
            case image::scene_depth:
                return scene_depth;
            default:
                return state.transients[transient_index(which)].texture();
            }
        };

        for (std::size_t i = 0; i < stage_count; ++i)
        {
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_layout;
            for (uint32_t slot = 0; slot < stages[i].inputs.size(); ++slot)
            {
                gpu::binding_value value{};
                value.binding = slot;
                value.kind = gpu::binding_kind::texture;
                value.texture_value = texture_of(stages[i].inputs[slot]);
                descriptor.entries.push_back(value);
            }
            gpu::binding_value params{};
            params.binding = 3;
            params.kind = gpu::binding_kind::uniform_buffer;
            params.buffer_value = gpu.upload_buffer();
            params.size = params_ubo_size;
            descriptor.entries.push_back(params);
            state.groups[i] = gpu.create_bind_group(descriptor);
        }

        state.bound_color = scene_color;
        state.bound_depth = scene_depth;
    }

    void depth_of_field_pass::prepare(const frame_context& ctx)
    {
        m_draws = false;
        if (!m_enabled || ctx.active_camera == nullptr || ctx.output_height == 0 ||
            !depth_of_field_active(ctx.post.depth_of_field, ctx.active_camera->lens, ctx.active_camera->projection))
        {
            return;
        }
        const color_target scene_color = ctx.resources->get(frame_resources::scene_color);
        const gpu::texture scene_depth = ctx.resources->get(frame_resources::scene_depth);
        if (!scene_color.target.valid() || !scene_color.texture.valid() || !scene_depth.valid())
        {
            return;
        }

        // Follow the view's transients: a resize or a change to the list
        // hands the view new ones.
        view_state& state = ctx.view_state<view_state>(this, *m_device);
        bool changed = false;
        for (std::size_t i = 0; i < transient_names.size(); ++i)
        {
            changed = state.transients[i].follow(*m_device, *ctx.transients, transient_names[i]) || changed;
            if (!state.transients[i].target().valid())
            {
                return;
            }
        }

        // Inside the frame bracket, where the upload allocator hands out
        // this frame's slices. The circle of confusion is measured on the
        // image the player sees, the output.
        const depth_of_field_frame frame = plan_depth_of_field(
            ctx.post.depth_of_field, ctx.active_camera->lens, ctx.active_camera->projection, ctx.output_height);
        const std::array<float, depth_of_field_params_floats> params = pack_depth_of_field_params(frame);
        m_params_offset = gpu::upload(*m_device, params.data(), params_ubo_size).dynamic_offset();

        // Rebind when the scene colour, the depth or a transient changes (a
        // resize recreates them, a pass before this one republishes the
        // colour), the view's first drawn frame included.
        if (changed || scene_color.texture != state.bound_color || scene_depth != state.bound_depth ||
            !state.groups[0].valid())
        {
            rebuild_bind_groups(state, scene_color.texture, scene_depth);
        }
        for (std::size_t i = 0; i < stage_count; ++i)
        {
            const image output = stages[i].output;
            m_targets[i] =
                output == image::scene_color ? scene_color.target : state.transients[transient_index(output)].target();
            m_groups[i] = state.groups[i];
        }
        m_draws = true;
    }

    void depth_of_field_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draws)
        {
            return;
        }

        for (std::size_t i = 0; i < stage_count; ++i)
        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_targets[i];
            descriptor.use_depth = false;
            if (i == composite_stage)
            {
                // Loading (not clearing) keeps the scene the blend lays the
                // fields over.
                descriptor.color[0].load = gpu::load_op::load;
            }
            else
            {
                // The fullscreen triangle writes every texel; the clear only
                // keeps the target in a known state.
                descriptor.color[0].load = gpu::load_op::clear;
                descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
            }

            auto pass_encoder = encoder.begin_render_pass(descriptor);
            pass_encoder->set_pipeline(m_pipelines[i]);
            pass_encoder->set_bind_group(0, m_groups[i], {&m_params_offset, 1});
            pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
            pass_encoder->draw(3);
            pass_encoder->end();
        }
    }
} // namespace rendering_engine
