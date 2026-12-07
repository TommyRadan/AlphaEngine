// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/local_shadow_pass.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

#include <core/profiler.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/passes/gpu_culling.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace
{
    namespace math = core::math;

    // A spot light's view: the vertical FOV is twice the light's outer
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

    // The far plane for a light's views: its range, or the default when it
    // has no cutoff. Nothing beyond the range receives the light, so
    // nothing beyond it needs a shadow, and the depth precision is spent
    // on the volume the light reaches. Never closer than the near plane.
    float far_plane(const rendering_engine::light_proxy& light)
    {
        const float far = light.range > 0.0f ? light.range : default_light_far;
        return far > light_near ? far : default_light_far;
    }

    constexpr uint32_t light_frame_binding = 0;

    // One culling view per tile.
    static_assert(rendering_engine::max_local_shadow_tiles <= rendering_engine::max_cull_views,
                  "every tile of a view fits one cull plan");

    // The field of view of a cube face rendered into a tile of @p size
    // texels with @p guard texels round the face proper: a 90-degree face
    // spans size - 2 * guard texels, so the view's half-angle tangent is
    // size / (size - 2 * guard).
    float face_fov(uint32_t size, uint32_t guard)
    {
        const float inner = static_cast<float>(size > 4 * guard ? size - 2 * guard : size / 2);
        return 2.0f * std::atan(static_cast<float>(size) / inner);
    }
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
            descriptor.size = static_cast<size_t>(max_local_shadow_tiles) * sizeof(gpu_shadow_tile);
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
        shadow_tile_cache cache;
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
        m_point_tile_size = std::clamp(settings.point_tile_size, m_min_tile_size, m_atlas_size);
        m_max_spot_lights = std::min(settings.max_shadowed_spot_lights, shadow_settings::max_spot_shadow_count);
        m_max_point_lights = std::min(settings.max_shadowed_point_lights, shadow_settings::max_point_shadow_count);
        m_max_area_lights = std::min(settings.max_shadowed_area_lights, shadow_settings::max_area_shadow_count);
        m_area_penumbra = settings.area_penumbra;
        m_cache_tiles = settings.cache_static_tiles;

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
        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/shadow.hlsl", gpu::shader_stage::vertex);

        // Light-frame layout (slot 0): a tile's light block
        // (shadow_light_block), uploaded every frame and bound by offset.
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
        light_slot.size = sizeof(shadow_light_block);
        light_bind_group_descriptor.entries.push_back(light_slot);
        m_light_bind_group = gpu.create_bind_group(light_bind_group_descriptor);

        // Depth tested and written, with the rasteriser's slope-scaled
        // depth bias pushing each caster's stored depth away from the light
        // in proportion to its slope, so grazing faces do not self-shadow;
        // the lit shader's receiver-side bias stays on top of it for the
        // PCF kernel. A spot light's tile draws both faces of every
        // triangle, so single-sided geometry such as a ground plane still
        // occludes; a point light's tiles draw the faces turned toward the
        // light, so a light inside a closed mesh (the emissive bulb it
        // stands for) is not shadowed by it everywhere. Both assume
        // outward, counter-clockwise winding.
        gpu::depth_bias_state depth_bias{};
        depth_bias.enabled = true;
        depth_bias.constant = shadow_depth_bias_constant;
        depth_bias.slope = std::max(settings.slope_bias, 0.0f);

        gpu::rasterizer_state rasterizer{};
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;
        rasterizer.cull = gpu::cull_mode::none;
        create_pipelines(m_spot_pipelines, rasterizer, depth_bias);
        rasterizer.cull = gpu::cull_mode::back;
        create_pipelines(m_point_pipelines, rasterizer, depth_bias);

        // The tile clear: the fullscreen triangle, no groups, the far depth
        // written over whatever the tile held.
        gpu::buffer_descriptor clear_vertices{};
        clear_vertices.size = fullscreen_triangle_vertices.size() * sizeof(float);
        clear_vertices.usage = gpu::buffer_usage_vertex;
        clear_vertices.hint = gpu::buffer_usage_hint::static_data;
        clear_vertices.initial_data = fullscreen_triangle_vertices.data();
        m_clear_vertices = gpu.create_buffer(clear_vertices);
        gpu::vertex_buffer_layout clear_layout{};
        clear_layout.stride = sizeof(float) * 2;
        clear_layout.attributes.push_back({0, 2, gpu::scalar_type::float32, 0});
        m_clear_shader = gpu::create_library_shader_module(gpu, "passes/shadow_clear.hlsl", gpu::shader_stage::vertex);
        gpu::pipeline_descriptor clear_descriptor{};
        clear_descriptor.vertex_shader = m_clear_shader;
        clear_descriptor.vertex_buffers.push_back(clear_layout);
        clear_descriptor.depth.test_enabled = true;
        clear_descriptor.depth.write_enabled = true;
        clear_descriptor.depth.compare = gpu::compare_function::always;
        clear_descriptor.blend.enabled = false;
        clear_descriptor.rasterizer.cull = gpu::cull_mode::none;
        clear_descriptor.rasterizer.front = gpu::front_face::counter_clockwise;
        clear_descriptor.rasterizer.polygon = gpu::polygon_mode::fill;
        clear_descriptor.attachments = {gpu::attachment_formats::depth_only(gpu::texture_format::depth32_float)};
        m_clear_pipeline = gpu.create_pipeline(clear_descriptor);
    }

    void local_shadow_pass::create_pipelines(caster_pipelines& out,
                                             const gpu::rasterizer_state& rasterizer,
                                             const gpu::depth_bias_state& depth_bias)
    {
        // Depth-only opaque draw: position-only vertex stream (offset 0 of
        // every mesh's vertex record), depth tested and written, no blend.
        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = 0;
        vertex_layout.attributes.push_back({0, 3, gpu::scalar_type::float32, 0});

        gpu::depth_state depth{};
        depth.test_enabled = true;
        depth.write_enabled = true;
        depth.compare = gpu::compare_function::less;

        gpu::blend_state blend{};
        blend.enabled = false;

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
        out.single = m_device->create_pipeline(pipeline_descriptor);

        out.instanced = create_instanced_shadow_pipeline(
            *m_device, m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
        out.skinned = create_skinned_shadow_pipeline(
            *m_device, m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
        out.alpha_tested =
            make_alpha_tested_shadow_pipeline(m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
    }

    void local_shadow_pass::destroy_pipelines(caster_pipelines& pipelines)
    {
        destroy_instanced_shadow_pipeline(*m_device, pipelines.instanced);
        destroy_skinned_shadow_pipeline(*m_device, pipelines.skinned);
        destroy_alpha_tested_shadow_pipeline(*m_device, pipelines.alpha_tested);
        if (pipelines.single.valid())
        {
            m_device->destroy(pipelines.single);
            pipelines.single = {};
        }
    }

    local_shadow_pass::~local_shadow_pass()
    {
        auto& gpu = *m_device;
        destroy_pipelines(m_spot_pipelines);
        destroy_pipelines(m_point_pipelines);
        if (m_clear_pipeline.valid())
        {
            gpu.destroy(m_clear_pipeline);
            m_clear_pipeline = {};
        }
        if (m_clear_shader.valid())
        {
            gpu.destroy(m_clear_shader);
            m_clear_shader = {};
        }
        if (m_clear_vertices.valid())
        {
            gpu.destroy(m_clear_vertices);
            m_clear_vertices = {};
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

    void local_shadow_pass::add_tile(const shadow_atlas_tile& tile,
                                     const core::math::mat4& view_projection,
                                     float far_plane,
                                     caster_pipelines& pipelines,
                                     const frame_context& ctx)
    {
        const float texel = 1.0f / static_cast<float>(m_atlas_size);

        tile_view view{};
        view.tile = tile;
        view.view_projection = view_projection;
        view.frustum = math::frustum::from_view_projection(view_projection);
        const shadow_light_block block = make_shadow_light_block(view_projection, ctx);
        view.light_offset = gpu::upload(*m_device, &block, sizeof(block)).dynamic_offset();
        view.pipelines = &pipelines;

        gpu_shadow_tile entry{};
        entry.view_projection = view_projection;
        entry.rect[0] = static_cast<float>(tile.x) * texel;
        entry.rect[1] = static_cast<float>(tile.y) * texel;
        entry.rect[2] = static_cast<float>(tile.size) * texel;
        entry.rect[3] = entry.rect[2];
        entry.params[0] = shadow_bias;
        entry.params[1] = texel;
        entry.params[2] = far_plane;
        entry.params[3] = light_near;

        m_tile_entries.push_back(entry);
        m_tiles.push_back(view);
    }

    void local_shadow_pass::prepare(const frame_context& ctx)
    {
        view_state& state =
            ctx.view_state<view_state>(this, *m_device, m_use_gpu_culling, m_atlas_size, m_min_tile_size);
        m_culling = &state.culling;
        auto& gpu = *m_device;
        m_culled = 0;
        m_tiles.clear();
        m_tile_entries.clear();
        m_items.clear();
        m_item_bounds.clear();
        m_item_bounded.clear();
        m_item_clusters.clear();
        m_item_changed.clear();
        m_item_proxies.clear();
        m_culling->begin();
        m_tile_kept.clear();
        m_tile_view.clear();
        m_tiles_kept = 0;
        state.light_count = 0;
        state.unshadowed = 0;

        // The atlas holds this view's tiles only when this view drew into it
        // last; otherwise none of them can be kept.
        if (m_atlas_writer != &state || !m_cache_tiles)
        {
            state.cache.invalidate();
        }
        m_atlas_writer = &state;

        // The view's shadow-casting point, spot and area lights, the most
        // relevant first, up to the count the settings allow of each kind: a
        // spot light asks for one tile, a point light for six and an area
        // light for five or six (area_shadow_face_count), whose edge halves
        // with the light's rank among the lights of its kind.
        m_requests.clear();
        std::vector<const local_shadow_caster*>& casters = m_casters;
        casters.clear();
        const uint32_t point_count =
            ctx.selected_lights != nullptr ? static_cast<uint32_t>(ctx.selected_lights->point.size()) : 0u;
        const uint32_t spot_count =
            ctx.selected_lights != nullptr ? static_cast<uint32_t>(ctx.selected_lights->spot.size()) : 0u;
        if (ctx.selected_lights != nullptr)
        {
            uint32_t spots = 0;
            uint32_t points = 0;
            uint32_t areas = 0;
            for (const local_shadow_caster& caster : ctx.selected_lights->shadow_casters)
            {
                const light_type type = caster.light->type;
                const bool point = type == light_type::point;
                const bool area = is_area_light(type);
                uint32_t& rank = point ? points : area ? areas : spots;
                if (rank >= (point ? m_max_point_lights : area ? m_max_area_lights : m_max_spot_lights))
                {
                    ++state.unshadowed;
                    continue;
                }
                const uint32_t base = point || area ? m_point_tile_size : m_spot_tile_size;
                const uint32_t tiles = point  ? static_cast<uint32_t>(point_shadow_face_count)
                                       : area ? area_shadow_face_count(*caster.light)
                                              : 1u;
                m_requests.push_back({caster.key, tiles, shadow_atlas_tile_size(base, rank, m_min_tile_size)});
                casters.push_back(&caster);
                ++rank;
            }
        }
        state.assignment.assign(m_requests, m_grants);

        // Each light with tiles: its views, their tile entries and their
        // culling views, in the order the lights were ranked.
        for (std::size_t i = 0; i < casters.size(); ++i)
        {
            const shadow_atlas_grant& grant = m_grants[i];
            if (!grant.valid())
            {
                ++state.unshadowed;
                continue;
            }
            const light_proxy& light = *casters[i]->light;
            const float far = far_plane(light);
            const auto first_tile = static_cast<int32_t>(m_tile_entries.size());
            if (light.type == light_type::point)
            {
                // Six faces a little wider than 90 degrees, so each face
                // proper sits point_face_guard texels inside its tile.
                const math::mat4 projection =
                    math::perspective(face_fov(grant.tile_size, point_face_guard), 1.0f, light_near, far);
                const std::array<shadow_cube_face, point_shadow_face_count> faces = point_shadow_faces();
                for (int face = 0; face < point_shadow_face_count; ++face)
                {
                    const shadow_cube_face& basis = faces[static_cast<std::size_t>(face)];
                    const math::mat4 view = math::look_at(light.position, light.position + basis.dir, basis.up);
                    add_tile(
                        grant.tiles[static_cast<std::size_t>(face)], projection * view, far, m_point_pipelines, ctx);
                }
                state.lights[state.light_count++] = {casters[i]->index, first_tile};
                continue;
            }
            if (is_area_light(light.type))
            {
                // A point light's cube from the light's centre, a tube's on
                // the world axes and a rect's or a disc's in its own frame,
                // without the face behind a one-sided one.
                const math::mat4 projection =
                    math::perspective(face_fov(grant.tile_size, point_face_guard), 1.0f, light_near, far);
                const std::array<shadow_cube_face, point_shadow_face_count> bases = area_shadow_faces(light);
                const uint32_t faces = area_shadow_face_count(light);
                uint32_t tile = 0;
                for (uint32_t face = 0; face < static_cast<uint32_t>(point_shadow_face_count); ++face)
                {
                    if (faces < static_cast<uint32_t>(point_shadow_face_count) && face == 1)
                    {
                        continue;
                    }
                    const shadow_cube_face& basis = bases[face];
                    const math::mat4 view = math::look_at(light.position, light.position + basis.dir, basis.up);
                    add_tile(grant.tiles[tile++], projection * view, far, m_point_pipelines, ctx);
                }
                const float penumbra = m_area_penumbra ? area_light_size(light) : 0.0f;
                state.lights[state.light_count++] = {
                    point_count + spot_count + casters[i]->index, first_tile, penumbra};
                continue;
            }

            // A spot light's view: the vertical FOV twice the outer cone
            // half-angle, clamped away from the degenerate edges, the basis
            // on the engine up axis, which reference_up swaps for a
            // horizontal one when the light points straight up or down.
            const math::vec3 dir = math::normalize(light.direction);
            const math::vec3 up = math::reference_up(dir);
            const float outer = std::clamp(light.outer_angle, min_outer_angle, max_outer_angle);
            const math::mat4 view = math::look_at(light.position, light.position + dir, up);
            const math::mat4 projection = math::perspective(outer * 2.0f, 1.0f, light_near, far);
            add_tile(grant.tiles[0], projection * view, far, m_spot_pipelines, ctx);
            state.lights[state.light_count++] = {point_count + casters[i]->index, first_tile};
        }

        if (!m_tile_entries.empty())
        {
            gpu.write_buffer(state.tiles, m_tile_entries.data(), m_tile_entries.size() * sizeof(gpu_shadow_tile));
        }
        if (m_tiles.empty())
        {
            state.cache.end_frame();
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
                m_item_clusters.push_back(
                    {draw.cluster_buffer, draw.first_cluster, draw.cluster_count, draw.world, draw.world_scale});
                m_item_changed.push_back(draw.changed ? 1 : 0);
                m_item_proxies.push_back(draw.proxy_index);
                prepare_alpha_tested_shadow_pipeline(*m_device, m_spot_pipelines.alpha_tested, draw.item);
                prepare_alpha_tested_shadow_pipeline(*m_device, m_point_pipelines.alpha_tested, draw.item);
            }
        }

        // Cull every gathered caster against each tile's frustum: only the
        // casters whose bounds touch it can rasterize into the tile, so
        // each tile draws those alone, in order, as one culling view. A
        // tile whose view and casters are what it last drew keeps its depth
        // and draws nothing.
        if (m_tile_items.size() < m_tiles.size())
        {
            m_tile_items.resize(m_tiles.size());
        }
        m_tile_kept.assign(m_tiles.size(), 0);
        m_tile_view.assign(m_tiles.size(), 0);
        m_drawn_view_projections.clear();
        for (std::size_t t = 0; t < m_tiles.size(); ++t)
        {
            std::vector<uint32_t>& reaching = m_tile_items[t];
            reaching.clear();
            uint64_t signature = shadow_signature_seed;
            bool changed = false;
            for (std::size_t i = 0; i < m_items.size(); ++i)
            {
                if (m_item_bounded[i] != 0 && !m_tiles[t].frustum.intersects(m_item_bounds[i]))
                {
                    ++m_culled;
                    continue;
                }
                reaching.push_back(static_cast<uint32_t>(i));
                signature = shadow_caster_signature(signature, caster_words(i));
                changed = changed || m_item_changed[i] != 0;
            }
            if (m_cache_tiles && state.cache.keep(m_tiles[t].tile, m_tiles[t].view_projection, signature, changed))
            {
                m_tile_kept[t] = 1;
                ++m_tiles_kept;
                continue;
            }
            m_tile_view[t] = static_cast<uint32_t>(m_drawn_view_projections.size());
            m_drawn_view_projections.push_back(m_tiles[t].view_projection);
            m_culling->add_view(
                m_items, reaching, m_item_bounds, m_item_bounded, &m_tiles[t].pipelines->alpha_tested, m_item_clusters);
        }
        state.cache.end_frame();
        m_culling->upload(m_drawn_view_projections, shadow_lod_eye(ctx));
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
        published.tiles_kept = m_tiles_kept;
        published.tiles_rendered = static_cast<uint32_t>(m_tiles.size()) - m_tiles_kept;
        ctx.resources->publish(frame_resources::local_shadows, published);
    }

    std::array<uint64_t, 6> local_shadow_pass::caster_words(std::size_t item) const noexcept
    {
        // What names the depth a caster draws: its proxy and record, the
        // geometry it draws from (buffers, ranges, instances), its
        // material, which picks the pipeline and an alpha test, and its
        // winding.
        const draw_item& draw = m_items[item];
        return {(static_cast<uint64_t>(m_item_proxies[item]) << 32) | draw.draw_index,
                draw.vertex_buffer.id ^ (draw.index_buffer.id << 1),
                (static_cast<uint64_t>(draw.first_index) << 32) | static_cast<uint32_t>(draw.vertex_offset),
                (static_cast<uint64_t>(draw.index_count) << 32) | draw.vertex_count,
                draw.instance_buffer.id ^ (static_cast<uint64_t>(draw.instance_count) << 40),
                static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(draw.mat)) ^
                    (draw.mirrored ? 1ull << 63 : 0ull)};
    }

    void local_shadow_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        // The atlas is cleared as a whole when no tile keeps its depth (and
        // on frames without a shadowed light, which then hold no tile);
        // otherwise it is loaded and every tile drawn is cleared on its own,
        // so the kept ones stay as they were.
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        descriptor.use_depth = true;
        descriptor.depth.load = m_tiles_kept == 0 ? gpu::load_op::clear : gpu::load_op::load;
        descriptor.depth.clear_depth = 1.0f;

        if (m_tiles.size() > m_tiles_kept)
        {
            m_culling->cull(encoder);
        }
        auto pass_encoder = encoder.begin_render_pass(descriptor);

        for (std::size_t t = 0; t < m_tiles.size(); ++t)
        {
            if (m_tile_kept[t] != 0)
            {
                continue;
            }
            const tile_view& tile = m_tiles[t];
            const auto x = static_cast<int>(tile.tile.x);
            const auto y = static_cast<int>(tile.tile.y);
            const auto size = static_cast<int>(tile.tile.size);
            pass_encoder->set_viewport(x, y, size, size);
            if (m_tiles_kept != 0)
            {
                pass_encoder->set_pipeline(m_clear_pipeline);
                pass_encoder->set_vertex_buffer(0, m_clear_vertices, 0, 0);
                pass_encoder->draw(3);
            }

            const caster_pipelines& pipelines = *tile.pipelines;
            shadow_caster_dispatch dispatch(*pass_encoder,
                                            pipelines.single,
                                            pipelines.instanced.pipeline,
                                            pipelines.skinned.pipeline,
                                            m_light_bind_group,
                                            tile.light_offset,
                                            &pipelines.alpha_tested);
            if (m_culling->active())
            {
                m_culling->draw_view(dispatch, m_items, m_tile_view[t]);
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
