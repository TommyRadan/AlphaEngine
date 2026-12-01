// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/local_shadow_pass.hpp>

#include <algorithm>
#include <bit>

#include <core/profiler.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace
{
    namespace math = core::math;

    // A spot light's frustum: the vertical FOV is twice the light's outer
    // cone half-angle, so its tile exactly covers the cone and no texels
    // are spent outside it. Clamped away from the edges (a cone must be
    // narrower than a hemisphere for a perspective projection to make
    // sense) so a misconfigured light cannot hand look_at/perspective a
    // degenerate frustum.
    constexpr float min_outer_angle = 0.01f;
    constexpr float max_outer_angle = 1.55334303f; // just under 89 degrees

    constexpr float light_near = 0.1f;
    constexpr float default_light_far = 20.0f;
    constexpr float shadow_bias = 0.0025f;

    // Constant term of the depth-only pipeline's rasteriser depth bias,
    // matching shadow_pass: one resolvable depth step. The slope term is
    // rendering_engine::shadow_settings::slope_bias times the caster's depth slope,
    // lifting grazing casters clear of their own samples without
    // detaching contact shadows.
    constexpr float shadow_depth_bias_constant = 1.0f;

    // The far plane for a light: its range, or the default when it has no
    // cutoff. Never closer than the near plane.
    float far_plane(const rendering_engine::light_proxy& light)
    {
        const float far = light.range > 0.0f ? light.range : default_light_far;
        return far > light_near ? far : default_light_far;
    }

    constexpr uint32_t light_frame_binding = 0;

    // The tiles a view's buffer holds: one per spot light it may shadow.
    constexpr uint32_t max_tiles = rendering_engine::max_local_shadow_lights;
} // namespace

namespace rendering_engine
{
    // What the pass keeps for one view: its tiles, its GPU culling and the
    // buffer of its tiles the lit shaders read.
    struct local_shadow_pass::view_state final : pass_view_state
    {
        view_state(gpu::device& gpu, bool use_gpu_culling, uint32_t atlas_size, uint32_t min_tile_size)
            : device(&gpu), culling(gpu, "local shadow pass", use_gpu_culling)
        {
            assignment.configure(atlas_size, min_tile_size);

            gpu::buffer_descriptor descriptor{};
            descriptor.size = static_cast<size_t>(max_tiles) * sizeof(gpu_shadow_tile);
            descriptor.usage = gpu::buffer_usage_storage;
            descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            tiles = gpu.create_buffer(descriptor);
            gpu.set_debug_name(tiles, "local shadow tiles");
        }

        ~view_state() override
        {
            if (tiles.valid())
            {
                device->destroy(tiles);
            }
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        gpu::device* device;
        shadow_culling culling;
        shadow_atlas_assignment assignment;
        gpu::buffer tiles{};

        // This frame's lights with a tile, for publish().
        uint32_t light_count{0};
        std::array<local_shadow_light, max_local_shadow_lights> lights{};
        uint32_t unshadowed{0};
    };

    local_shadow_pass::local_shadow_pass(gpu::device& device,
                                         const rendering_engine::shadow_settings& settings,
                                         bool use_gpu_culling)
        : m_device(&device), m_use_gpu_culling(use_gpu_culling)
    {
        auto& gpu = *m_device;

        // A power-of-two square, so the tiles' quadtree divides it exactly,
        // within the device's 2D limit.
        uint32_t atlas_size = std::max(settings.atlas_size, 1u);
        if (const uint32_t max_size = gpu.limits().max_texture_size_2d; max_size != 0)
        {
            atlas_size = std::min(atlas_size, max_size);
        }
        m_atlas_size = std::bit_floor(atlas_size);
        m_min_tile_size = std::min(std::bit_floor(std::max(settings.min_tile_size, 1u)), m_atlas_size);
        m_spot_tile_size = std::clamp(settings.spot_tile_size, m_min_tile_size, m_atlas_size);
        m_max_spot_lights = std::min(settings.max_shadowed_spot_lights, max_local_shadow_lights);

        // The atlas, sampled by the lit materials with nearest, clamped
        // sampling (they run their own PCF over raw depth, kept inside each
        // tile), and the depth-only target over it.
        gpu::texture_descriptor atlas_descriptor{};
        atlas_descriptor.dimension = gpu::texture_dimension::d2;
        atlas_descriptor.format = gpu::texture_format::depth32_float;
        atlas_descriptor.width = m_atlas_size;
        atlas_descriptor.height = m_atlas_size;
        atlas_descriptor.usage = gpu::texture_usage_default | gpu::texture_usage_render_attachment;
        atlas_descriptor.min_filter = gpu::filter_mode::nearest;
        atlas_descriptor.mag_filter = gpu::filter_mode::nearest;
        atlas_descriptor.mipmap_filter = gpu::mipmap_mode::none;
        atlas_descriptor.address_u = gpu::address_mode::clamp_edge;
        atlas_descriptor.address_v = gpu::address_mode::clamp_edge;
        atlas_descriptor.address_w = gpu::address_mode::clamp_edge;
        m_atlas = gpu.create_texture(atlas_descriptor);
        gpu.set_debug_name(m_atlas, "local shadow atlas");

        gpu::render_target_descriptor target_descriptor{};
        target_descriptor.width = m_atlas_size;
        target_descriptor.height = m_atlas_size;
        target_descriptor.with_depth = true;
        target_descriptor.depth.texture = m_atlas;
        m_target = gpu.create_render_target(target_descriptor);

        // Vertex stage only: with no colour attachment there is nothing
        // for a fragment stage to write, and the rasteriser writes the
        // depth the lit materials sample.
        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/shadow.vert.glsl", gpu::shader_stage::vertex);

        // Light-frame layout (slot 0): a tile's view-projection block,
        // uploaded every frame and bound by offset.
        gpu::bind_group_layout_entry light_entry{light_frame_binding, gpu::binding_kind::uniform_buffer};
        light_entry.has_dynamic_offset = true;
        gpu::bind_group_layout_descriptor light_layout{};
        light_layout.entries.push_back(light_entry);
        m_light_layout = gpu.create_bind_group_layout(light_layout);
        // The casters' draw records and joint palettes, at slot 1.
        m_draw_layout = gpu.create_bind_group_layout(draw_data_layout_descriptor());

        gpu::bind_group_descriptor light_bind_group_descriptor{};
        light_bind_group_descriptor.layout = m_light_layout;
        gpu::binding_value light_slot{};
        light_slot.binding = light_frame_binding;
        light_slot.kind = gpu::binding_kind::uniform_buffer;
        light_slot.buffer_value = gpu.upload_buffer();
        light_slot.size = sizeof(math::mat4);
        light_bind_group_descriptor.entries.push_back(light_slot);
        m_light_bind_group = gpu.create_bind_group(light_bind_group_descriptor);

        // Depth-only opaque draw: position-only vertex stream (offset 0
        // of every mesh's vertex record), depth tested and written, no
        // blend, no culling so single-sided geometry such as the ground
        // plane still occludes. The rasteriser's slope-scaled depth bias
        // pushes each caster's stored depth away from the light in
        // proportion to its slope, so grazing faces do not self-shadow;
        // the lit shader's receiver-side bias stays on top of it for the
        // PCF kernel.
        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = 0;
        vertex_layout.attributes.push_back({0, 3, gpu::scalar_type::float32, 0});

        gpu::depth_state depth{};
        depth.test_enabled = true;
        depth.write_enabled = true;
        depth.compare = gpu::compare_function::less;

        gpu::blend_state blend{};
        blend.enabled = false;

        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        gpu::depth_bias_state depth_bias{};
        depth_bias.enabled = true;
        depth_bias.constant = shadow_depth_bias_constant;
        depth_bias.slope = std::max(settings.slope_bias, 0.0f);

        gpu::pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.vertex_shader = m_vertex_shader;
        pipeline_descriptor.vertex_buffers.push_back(vertex_layout);
        pipeline_descriptor.depth = depth;
        pipeline_descriptor.blend = blend;
        pipeline_descriptor.rasterizer = rasterizer;
        pipeline_descriptor.depth_bias = depth_bias;
        pipeline_descriptor.bind_group_layouts.push_back(m_light_layout);
        pipeline_descriptor.bind_group_layouts.push_back(m_draw_layout);
        // The casters push their draw index.
        pipeline_descriptor.push_constant_ranges.push_back(per_draw_push_constant_range());
        // It renders the depth32f atlas alone.
        pipeline_descriptor.attachments = {gpu::attachment_formats::depth_only(gpu::texture_format::depth32_float)};
        m_pipeline = gpu.create_pipeline(pipeline_descriptor);

        m_instanced = create_instanced_shadow_pipeline(
            *m_device, m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
        m_skinned = create_skinned_shadow_pipeline(
            *m_device, m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
        m_alpha_tested =
            make_alpha_tested_shadow_pipeline(m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
    }

    local_shadow_pass::~local_shadow_pass()
    {
        auto& gpu = *m_device;
        destroy_instanced_shadow_pipeline(*m_device, m_instanced);
        destroy_skinned_shadow_pipeline(*m_device, m_skinned);
        destroy_alpha_tested_shadow_pipeline(*m_device, m_alpha_tested);
        if (m_pipeline.valid())
        {
            gpu.destroy(m_pipeline);
            m_pipeline = {};
        }
        if (m_light_bind_group.valid())
        {
            gpu.destroy(m_light_bind_group);
            m_light_bind_group = {};
        }
        if (m_draw_layout.valid())
        {
            gpu.destroy(m_draw_layout);
            m_draw_layout = {};
        }
        if (m_light_layout.valid())
        {
            gpu.destroy(m_light_layout);
            m_light_layout = {};
        }
        if (m_vertex_shader.valid())
        {
            gpu.destroy(m_vertex_shader);
            m_vertex_shader = {};
        }
        // The target imports the atlas, so it goes first.
        if (m_target.valid())
        {
            gpu.destroy(m_target);
            m_target = {};
        }
        if (m_atlas.valid())
        {
            gpu.destroy(m_atlas);
            m_atlas = {};
        }
    }

    void local_shadow_pass::set_caster_mask(uint32_t mask) noexcept
    {
        m_caster_mask = mask;
    }

    uint32_t local_shadow_pass::caster_mask() const noexcept
    {
        return m_caster_mask;
    }

    void local_shadow_pass::prepare(const frame_context& ctx)
    {
        view_state& state =
            ctx.view_state<view_state>(this, *m_device, m_use_gpu_culling, m_atlas_size, m_min_tile_size);
        m_culling = &state.culling;
        auto& gpu = *m_device;
        m_culled = 0;
        m_tiles.clear();
        m_view_projections.clear();
        m_tile_entries.clear();
        m_items.clear();
        m_item_bounds.clear();
        m_item_bounded.clear();
        m_culling->begin();
        state.light_count = 0;
        state.unshadowed = 0;

        // The view's shadow-casting spot lights, the most relevant first, up
        // to the count the settings allow; each asks for a tile whose edge
        // halves with its rank.
        m_requests.clear();
        std::vector<const local_shadow_caster*>& casters = m_casters;
        casters.clear();
        const uint32_t point_count =
            ctx.selected_lights != nullptr ? static_cast<uint32_t>(ctx.selected_lights->point.size()) : 0u;
        if (ctx.selected_lights != nullptr)
        {
            for (const local_shadow_caster& caster : ctx.selected_lights->shadow_casters)
            {
                if (caster.light->type != light_type::spot)
                {
                    continue;
                }
                if (casters.size() >= m_max_spot_lights)
                {
                    ++state.unshadowed;
                    continue;
                }
                const auto rank = static_cast<uint32_t>(casters.size());
                m_requests.push_back({caster.key, 1, shadow_atlas_tile_size(m_spot_tile_size, rank, m_min_tile_size)});
                casters.push_back(&caster);
            }
        }
        state.assignment.assign(m_requests, m_grants);

        // Each light with a tile: its view-projection (the vertical FOV
        // twice the outer cone half-angle, clamped away from the degenerate
        // edges, the far plane its range, the basis on the engine up axis,
        // which reference_up swaps for a horizontal one when the light
        // points straight up or down), its tile entry and its culling view.
        const float texel = 1.0f / static_cast<float>(m_atlas_size);
        for (std::size_t i = 0; i < casters.size(); ++i)
        {
            const shadow_atlas_grant& grant = m_grants[i];
            if (!grant.valid())
            {
                ++state.unshadowed;
                continue;
            }
            const light_proxy& light = *casters[i]->light;
            const math::vec3 dir = math::normalize(light.direction);
            const math::vec3 up = math::reference_up(dir);
            const float outer = std::clamp(light.outer_angle, min_outer_angle, max_outer_angle);
            const math::mat4 view = math::look_at(light.position, light.position + dir, up);
            const math::mat4 projection = math::perspective(outer * 2.0f, 1.0f, light_near, far_plane(light));

            tile_view tile{};
            tile.tile = grant.tiles[0];
            tile.view_projection = projection * view;
            tile.frustum = math::frustum::from_view_projection(tile.view_projection);
            tile.light_offset = gpu::upload(gpu, tile.view_projection.data(), sizeof(math::mat4)).dynamic_offset();

            gpu_shadow_tile entry{};
            entry.view_projection = tile.view_projection;
            entry.rect[0] = static_cast<float>(tile.tile.x) * texel;
            entry.rect[1] = static_cast<float>(tile.tile.y) * texel;
            entry.rect[2] = static_cast<float>(tile.tile.size) * texel;
            entry.rect[3] = entry.rect[2];
            entry.params[0] = shadow_bias;
            entry.params[1] = texel;

            state.lights[state.light_count++] = {point_count + casters[i]->index,
                                                 static_cast<int32_t>(m_tile_entries.size())};
            m_tile_entries.push_back(entry);
            m_view_projections.push_back(tile.view_projection);
            m_tiles.push_back(tile);
        }

        if (!m_tile_entries.empty())
        {
            gpu.write_buffer(state.tiles, m_tile_entries.data(), m_tile_entries.size() * sizeof(gpu_shadow_tile));
        }
        if (m_tiles.empty())
        {
            publish(ctx, state);
            return;
        }

        // The world's spatial index marks, split over the job pool, the
        // casters that meet any tile's frustum; an unmarked one misses
        // every tile, so it is culled in each without being gathered.
        {
            PROFILE_SCOPE("local shadow cull");
            const std::vector<tile_view>& tiles = m_tiles;
            ctx.world->spatial_index().query(
                [&tiles](const math::aabb& bounds)
                {
                    return std::any_of(tiles.begin(),
                                       tiles.end(),
                                       [&bounds](const tile_view& tile) { return tile.frustum.intersects(bounds); });
                },
                scene_index_filter{m_caster_mask, true},
                ctx.jobs,
                m_marks);
        }
        for (const mesh_draw& draw : ctx.scene_draws)
        {
            if (!draw.casts_shadow || (draw.layer_mask & m_caster_mask) == 0)
            {
                continue;
            }
            if (draw.bounded && !is_marked(m_marks, draw.proxy_index))
            {
                if (draw.drawable)
                {
                    m_culled += static_cast<uint32_t>(m_tiles.size());
                }
                continue;
            }
            if (draw.drawable)
            {
                m_items.push_back(draw.item);
                m_item_bounds.push_back(draw.bounds);
                m_item_bounded.push_back(draw.bounded ? 1 : 0);
                prepare_alpha_tested_shadow_pipeline(*m_device, m_alpha_tested, draw.item);
            }
        }

        // Cull every gathered caster against each tile's frustum: only the
        // casters whose bounds touch it can rasterize into the tile, so
        // each tile draws those alone, in order, as one culling view.
        if (m_tile_items.size() < m_tiles.size())
        {
            m_tile_items.resize(m_tiles.size());
        }
        for (std::size_t t = 0; t < m_tiles.size(); ++t)
        {
            std::vector<uint32_t>& reaching = m_tile_items[t];
            reaching.clear();
            for (std::size_t i = 0; i < m_items.size(); ++i)
            {
                if (m_item_bounded[i] != 0 && !m_tiles[t].frustum.intersects(m_item_bounds[i]))
                {
                    ++m_culled;
                    continue;
                }
                reaching.push_back(static_cast<uint32_t>(i));
            }
            m_culling->add_view(m_items, reaching, m_item_bounds, m_item_bounded, &m_alpha_tested);
        }
        m_culling->upload(m_view_projections);
        publish(ctx, state);
    }

    void local_shadow_pass::publish(const frame_context& ctx, const view_state& state) const
    {
        // Published every frame, shadowed light or not: the scene pass binds
        // the atlas and the tiles either way, and only the lights listed
        // here look theirs up.
        local_shadow_data published{};
        published.atlas = m_atlas;
        published.tiles = state.tiles;
        published.light_count = state.light_count;
        published.lights = state.lights;
        published.unshadowed = state.unshadowed;
        published.culled = m_culled;
        ctx.resources->publish(frame_resources::local_shadows, published);
    }

    void local_shadow_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        // Always open the pass so the atlas is cleared even on frames
        // without a shadowed light; the lit shaders look a tile up only for
        // a light this frame's prepare gave one.
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        descriptor.use_depth = true;
        descriptor.depth.load = gpu::load_op::clear;
        descriptor.depth.clear_depth = 1.0f;

        if (!m_tiles.empty())
        {
            m_culling->cull(encoder);
        }
        auto pass_encoder = encoder.begin_render_pass(descriptor);

        for (std::size_t t = 0; t < m_tiles.size(); ++t)
        {
            const tile_view& tile = m_tiles[t];
            const auto x = static_cast<int>(tile.tile.x);
            const auto y = static_cast<int>(tile.tile.y);
            const auto size = static_cast<int>(tile.tile.size);
            pass_encoder->set_viewport(x, y, size, size);

            shadow_caster_dispatch dispatch(*pass_encoder,
                                            m_pipeline,
                                            m_instanced.pipeline,
                                            m_skinned.pipeline,
                                            m_light_bind_group,
                                            tile.light_offset,
                                            &m_alpha_tested);
            if (m_culling->active())
            {
                m_culling->draw_view(dispatch, m_items, static_cast<uint32_t>(t));
                continue;
            }
            for (const uint32_t item : m_tile_items[t])
            {
                dispatch.draw(m_items[item]);
            }
        }

        pass_encoder->end();
    }
} // namespace rendering_engine
