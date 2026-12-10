// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/variable_rate_shading_pass.hpp>

#include <array>

#include <core/log.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/view_resources.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    constexpr std::size_t params_size = rendering_engine::vrs_param_floats * sizeof(float);
    constexpr std::size_t overlay_params_size = 4 * sizeof(float);

    gpu::bind_group_layout_entry compute_entry(uint32_t binding, gpu::binding_kind kind)
    {
        gpu::bind_group_layout_entry entry{binding, kind};
        entry.stages = gpu::shader_stages_compute;
        if (kind == gpu::binding_kind::uniform_buffer)
        {
            entry.has_dynamic_offset = true;
        }
        if (kind == gpu::binding_kind::texture)
        {
            // Read texel by texel, through no sampler.
            entry.own_sampler = false;
        }
        return entry;
    }

    gpu::binding_value texture_slot(uint32_t binding, gpu::texture texture)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::texture;
        value.texture_value = texture;
        return value;
    }
} // namespace

namespace rendering_engine
{
    // What the pass keeps for one view: the buffer the rates are ORed into,
    // the image they are copied into, the group over the inputs it was built
    // with, and whether the image holds a classification of this size; on a
    // rate-map device, in place of the image, the frame slots' read-back
    // buffers, the map built last with its physical target, mapping and
    // resolve group, and what a new map replaced, until the next frame.
    struct variable_rate_shading_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& device) : device(&device) {}

        ~view_state() override
        {
            release();
            retire_rate_map();
            destroy_retired();
            for (readback_slot& slot : readback)
            {
                if (slot.buffer.valid())
                {
                    device->destroy(slot.buffer);
                }
            }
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
            if (image.valid())
            {
                device->destroy(image);
                image = {};
            }
            if (rates.valid())
            {
                device->destroy(rates);
                rates = {};
            }
            bound_color = {};
            bound_motion = {};
            width = 0;
            height = 0;
            tiles_x = 0;
            tiles_y = 0;
            classified = false;
        }

        // Moves the map's target, mapping and group to the retired list:
        // the scene pass may have taken them for the frame being recorded.
        void retire_rate_map()
        {
            if (resolve_group.valid())
            {
                retired_groups.push_back(resolve_group);
                resolve_group = {};
            }
            if (physical.valid())
            {
                retired_targets.push_back(physical);
                physical = {};
            }
            if (mapping.valid())
            {
                retired_buffers.push_back(mapping);
                mapping = {};
            }
            map = {};
        }

        void destroy_retired()
        {
            for (const gpu::bind_group retired : retired_groups)
            {
                device->destroy(retired);
            }
            for (const gpu::render_target retired : retired_targets)
            {
                device->destroy(retired);
            }
            for (const gpu::buffer retired : retired_buffers)
            {
                device->destroy(retired);
            }
            retired_groups.clear();
            retired_targets.clear();
            retired_buffers.clear();
        }

        // Builds what the scene pass draws @p next through: the map's
        // physical target, the mapping of the screen onto it and the
        // resolve's group over both. False, with no map kept, where the
        // device refuses the map or a resource could not be made.
        bool adopt_rate_map(const variable_rate_shading_pass& owner, const gpu::rasterization_rate_map& next)
        {
            retire_rate_map();
            gpu::rasterization_rate_layout layout;
            if (!device->map_rasterization_rate(next, layout) || layout.physical_width == 0 ||
                layout.physical_height == 0)
            {
                return false;
            }
            const std::vector<float> table = pack_rate_map_mapping(layout);
            gpu::buffer_descriptor mapping_descriptor{};
            mapping_descriptor.size = table.size() * sizeof(float);
            mapping_descriptor.usage = gpu::buffer_usage_storage;
            mapping_descriptor.hint = gpu::buffer_usage_hint::static_data;
            mapping_descriptor.initial_data = table.data();
            mapping = device->create_buffer(mapping_descriptor);

            gpu::render_target_descriptor target_descriptor{};
            target_descriptor.color = {{view_scene_color_format}};
            target_descriptor.width = layout.physical_width;
            target_descriptor.height = layout.physical_height;
            target_descriptor.with_depth = true;
            target_descriptor.depth.format = view_scene_depth_format;
            physical = device->create_render_target(target_descriptor);
            if (!mapping.valid() || !physical.valid())
            {
                retire_rate_map();
                return false;
            }

            gpu::bind_group_descriptor group_descriptor{};
            group_descriptor.layout = owner.m_resolve_layout;
            group_descriptor.entries.push_back(texture_slot(0, device->render_target_color_texture(physical)));
            group_descriptor.entries.push_back(texture_slot(1, device->render_target_depth_texture(physical)));
            gpu::binding_value mapping_slot{};
            mapping_slot.binding = 2;
            mapping_slot.kind = gpu::binding_kind::storage_buffer;
            mapping_slot.buffer_value = mapping;
            group_descriptor.entries.push_back(mapping_slot);
            resolve_group = device->create_bind_group(group_descriptor);
            if (!resolve_group.valid())
            {
                retire_rate_map();
                return false;
            }
            map = next;
            return true;
        }

        bool build(const variable_rate_shading_pass& owner,
                   gpu::texture color,
                   gpu::texture motion,
                   uint32_t view_width,
                   uint32_t view_height)
        {
            const bool resized = view_width != width || view_height != height || !image.valid();
            if (group.valid())
            {
                device->destroy(group);
                group = {};
            }
            if (resized)
            {
                release();
                tiles_x = gpu::shading_rate_image_extent(view_width, owner.m_tile);
                tiles_y = gpu::shading_rate_image_extent(view_height, owner.m_tile);

                gpu::buffer_descriptor buffer_descriptor{};
                buffer_descriptor.size = static_cast<size_t>(vrs_rate_words(tiles_x * tiles_y)) * sizeof(uint32_t);
                buffer_descriptor.usage =
                    gpu::buffer_usage_storage | gpu::buffer_usage_copy_src | gpu::buffer_usage_copy_dst;
                buffer_descriptor.hint = gpu::buffer_usage_hint::static_data;
                rates = device->create_buffer(buffer_descriptor);

                // On a rate-map device the image is the way the rates reach
                // the read-back buffer, a texel a byte as the buffer packs
                // them.
                gpu::texture_descriptor image_descriptor{};
                image_descriptor.format = gpu::texture_format::r8_uint;
                image_descriptor.width = tiles_x;
                image_descriptor.height = tiles_y;
                image_descriptor.min_filter = gpu::filter_mode::nearest;
                image_descriptor.mag_filter = gpu::filter_mode::nearest;
                image_descriptor.usage =
                    gpu::texture_usage_sampled | gpu::texture_usage_copy_dst |
                    (owner.m_rate_maps ? gpu::texture_usage_copy_src : gpu::texture_usage_shading_rate);
                image = device->create_texture(image_descriptor);
                if (!rates.valid() || !image.valid())
                {
                    LOG_ERR("variable-rate shading: could not create the rate image of a %ux%u view",
                            view_width,
                            view_height);
                    release();
                    return false;
                }
                device->set_debug_name(image, "shading rate image");
            }

            gpu::bind_group_descriptor group_descriptor{};
            group_descriptor.layout = owner.m_layout;
            gpu::binding_value params{};
            params.binding = 0;
            params.kind = gpu::binding_kind::uniform_buffer;
            params.buffer_value = device->upload_buffer();
            params.size = params_size;
            group_descriptor.entries.push_back(params);
            group_descriptor.entries.push_back(texture_slot(1, color));
            group_descriptor.entries.push_back(texture_slot(2, motion));
            gpu::binding_value rates_slot{};
            rates_slot.binding = 3;
            rates_slot.kind = gpu::binding_kind::storage_buffer;
            rates_slot.buffer_value = rates;
            group_descriptor.entries.push_back(rates_slot);
            group = device->create_bind_group(group_descriptor);
            if (!group.valid())
            {
                release();
                return false;
            }
            bound_color = color;
            bound_motion = motion;
            width = view_width;
            height = view_height;
            return true;
        }

        gpu::device* device;
        gpu::buffer rates{};
        gpu::texture image{};
        gpu::bind_group group{};
        gpu::texture bound_color{};
        gpu::texture bound_motion{};
        uint32_t width{0};
        uint32_t height{0};
        uint32_t tiles_x{0};
        uint32_t tiles_y{0};
        // The image holds this size's classification, from a frame recorded
        // before the one reading it.
        bool classified{false};

        // A frame slot's copy of the rates, and the view size it holds.
        struct readback_slot
        {
            gpu::buffer buffer{};
            uint32_t width{0};
            uint32_t height{0};
            bool written{false};
        };
        std::vector<readback_slot> readback;
        gpu::rasterization_rate_map map;
        gpu::render_target physical{};
        gpu::buffer mapping{};
        gpu::bind_group resolve_group{};
        std::vector<gpu::bind_group> retired_groups;
        std::vector<gpu::render_target> retired_targets;
        std::vector<gpu::buffer> retired_buffers;
    };

    variable_rate_shading_pass::variable_rate_shading_pass(gpu::device& device, const vrs_classification& settings)
        : m_device(&device), m_settings(settings)
    {
        auto& gpu = *m_device;
        const gpu::device_features& features = gpu.features();
        const gpu::texture_usage rate_usage = gpu.format_support(gpu::texture_format::r8_uint);
        const bool rate_image = features.shading_rate_image && features.shading_rate_tile_size != 0 &&
                                (rate_usage & gpu::texture_usage_shading_rate) != 0u &&
                                (rate_usage & gpu::texture_usage_copy_dst) != 0u;
        // A rate map takes any rate along each axis, the 4x ones included.
        m_rate_maps = !rate_image && features.rasterization_rate_map &&
                      (rate_usage & gpu::texture_usage_copy_src) != 0u &&
                      (rate_usage & gpu::texture_usage_copy_dst) != 0u;
        m_tile = rate_image ? features.shading_rate_tile_size : vrs_rate_map_tile;
        m_settings.allow_4x4 = m_settings.allow_4x4 && (m_rate_maps || features.shading_rate_4x4);
        if (!features.compute || (!rate_image && !m_rate_maps))
        {
            return;
        }

        gpu::shader_module_descriptor shader_descriptor{};
        shader_descriptor.stage = gpu::shader_stage::compute;
        shader_descriptor.code = gpu::compile_library_shader(
            "passes/variable_rate_shading.hlsl", gpu::shader_stage::compute, {}, gpu.shader_code_target());
        m_shader = gpu.create_shader_module(shader_descriptor);

        gpu::bind_group_layout_descriptor layout_descriptor{};
        layout_descriptor.entries = {compute_entry(0, gpu::binding_kind::uniform_buffer),
                                     compute_entry(1, gpu::binding_kind::texture),
                                     compute_entry(2, gpu::binding_kind::texture),
                                     compute_entry(3, gpu::binding_kind::storage_buffer)};
        m_layout = gpu.create_bind_group_layout(layout_descriptor);

        gpu::compute_pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.compute_shader = m_shader;
        pipeline_descriptor.bind_group_layouts.push_back(m_layout);
        m_pipeline = gpu.create_compute_pipeline(pipeline_descriptor);

        // No motion: one texel of zero, for a frame without motion vectors.
        const std::array<uint16_t, 2> still{0, 0};
        gpu::texture_descriptor still_descriptor{};
        still_descriptor.format = gpu::texture_format::rg16_float;
        still_descriptor.width = 1;
        still_descriptor.height = 1;
        m_still = gpu.create_texture(still_descriptor);
        if (m_still.valid())
        {
            gpu.write_texture(m_still, still.data(), sizeof(still));
        }

        m_supported = m_pipeline.valid() && m_still.valid() && (!m_rate_maps || create_resolve());
    }

    bool variable_rate_shading_pass::create_resolve()
    {
        auto& gpu = *m_device;
        m_resolve_vertex = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_resolve_fragment = gpu::create_library_shader_module(
            gpu, "passes/rasterization_rate_resolve.hlsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vertex_descriptor{};
        vertex_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vertex_descriptor.usage = gpu::buffer_usage_vertex;
        vertex_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vertex_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_resolve_vertices = gpu.create_buffer(vertex_descriptor);

        gpu::bind_group_layout_descriptor layout{};
        for (const uint32_t binding : {0u, 1u})
        {
            // Read texel by texel, through no sampler.
            gpu::bind_group_layout_entry texture{binding, gpu::binding_kind::texture};
            texture.stages = gpu::shader_stages_fragment;
            texture.own_sampler = false;
            layout.entries.push_back(texture);
        }
        gpu::bind_group_layout_entry mapping{2, gpu::binding_kind::storage_buffer};
        mapping.stages = gpu::shader_stages_fragment;
        layout.entries.push_back(mapping);
        m_resolve_layout = gpu.create_bind_group_layout(layout);

        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = sizeof(float) * 2;
        vertex_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});

        // Every pixel written, its depth the physical texel's.
        gpu::depth_state depth{};
        depth.test_enabled = true;
        depth.write_enabled = true;
        depth.compare = gpu::compare_function::always;

        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        gpu::render_target_descriptor scene{};
        scene.color = {{view_scene_color_format}};
        scene.with_depth = true;
        scene.depth.format = view_scene_depth_format;

        gpu::pipeline_descriptor descriptor{};
        descriptor.vertex_shader = m_resolve_vertex;
        descriptor.fragment_shader = m_resolve_fragment;
        descriptor.vertex_buffers.push_back(vertex_layout);
        descriptor.depth = depth;
        descriptor.rasterizer = rasterizer;
        descriptor.bind_group_layouts.push_back(m_resolve_layout);
        descriptor.attachments = {gpu::attachment_formats::of(scene, true)};
        m_resolve_pipeline = gpu.create_pipeline(descriptor);
        return m_resolve_pipeline.valid() && m_resolve_vertices.valid();
    }

    variable_rate_shading_pass::~variable_rate_shading_pass()
    {
        auto& gpu = *m_device;
        if (m_resolve_pipeline.valid())
        {
            gpu.destroy(m_resolve_pipeline);
        }
        if (m_resolve_layout.valid())
        {
            gpu.destroy(m_resolve_layout);
        }
        if (m_resolve_vertices.valid())
        {
            gpu.destroy(m_resolve_vertices);
        }
        if (m_resolve_fragment.valid())
        {
            gpu.destroy(m_resolve_fragment);
        }
        if (m_resolve_vertex.valid())
        {
            gpu.destroy(m_resolve_vertex);
        }
        if (m_still.valid())
        {
            gpu.destroy(m_still);
        }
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

    void variable_rate_shading_pass::prepare(const frame_context& ctx)
    {
        m_runs = false;
        m_state = nullptr;
        const color_target* scene_color = ctx.resources->find(frame_resources::scene_color);
        if (!m_supported || ctx.active_camera == nullptr || scene_color == nullptr || !scene_color->texture.valid() ||
            ctx.viewport_width == 0 || ctx.viewport_height == 0)
        {
            return;
        }
        const gpu::texture* velocity = ctx.resources->find(frame_resources::velocity);
        const bool has_motion = velocity != nullptr && velocity->valid();
        const gpu::texture motion = has_motion ? *velocity : m_still;

        view_state& state = ctx.view_state<view_state>(this, *m_device);
        if (m_rate_maps)
        {
            update_rate_map(state, ctx.viewport_width, ctx.viewport_height);
        }
        if ((scene_color->texture != state.bound_color || motion != state.bound_motion ||
             state.width != ctx.viewport_width || state.height != ctx.viewport_height || !state.group.valid()) &&
            !state.build(*this, scene_color->texture, motion, ctx.viewport_width, ctx.viewport_height))
        {
            return;
        }
        const auto params = pack_vrs_params(m_tile, ctx.viewport_width, ctx.viewport_height, m_settings, has_motion);
        m_params_offset = gpu::upload(*m_device, params.data(), params_size).dynamic_offset();
        m_state = &state;
        m_runs = true;
    }

    void variable_rate_shading_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_runs || m_state == nullptr)
        {
            return;
        }
        view_state& state = *m_state;
        const size_t words = static_cast<size_t>(vrs_rate_words(state.tiles_x * state.tiles_y));
        encoder.clear_buffer(state.rates, 0, words * sizeof(uint32_t), 0);
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_pipeline);
        pass->set_bind_group(0, state.group, {&m_params_offset, 1});
        pass->dispatch(state.tiles_x, state.tiles_y, 1);
        pass->end();
        gpu::texture_copy_region region{};
        region.width = state.tiles_x;
        region.height = state.tiles_y;
        encoder.copy_buffer_to_texture(state.rates, 0, state.image, region);
        if (m_rate_maps)
        {
            // Read back when this frame slot comes round again
            // (update_rate_map): a byte a texel, as the rate buffer packs
            // them, padded to whole words.
            auto& gpu = *m_device;
            view_state::readback_slot& slot = state.readback[gpu.frame_slot()];
            const size_t bytes = words * sizeof(uint32_t);
            if (!slot.buffer.valid() || slot.width != state.width || slot.height != state.height)
            {
                if (slot.buffer.valid())
                {
                    gpu.destroy(slot.buffer);
                }
                gpu::buffer_descriptor descriptor{};
                descriptor.size = bytes;
                descriptor.usage = gpu::buffer_usage_copy_dst;
                descriptor.hint = gpu::buffer_usage_hint::stream_data;
                slot.buffer = gpu.create_buffer(descriptor);
                gpu.set_debug_name(slot.buffer, "shading rate readback");
            }
            if (slot.buffer.valid())
            {
                encoder.copy_texture_to_buffer(state.image, region, slot.buffer, 0);
                slot.width = state.width;
                slot.height = state.height;
                slot.written = true;
            }
        }
        state.classified = true;
    }

    void variable_rate_shading_pass::update_rate_map(view_state& state, uint32_t view_width, uint32_t view_height)
    {
        auto& gpu = *m_device;
        // What a map replaced the frame before is no longer the scene pass's.
        state.destroy_retired();
        if (state.readback.size() < gpu.frames_in_flight())
        {
            state.readback.resize(gpu.frames_in_flight());
        }
        if (state.map.screen_width != view_width || state.map.screen_height != view_height)
        {
            state.retire_rate_map();
        }
        // The frame that last used this slot has finished (the device waited
        // for it as it began this frame): its copy of the rates is back.
        view_state::readback_slot& slot = state.readback[gpu.frame_slot()];
        if (!slot.written || slot.width != view_width || slot.height != view_height)
        {
            return;
        }
        slot.written = false;
        const uint32_t tiles_x = gpu::shading_rate_image_extent(view_width, m_tile);
        const uint32_t tiles_y = gpu::shading_rate_image_extent(view_height, m_tile);
        m_readback_words.assign(vrs_rate_words(tiles_x * tiles_y), 0u);
        if (!gpu.read_buffer(slot.buffer, m_readback_words.data(), m_readback_words.size() * sizeof(uint32_t)))
        {
            return;
        }
        const gpu::rasterization_rate_map next =
            vrs_rasterization_rate_map(m_readback_words, tiles_x, tiles_y, view_width, view_height);
        if (next != state.map && !state.adopt_rate_map(*this, next))
        {
            LOG_TRC("variable-rate shading: the %ux%u view's rate map could not be built", view_width, view_height);
        }
    }

    bool variable_rate_shading_pass::rate_mapped(const frame_context& ctx, rate_mapped_scene& scene) const
    {
        if (!m_supported || !m_rate_maps || ctx.view_states == nullptr)
        {
            return false;
        }
        const view_state* state = ctx.view_states->find<view_state>(this);
        if (state == nullptr || !state->physical.valid() || !state->resolve_group.valid() ||
            state->map.screen_width != ctx.viewport_width || state->map.screen_height != ctx.viewport_height)
        {
            return false;
        }
        scene.map = state->map;
        scene.target = state->physical;
        scene.resolve_group = state->resolve_group;
        return true;
    }

    void variable_rate_shading_pass::record_rate_map_resolve(gpu::command_encoder& encoder,
                                                             const rate_mapped_scene& scene,
                                                             gpu::render_target destination) const
    {
        if (!m_resolve_pipeline.valid() || !scene.valid())
        {
            return;
        }
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = destination;
        descriptor.color[0].load = gpu::load_op::dont_care;
        descriptor.use_depth = true;
        descriptor.depth.load = gpu::load_op::dont_care;
        auto pass_encoder = encoder.begin_render_pass(descriptor);
        pass_encoder->set_pipeline(m_resolve_pipeline);
        pass_encoder->set_bind_group(0, scene.resolve_group);
        pass_encoder->set_vertex_buffer(0, m_resolve_vertices, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }

    const variable_rate_shading_pass::view_state*
    variable_rate_shading_pass::current_state(const frame_context& ctx) const
    {
        if (!m_supported || ctx.view_states == nullptr)
        {
            return nullptr;
        }
        const view_state* state = ctx.view_states->find<view_state>(this);
        if (state == nullptr || !state->classified || state->width != ctx.viewport_width ||
            state->height != ctx.viewport_height)
        {
            return nullptr;
        }
        return state;
    }

    gpu::texture variable_rate_shading_pass::rate_image(const frame_context& ctx) const
    {
        // A rate-map device's image only carries the rates to the read-back.
        const view_state* state = current_state(ctx);
        return state != nullptr && !m_rate_maps ? state->image : gpu::texture{};
    }

    gpu::buffer variable_rate_shading_pass::rate_buffer(const frame_context& ctx, uint32_t& tiles_x) const
    {
        const view_state* state = current_state(ctx);
        tiles_x = state != nullptr ? state->tiles_x : 0u;
        return state != nullptr ? state->rates : gpu::buffer{};
    }

    namespace
    {
        // The overlay's group for one view, over the classification's buffer.
        struct overlay_view_state final : pass_view_state
        {
            explicit overlay_view_state(gpu::device& device) : device(&device) {}

            ~overlay_view_state() override
            {
                if (group.valid())
                {
                    device->destroy(group);
                }
            }

            overlay_view_state(const overlay_view_state&) = delete;
            overlay_view_state& operator=(const overlay_view_state&) = delete;

            gpu::device* device;
            gpu::bind_group group{};
            gpu::buffer bound{};
        };
    } // namespace

    variable_rate_shading_overlay_pass::variable_rate_shading_overlay_pass(gpu::device& device,
                                                                           const variable_rate_shading_pass& rates)
        : m_device(&device), m_rates(&rates), m_tile(rates.tile())
    {
        if (!rates.supported())
        {
            return;
        }
        auto& gpu = *m_device;
        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/fullscreen.hlsl", gpu::shader_stage::vertex);
        m_fragment_shader = gpu::create_library_shader_module(
            gpu, "passes/variable_rate_shading_overlay.hlsl", gpu::shader_stage::fragment);

        gpu::buffer_descriptor vertex_descriptor{};
        vertex_descriptor.size = fullscreen_triangle_vertices.size() * sizeof(float);
        vertex_descriptor.usage = gpu::buffer_usage_vertex;
        vertex_descriptor.hint = gpu::buffer_usage_hint::static_data;
        vertex_descriptor.initial_data = fullscreen_triangle_vertices.data();
        m_vertex_buffer = gpu.create_buffer(vertex_descriptor);

        gpu::bind_group_layout_descriptor layout{};
        gpu::bind_group_layout_entry params{0, gpu::binding_kind::uniform_buffer};
        params.has_dynamic_offset = true;
        layout.entries.push_back(params);
        layout.entries.push_back({1, gpu::binding_kind::storage_buffer});
        m_layout = gpu.create_bind_group_layout(layout);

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

        // Over the tonemapped image by the overlay's alpha; the target's
        // alpha stays as the tonemap wrote it.
        gpu::blend_state blend{};
        blend.enabled = true;
        blend.src = gpu::blend_factor::src_alpha;
        blend.dst = gpu::blend_factor::one_minus_src_alpha;
        blend.op = gpu::blend_op::add;
        blend.write_mask = gpu::color_write_red | gpu::color_write_green | gpu::color_write_blue;

        gpu::pipeline_descriptor descriptor{};
        descriptor.vertex_shader = m_vertex_shader;
        descriptor.fragment_shader = m_fragment_shader;
        descriptor.vertex_buffers.push_back(vertex_layout);
        descriptor.depth = depth;
        descriptor.blend = blend;
        descriptor.rasterizer = rasterizer;
        descriptor.bind_group_layouts.push_back(m_layout);
        descriptor.attachments = {gpu::attachment_formats::single_color(view_ldr_color_format),
                                  gpu::attachment_formats::single_color(view_hdr_ldr_color_format)};
        m_pipeline = gpu.create_pipeline(descriptor);
    }

    variable_rate_shading_overlay_pass::~variable_rate_shading_overlay_pass()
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
        if (m_vertex_buffer.valid())
        {
            gpu.destroy(m_vertex_buffer);
        }
        if (m_fragment_shader.valid())
        {
            gpu.destroy(m_fragment_shader);
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
        }
    }

    void variable_rate_shading_overlay_pass::prepare(const frame_context& ctx)
    {
        m_draws = false;
        uint32_t tiles_x = 0;
        const gpu::buffer rates = m_rates->rate_buffer(ctx, tiles_x);
        const color_target* ldr = ctx.resources->find(frame_resources::ldr_color);
        if (!m_pipeline.valid() || !rates.valid() || ldr == nullptr || ctx.active_camera == nullptr)
        {
            return;
        }
        auto& gpu = *m_device;
        overlay_view_state& state = ctx.view_state<overlay_view_state>(this, gpu);
        if (state.bound != rates || !state.group.valid())
        {
            if (state.group.valid())
            {
                gpu.destroy(state.group);
                state.group = {};
            }
            gpu::bind_group_descriptor group{};
            group.layout = m_layout;
            gpu::binding_value params{};
            params.binding = 0;
            params.kind = gpu::binding_kind::uniform_buffer;
            params.buffer_value = gpu.upload_buffer();
            params.size = overlay_params_size;
            group.entries.push_back(params);
            gpu::binding_value rates_slot{};
            rates_slot.binding = 1;
            rates_slot.kind = gpu::binding_kind::storage_buffer;
            rates_slot.buffer_value = rates;
            group.entries.push_back(rates_slot);
            state.group = gpu.create_bind_group(group);
            state.bound = rates;
        }
        if (!state.group.valid())
        {
            return;
        }
        const std::array<float, 4> params{static_cast<float>(m_tile),
                                          static_cast<float>(ctx.viewport_width),
                                          static_cast<float>(ctx.viewport_height),
                                          static_cast<float>(tiles_x)};
        m_params_offset = gpu::upload(gpu, params.data(), overlay_params_size).dynamic_offset();
        m_group = state.group;
        m_target = ldr->target;
        m_draws = true;
    }

    void variable_rate_shading_overlay_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (!m_draws)
        {
            return;
        }
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        descriptor.color[0].load = gpu::load_op::load;
        descriptor.use_depth = false;
        auto pass_encoder = encoder.begin_render_pass(descriptor);
        pass_encoder->set_pipeline(m_pipeline);
        pass_encoder->set_bind_group(0, m_group, {&m_params_offset, 1});
        pass_encoder->set_vertex_buffer(0, m_vertex_buffer, 0, 0);
        pass_encoder->draw(3);
        pass_encoder->end();
    }
} // namespace rendering_engine
