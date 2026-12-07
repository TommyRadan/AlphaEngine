// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/bloom_pass.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/passes/post/lens_flare.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace
{
    // Number of mips in the blur pyramid. Five levels spread the glow
    // across roughly a thirtieth of the screen at the coarsest mip while
    // keeping the target count modest. The pyramid stops growing once a
    // dimension clamps to one texel, so smaller windows simply reuse the
    // floor resolution for their tail levels.
    constexpr uint32_t bloom_mip_count = 5;

    // The transients: the half-resolution bright pass, then per level the
    // horizontal and the vertical blur, each level half the previous.
    constexpr const char* bright_transient = "bloom_bright";
    constexpr std::array<const char*, bloom_mip_count> horizontal_transients{
        "bloom_horizontal_0", "bloom_horizontal_1", "bloom_horizontal_2", "bloom_horizontal_3", "bloom_horizontal_4"};
    constexpr std::array<const char*, bloom_mip_count> vertical_transients{
        "bloom_vertical_0", "bloom_vertical_1", "bloom_vertical_2", "bloom_vertical_3", "bloom_vertical_4"};

    // Level @p level's extent: the bright pass's halved @p level times,
    // floor(view / 2^(level + 1)) and at least a texel, of the output
    // resolution, since bloom runs after the temporal upscaler.
    rendering_engine::transient_texture_desc level_desc(uint32_t level)
    {
        return {rendering_engine::gpu::texture_format::rgba16_float, level + 1, false, true};
    }

    // The compiled-in threshold, knee and strength defaults live on
    // bloom_settings (rendering_engine/post_settings.hpp), which each view's
    // baked settings are seeded from; see that struct's doc comment for
    // what each one does.

    // Tiny epsilon guarding the divisions in the bright-pass knee and the
    // luminance normalise.
    constexpr float bloom_epsilon = 1.0e-4f;

    // std140 rounds every one-to-four-float block up to a 16-byte
    // allocation, so each baked params UBO is a single vec4.
    constexpr size_t params_ubo_size = 16;

    // The pyramid level whose blurred highlights the lens flare gathers
    // from, and the level whose horizontal target it is drawn into once the
    // pyramid is done with it: a quarter and a half of the output's
    // resolution.
    constexpr uint32_t flare_source_level = 1;
    constexpr uint32_t flare_target_level = 0;

    // The bright-pass, separable-blur and composite fragment stages are
    // shaders/passes/bloom_{threshold,blur,composite}.hlsl, drawn over
    // the shared fullscreen triangle.
} // namespace

namespace rendering_engine
{
    // What the pass keeps for one view: targets over the view's
    // bright-pass and pyramid transients, the params UBOs and the bind
    // groups over them, and the settings the UBOs hold.
    struct bloom_pass::view_state final : pass_view_state
    {
        // One mip of the blur pyramid. @c horizontal holds the result of
        // the horizontal Gaussian (and the implicit downsample from the
        // previous level); @c vertical holds the fully blurred mip that
        // feeds both the next level and the composite.
        struct bloom_level
        {
            // Targets over the level's two transients.
            transient_target horizontal{};
            transient_target vertical{};

            gpu::buffer blur_horizontal_ubo{};
            gpu::buffer blur_vertical_ubo{};
            gpu::buffer weight_ubo{};

            gpu::bind_group blur_horizontal_bind_group{};
            gpu::bind_group blur_vertical_bind_group{};
            gpu::bind_group composite_bind_group{};

            uint32_t width{0};
            uint32_t height{0};
        };

        // Releases the lens flare's bind groups. Safe mid-frame, like the
        // pyramid's.
        void release_flare_bind_groups()
        {
            for (gpu::bind_group* group : {&flare_composite_bind_group, &flare_bind_group})
            {
                if (group->valid())
                {
                    device->destroy(*group);
                    *group = {};
                }
            }
        }

        explicit view_state(gpu::device& device) : device(&device), levels(bloom_mip_count) {}

        ~view_state() override
        {
            // The pyramid (bind groups first, then the buffers and the
            // targets they reference), then the threshold resources.
            release_pyramid();
            for (bloom_level& level : levels)
            {
                level.vertical.release(*device);
                level.horizontal.release(*device);
            }
            bright.release(*device);
            release_threshold_bind_group();
            if (threshold_ubo.valid())
            {
                device->destroy(threshold_ubo);
            }
            for (gpu::buffer* buffer : {&flare_strength_ubo, &flare_ubo})
            {
                if (buffer->valid())
                {
                    device->destroy(*buffer);
                }
            }
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        // Releases what create_pyramid built, bind groups first. Safe
        // mid-frame: the device retires them once no command buffer uses
        // them.
        void release_pyramid()
        {
            release_flare_bind_groups();
            for (bloom_level& level : levels)
            {
                for (gpu::bind_group* group :
                     {&level.composite_bind_group, &level.blur_vertical_bind_group, &level.blur_horizontal_bind_group})
                {
                    if (group->valid())
                    {
                        device->destroy(*group);
                    }
                }
                for (gpu::buffer* buffer : {&level.weight_ubo, &level.blur_vertical_ubo, &level.blur_horizontal_ubo})
                {
                    if (buffer->valid())
                    {
                        device->destroy(*buffer);
                    }
                }
                level = bloom_level{level.horizontal, level.vertical};
            }
        }

        void release_threshold_bind_group()
        {
            if (threshold_bind_group.valid())
            {
                device->destroy(threshold_bind_group);
                threshold_bind_group = {};
            }
            bound_scene_color = {};
        }

        gpu::device* device;

        // Half-resolution bright-pass output; also the input to mip 0.
        transient_target bright{};
        gpu::buffer threshold_ubo{};
        gpu::bind_group threshold_bind_group{};

        // The HDR texture @ref threshold_bind_group was built against.
        gpu::texture bound_scene_color{};

        std::vector<bloom_level> levels;

        // The bloom_settings baked into @ref threshold_ubo and every
        // level's weight_ubo; create_pyramid bakes the UBOs from it, so a
        // rebuild bakes whatever was last applied.
        bloom_settings settings{};

        // The lens flare's, created the first frame the view's camera asks
        // for one: its parameter block and its strength, what they hold,
        // and the bind groups of its stage (over the source level's blurred
        // highlights) and of its composite (over the target it is drawn
        // into), which go with the pyramid's.
        gpu::buffer flare_ubo{};
        gpu::buffer flare_strength_ubo{};
        lens_flare_block flare_block{};
        float flare_strength{0.0f};
        gpu::bind_group flare_bind_group{};
        gpu::bind_group flare_composite_bind_group{};
    };

    bloom_pass::bloom_pass(gpu::device& device, uint32_t width, uint32_t height) : m_device(&device)
    {
        auto& gpu = *m_device;

        // Degenerate backbuffer (no settings, zero-sized window): leave
        // the pass disabled so the scene target flows straight through to
        // tonemap untouched.
        if (width == 0 || height == 0)
        {
            return;
        }

        // -- Shaders --------------------------------------------------
        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_threshold_shader =
            gpu::create_library_shader_module(gpu, "passes/bloom_threshold.hlsl", gpu::shader_stage::fragment);
        m_blur_shader = gpu::create_library_shader_module(gpu, "passes/bloom_blur.hlsl", gpu::shader_stage::fragment);
        m_composite_shader =
            gpu::create_library_shader_module(gpu, "passes/bloom_composite.hlsl", gpu::shader_stage::fragment);
        m_flare_shader = gpu::create_library_shader_module(gpu, "passes/lens_flare.hlsl", gpu::shader_stage::fragment);

        // -- Fullscreen-triangle vertex buffer ------------------------
        gpu::buffer_descriptor vb_descriptor{};
        vb_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vb_descriptor.usage = gpu::buffer_usage_vertex;
        vb_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vb_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vb_descriptor);

        // -- Shared {texture, ubo} layout -----------------------------
        gpu::bind_group_layout_descriptor io_layout{};
        io_layout.entries.push_back({0, gpu::binding_kind::texture});
        io_layout.entries.push_back({1, gpu::binding_kind::uniform_buffer});
        m_io_layout = gpu.create_bind_group_layout(io_layout);

        // -- Fixed-function state shared by the fullscreen stages ------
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

        // Threshold, blur and the lens flare write into a freshly cleared
        // target, so no blending; the composite accumulates each mip, and
        // the flare, on top of the scene already in the target, so it
        // blends additively.
        gpu::blend_state opaque_blend{};
        opaque_blend.enabled = false;

        gpu::blend_state additive_blend{};
        additive_blend.enabled = true;
        additive_blend.src = gpu::blend_factor::one;
        additive_blend.dst = gpu::blend_factor::one;
        additive_blend.op = gpu::blend_op::add;

        auto make_pipeline = [&](gpu::shader_module fragment, const gpu::blend_state& blend)
        {
            gpu::pipeline_descriptor descriptor{};
            descriptor.vertex_shader = m_vertex_shader;
            descriptor.fragment_shader = fragment;
            descriptor.vertex_buffers.push_back(vertex_layout);
            descriptor.depth = depth;
            descriptor.blend = blend;
            descriptor.rasterizer = rasterizer;
            descriptor.bind_group_layouts.push_back(m_io_layout);
            // Every bloom draw renders into an rgba16f image without depth:
            // a mip of the chain or the HDR scene colour.
            descriptor.attachments = {gpu::attachment_formats::single_color(gpu::texture_format::rgba16_float)};
            return gpu.create_pipeline(descriptor);
        };

        m_threshold_pipeline = make_pipeline(m_threshold_shader, opaque_blend);
        m_blur_pipeline = make_pipeline(m_blur_shader, opaque_blend);
        m_composite_pipeline = make_pipeline(m_composite_shader, additive_blend);
        m_flare_pipeline = make_pipeline(m_flare_shader, opaque_blend);

        // -- Threshold params, bright pass target + blur pyramid ------
        // Per view, over the view's transients, built by prepare().

        m_enabled = true;
    }

    gpu::buffer bloom_pass::create_params_ubo(const std::array<float, 4>& values) const
    {
        auto& gpu = *m_device;
        gpu::buffer_descriptor descriptor{};
        descriptor.size = params_ubo_size;
        descriptor.usage = gpu::buffer_usage_uniform | gpu::buffer_usage_copy_dst;
        descriptor.hint = gpu::buffer_usage_hint::static_data;
        descriptor.initial_data = values.data();
        return gpu.create_buffer(descriptor);
    }

    gpu::bind_group bloom_pass::create_bind_group(gpu::texture input, gpu::buffer ubo) const
    {
        auto& gpu = *m_device;
        gpu::bind_group_descriptor descriptor{};
        descriptor.layout = m_io_layout;

        gpu::binding_value texture_slot{};
        texture_slot.binding = 0;
        texture_slot.kind = gpu::binding_kind::texture;
        texture_slot.texture_value = input;
        descriptor.entries.push_back(texture_slot);

        gpu::binding_value ubo_slot{};
        ubo_slot.binding = 1;
        ubo_slot.kind = gpu::binding_kind::uniform_buffer;
        ubo_slot.buffer_value = ubo;
        descriptor.entries.push_back(ubo_slot);

        return gpu.create_bind_group(descriptor);
    }

    void bloom_pass::create_pyramid(view_state& state)
    {
        // The bright pass's half-resolution output is the input to mip 0.
        const uint32_t base_width = state.bright.width();

        // -- Blur pyramid ---------------------------------------------
        // Per-level weights fall off linearly toward the coarser mips and
        // are normalised so they sum to the view's settings.strength (whatever was
        // last applied, or its compiled-in default the first time this
        // runs): the wide, blurry low-frequency levels contribute less
        // than the tight bright core.
        float weight_total = 0.0f;
        for (uint32_t i = 0; i < bloom_mip_count; ++i)
        {
            weight_total += static_cast<float>(bloom_mip_count - i);
        }

        for (uint32_t i = 0; i < bloom_mip_count; ++i)
        {
            view_state::bloom_level& level = state.levels[i];
            level.width = level.horizontal.width();
            level.height = level.horizontal.height();

            // Horizontal blur samples the previous level's fully blurred
            // mip (or the bright pass for level 0); the per-tap step is
            // that source's texel width, so a smaller target downsamples
            // as it blurs.
            const gpu::texture horizontal_input =
                (i == 0) ? state.bright.texture() : state.levels[i - 1].vertical.texture();
            const uint32_t source_width = (i == 0) ? base_width : state.levels[i - 1].width;
            level.blur_horizontal_ubo = create_params_ubo({1.0f / static_cast<float>(source_width), 0.0f, 0.0f, 0.0f});
            level.blur_horizontal_bind_group = create_bind_group(horizontal_input, level.blur_horizontal_ubo);

            // Vertical blur samples the horizontal result at this level's
            // own resolution.
            level.blur_vertical_ubo = create_params_ubo({0.0f, 1.0f / static_cast<float>(level.height), 0.0f, 0.0f});
            level.blur_vertical_bind_group = create_bind_group(level.horizontal.texture(), level.blur_vertical_ubo);

            const float weight = state.settings.strength * static_cast<float>(bloom_mip_count - i) / weight_total;
            level.weight_ubo = create_params_ubo({weight, 0.0f, 0.0f, 0.0f});
            level.composite_bind_group = create_bind_group(level.vertical.texture(), level.weight_ubo);
        }
    }

    void bloom_pass::create_flare(view_state& state, const lens_flare_block& block, float strength) const
    {
        auto& gpu = *m_device;
        gpu::buffer_descriptor descriptor{};
        descriptor.size = sizeof(lens_flare_block);
        descriptor.usage = gpu::buffer_usage_uniform | gpu::buffer_usage_copy_dst;
        descriptor.hint = gpu::buffer_usage_hint::static_data;
        descriptor.initial_data = &block;
        state.flare_ubo = gpu.create_buffer(descriptor);
        state.flare_block = block;
        state.flare_strength_ubo = create_params_ubo({strength, 0.0f, 0.0f, 0.0f});
        state.flare_strength = strength;
    }

    void bloom_pass::create_flare_bind_groups(view_state& state) const
    {
        state.flare_bind_group =
            create_bind_group(state.levels[flare_source_level].vertical.texture(), state.flare_ubo);
        state.flare_composite_bind_group =
            create_bind_group(state.levels[flare_target_level].horizontal.texture(), state.flare_strength_ubo);
    }

    void bloom_pass::write_threshold_ubo(view_state& state, float threshold, float knee)
    {
        auto& gpu = *m_device;
        const float knee_width = threshold * knee;
        const std::array<float, 4> bytes = {
            threshold, knee_width, 2.0f * knee_width, 1.0f / (4.0f * knee_width + bloom_epsilon)};
        gpu.write_buffer(state.threshold_ubo, bytes.data(), params_ubo_size, 0);
    }

    void bloom_pass::write_weights(view_state& state, float strength)
    {
        auto& gpu = *m_device;
        float weight_total = 0.0f;
        for (uint32_t i = 0; i < bloom_mip_count; ++i)
        {
            weight_total += static_cast<float>(bloom_mip_count - i);
        }
        for (uint32_t i = 0; i < bloom_mip_count; ++i)
        {
            const float weight = strength * static_cast<float>(bloom_mip_count - i) / weight_total;
            const std::array<float, 4> bytes = {weight, 0.0f, 0.0f, 0.0f};
            gpu.write_buffer(state.levels[i].weight_ubo, bytes.data(), params_ubo_size, 0);
        }
    }

    void bloom_pass::declare_io(pass_io_builder& io) const
    {
        io.read(frame_resources::scene_color, gpu::resource_state::shader_read);
        io.write(frame_resources::scene_color);
        io.create(bright_transient, level_desc(0));
        for (uint32_t i = 0; i < bloom_mip_count; ++i)
        {
            io.create(horizontal_transients[i], level_desc(i));
            io.create(vertical_transients[i], level_desc(i));
        }
    }

    bool bloom_pass::follow_pyramid(view_state& state, const transient_pool& transients)
    {
        auto& gpu = *m_device;
        bool changed = state.bright.follow(gpu, transients, bright_transient);
        bool complete = state.bright.target().valid();
        for (uint32_t i = 0; i < bloom_mip_count; ++i)
        {
            view_state::bloom_level& level = state.levels[i];
            changed = level.horizontal.follow(gpu, transients, horizontal_transients[i]) || changed;
            changed = level.vertical.follow(gpu, transients, vertical_transients[i]) || changed;
            complete = complete && level.horizontal.target().valid() && level.vertical.target().valid();
        }
        if (!complete)
        {
            state.release_pyramid();
            return false;
        }
        // Nothing outside this pass samples the pyramid, and every bind
        // group that does is rebuilt here. The releases are safe mid-frame:
        // the device retires them once no command buffer uses them.
        if (changed || !state.levels[0].composite_bind_group.valid())
        {
            state.release_pyramid();
            create_pyramid(state);
        }
        return true;
    }

    bloom_pass::~bloom_pass()
    {
        auto& gpu = *m_device;

        // The views' pyramids and threshold resources go with the views;
        // then the pipelines.
        if (m_flare_pipeline.valid())
        {
            gpu.destroy(m_flare_pipeline);
            m_flare_pipeline = {};
        }
        if (m_composite_pipeline.valid())
        {
            gpu.destroy(m_composite_pipeline);
            m_composite_pipeline = {};
        }
        if (m_blur_pipeline.valid())
        {
            gpu.destroy(m_blur_pipeline);
            m_blur_pipeline = {};
        }
        if (m_threshold_pipeline.valid())
        {
            gpu.destroy(m_threshold_pipeline);
            m_threshold_pipeline = {};
        }
        if (m_io_layout.valid())
        {
            gpu.destroy(m_io_layout);
            m_io_layout = {};
        }
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
            m_vertex_buffer = {};
        }
        if (m_flare_shader.valid())
        {
            gpu.destroy(m_flare_shader);
            m_flare_shader = {};
        }
        if (m_composite_shader.valid())
        {
            gpu.destroy(m_composite_shader);
            m_composite_shader = {};
        }
        if (m_blur_shader.valid())
        {
            gpu.destroy(m_blur_shader);
            m_blur_shader = {};
        }
        if (m_threshold_shader.valid())
        {
            gpu.destroy(m_threshold_shader);
            m_threshold_shader = {};
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
            m_vertex_shader = {};
        }
    }

    void bloom_pass::prepare(const frame_context& ctx)
    {
        // Bloom and the lens flare share the bright pass and the pyramid,
        // and either runs them. With neither (bloom_settings::enabled off
        // and no camera asking for a flare) the pass draws nothing rather
        // than leaving the pass list: the HDR scene colour it would have
        // brightened just flows through untouched to tonemap, exactly like
        // the degenerate-backbuffer case.
        m_draw_bloom = ctx.post.bloom.enabled;
        m_draw_flare = ctx.active_camera != nullptr && lens_flare_active(ctx.post, ctx.active_camera->lens);
        m_draws = m_enabled && (m_draw_bloom || m_draw_flare);
        if (!m_draws)
        {
            return;
        }
        view_state& state = ctx.view_state<view_state>(this, *m_device);
        if (!state.threshold_ubo.valid())
        {
            // Size-independent, so baked once per view from the settings it
            // starts with (the struct's compiled-in defaults); rewritten in
            // place on a runtime change below.
            const float knee = state.settings.threshold * state.settings.knee;
            state.threshold_ubo =
                create_params_ubo({state.settings.threshold, knee, 2.0f * knee, 1.0f / (4.0f * knee + bloom_epsilon)});
        }
        // The bright-pass target and the pyramid are the view's transients;
        // a change to them rebuilds the pyramid's bind groups with the UBOs
        // baked from the view's settings.
        if (!follow_pyramid(state, *ctx.transients))
        {
            m_draws = false;
            return;
        }

        // Rewrite only the UBO(s) a changed field affects; a caller that
        // never touches frame_context::post leaves every comparison here
        // false forever.
        if (ctx.post.bloom.threshold != state.settings.threshold || ctx.post.bloom.knee != state.settings.knee)
        {
            write_threshold_ubo(state, ctx.post.bloom.threshold, ctx.post.bloom.knee);
            state.settings.threshold = ctx.post.bloom.threshold;
            state.settings.knee = ctx.post.bloom.knee;
        }
        if (ctx.post.bloom.strength != state.settings.strength)
        {
            write_weights(state, ctx.post.bloom.strength);
            state.settings.strength = ctx.post.bloom.strength;
        }

        // The lens flare's block follows the post settings and the image's
        // shape, its strength the camera's lens; each is rewritten only
        // when it changed, and its bind groups follow the pyramid's.
        if (m_draw_flare)
        {
            auto& gpu = *m_device;
            const lens_flare_block block =
                make_lens_flare_block(ctx.post.lens_flare, ctx.output_width, ctx.output_height);
            const float strength = lens_flare_strength(ctx.active_camera->lens);
            if (!state.flare_ubo.valid())
            {
                create_flare(state, block, strength);
            }
            if (block != state.flare_block)
            {
                gpu.write_buffer(state.flare_ubo, &block, sizeof(block), 0);
                state.flare_block = block;
            }
            if (strength != state.flare_strength)
            {
                const std::array<float, 4> bytes = {strength, 0.0f, 0.0f, 0.0f};
                gpu.write_buffer(state.flare_strength_ubo, bytes.data(), params_ubo_size, 0);
                state.flare_strength = strength;
            }
            if (!state.flare_bind_group.valid())
            {
                create_flare_bind_groups(state);
            }
        }

        // Bind the view's HDR image for the bright pass: the scene colour,
        // or motion blur's output while that runs (it republishes
        // frame_resources::scene_color). The handle only changes when a
        // target is recreated (a resize) or motion blur is toggled, so
        // compare against the one the bind group was built with and
        // rebuild on change — the view's first frame included.
        const color_target hdr = ctx.resources->get(frame_resources::scene_color);
        m_target = hdr.target;
        if (hdr.texture != state.bound_scene_color || !state.threshold_bind_group.valid())
        {
            state.release_threshold_bind_group();
            state.threshold_bind_group = create_bind_group(hdr.texture, state.threshold_ubo);
            state.bound_scene_color = hdr.texture;
        }
        m_view = &state;
    }

    void bloom_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draws)
        {
            return;
        }

        // Draws a single fullscreen triangle into the currently open pass.
        auto draw_fullscreen =
            [&](gpu::render_pass_encoder* pass_encoder, gpu::pipeline pipeline, gpu::bind_group bind_group)
        {
            pass_encoder->set_pipeline(pipeline);
            pass_encoder->set_bind_group(0, bind_group);
            pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
            pass_encoder->draw(3);
        };

        // 1. Bright pass: scene colour → half-res threshold target.
        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_view->bright.target();
            descriptor.color[0].load = gpu::load_op::clear;
            descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
            descriptor.use_depth = false;

            auto pass_encoder = encoder.begin_render_pass(descriptor);
            draw_fullscreen(pass_encoder.get(), m_threshold_pipeline, m_view->threshold_bind_group);
            pass_encoder->end();
        }

        // 2. Separable Gaussian down the pyramid: horizontal then vertical
        //    per level. begin_render_pass defaults the viewport to each
        //    target's own extent, so the smaller mips downsample for free.
        for (const auto& level : m_view->levels)
        {
            {
                gpu::render_pass_descriptor descriptor{};
                descriptor.target = level.horizontal.target();
                descriptor.color[0].load = gpu::load_op::clear;
                descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
                descriptor.use_depth = false;

                auto pass_encoder = encoder.begin_render_pass(descriptor);
                draw_fullscreen(pass_encoder.get(), m_blur_pipeline, level.blur_horizontal_bind_group);
                pass_encoder->end();
            }
            {
                gpu::render_pass_descriptor descriptor{};
                descriptor.target = level.vertical.target();
                descriptor.color[0].load = gpu::load_op::clear;
                descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
                descriptor.use_depth = false;

                auto pass_encoder = encoder.begin_render_pass(descriptor);
                draw_fullscreen(pass_encoder.get(), m_blur_pipeline, level.blur_vertical_bind_group);
                pass_encoder->end();
            }
        }

        // 3. The lens flare, gathered from a level's blurred highlights into
        //    the first level's horizontal target, which the pyramid is done
        //    with, so the flare needs no memory of its own.
        if (m_draw_flare)
        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_view->levels[flare_target_level].horizontal.target();
            descriptor.color[0].load = gpu::load_op::clear;
            descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
            descriptor.use_depth = false;

            auto pass_encoder = encoder.begin_render_pass(descriptor);
            draw_fullscreen(pass_encoder.get(), m_flare_pipeline, m_view->flare_bind_group);
            pass_encoder->end();
        }

        // 4. Additively composite every blurred mip, while bloom runs, and
        //    the flare, while it does, back into the HDR image they were
        //    extracted from. Loading (not clearing) preserves the scene the
        //    tonemap pass will read; linear sampling upscales each to full
        //    resolution as it is composited.
        {
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_target;
            descriptor.color[0].load = gpu::load_op::load;
            descriptor.use_depth = false;

            auto pass_encoder = encoder.begin_render_pass(descriptor);
            pass_encoder->set_pipeline(m_composite_pipeline);
            if (m_draw_bloom)
            {
                for (const auto& level : m_view->levels)
                {
                    pass_encoder->set_bind_group(0, level.composite_bind_group);
                    pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
                    pass_encoder->draw(3);
                }
            }
            if (m_draw_flare)
            {
                pass_encoder->set_bind_group(0, m_view->flare_composite_bind_group);
                pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
                pass_encoder->draw(3);
            }
            pass_encoder->end();
        }
    }
} // namespace rendering_engine
