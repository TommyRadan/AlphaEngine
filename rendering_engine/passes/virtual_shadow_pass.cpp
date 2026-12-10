// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/virtual_shadow_pass.hpp>

#include <algorithm>
#include <cmath>
#include <memory>

#include <core/math/frustum.hpp>
#include <span>

#include <core/log.hpp>
#include <core/profiler.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/passes/gpu_culling.hpp>
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
#include <rendering_engine/passes/shadow_atlas.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace
{
    namespace math = core::math;

    // The constant term of the casters' rasteriser depth bias, one
    // resolvable depth step, as the cascades take it; the slope term from
    // the settings does the work.
    constexpr float shadow_depth_bias_constant = 1.0f;

    // Binding number of the page's light block in the pipelines' light set.
    constexpr uint32_t light_frame_binding = 0;

    // A local light's views, as the atlas renders them: the near plane, the
    // far plane of a light with no range, the clamps of a spot light's cone
    // and the receiver bias in the view's depth.
    constexpr float light_near = 0.1f;
    constexpr float default_light_far = 20.0f;
    constexpr float min_outer_angle = 0.01f;
    constexpr float max_outer_angle = 1.55334303f;
    constexpr float face_bias = 0.0025f;

    // The rectangle of clipmap coordinates a world box covers seen from the
    // light: min in xy, max in zw.
    math::vec4 light_rect(const rendering_engine::virtual_shadow_clipmap& clipmap, const math::aabb& box)
    {
        math::vec4 rect{INFINITY, INFINITY, -INFINITY, -INFINITY};
        for (int i = 0; i < 8; ++i)
        {
            const math::vec3 corner{(i & 1) != 0 ? box.max.x : box.min.x,
                                    (i & 2) != 0 ? box.max.y : box.min.y,
                                    (i & 4) != 0 ? box.max.z : box.min.z};
            const math::vec2 c = clipmap.clipmap_coordinates(corner);
            rect.x = std::min(rect.x, c.x);
            rect.y = std::min(rect.y, c.y);
            rect.z = std::max(rect.z, c.x);
            rect.w = std::max(rect.w, c.y);
        }
        return rect;
    }
} // namespace

namespace rendering_engine
{
    // What the pass keeps for one view: the buffer of its clipmap and page
    // tables the lit shaders read.
    struct virtual_shadow_pass::view_state final : pass_view_state
    {
        explicit view_state(gpu::device& gpu) : device(&gpu)
        {
            gpu::buffer_descriptor descriptor{};
            descriptor.size = virtual_shadow_buffer_size;
            descriptor.usage = gpu::buffer_usage_storage;
            descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            pages = gpu.create_buffer(descriptor);
            gpu.set_debug_name(pages, "virtual shadow pages");
        }

        ~view_state() override
        {
            if (pages.valid())
            {
                device->destroy(pages);
            }
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        gpu::device* device;
        gpu::buffer pages{};
        // The GPU culling of this frame's pages, a plan of up to
        // max_cull_views pages each, made as the pages need them.
        std::vector<std::unique_ptr<shadow_culling>> cullings;
    };

    virtual_shadow_pass::virtual_shadow_pass(gpu::device& device,
                                             const rendering_engine::shadow_settings& settings,
                                             bool use_gpu_culling)
        : m_device(&device), m_use_gpu_culling(use_gpu_culling),
          m_levels(std::clamp(settings.virtual_levels, 1u, virtual_shadow_max_levels)),
          m_first_extent(std::max(settings.virtual_first_extent, 0.25f)),
          m_depth_range(std::max(settings.virtual_depth_range, 1.0f)),
          m_page_budget(std::max(settings.virtual_page_budget, 1u)), m_bias(std::max(settings.virtual_bias, 0.0f)),
          m_pcf_kernel(std::clamp(settings.pcf_kernel, 1u, rendering_engine::shadow_settings::max_pcf_kernel)),
          m_max_spot_lights(std::min(settings.max_shadowed_spot_lights, shadow_settings::max_spot_shadow_count)),
          m_max_point_lights(std::min(settings.max_shadowed_point_lights, shadow_settings::max_point_shadow_count))
    {
        auto& gpu = *m_device;

        // Whole pages a side, within the device's 2D limit.
        uint32_t pool_size = std::max(settings.virtual_pool_size, virtual_shadow_page_texels);
        if (const uint32_t max_size = gpu.limits().max_texture_size_2d; max_size != 0)
        {
            pool_size = std::min(pool_size, max_size);
        }
        m_pool_size = std::max(pool_size / virtual_shadow_page_texels, 1u) * virtual_shadow_page_texels;
        const uint32_t slots_a_side = m_pool_size / virtual_shadow_page_texels;
        m_cache.reset(slots_a_side * slots_a_side);

        // One layer of a depth array, so it binds where the cascades do and
        // the lit shaders read it through the same comparison sampler.
        gpu::texture_descriptor pool_descriptor{};
        pool_descriptor.dimension = gpu::texture_dimension::d2_array;
        pool_descriptor.format = gpu::texture_format::depth32_float;
        pool_descriptor.width = m_pool_size;
        pool_descriptor.height = m_pool_size;
        pool_descriptor.array_layers = 1;
        pool_descriptor.usage = gpu::texture_usage_default | gpu::texture_usage_render_attachment;
        pool_descriptor.min_filter = gpu::filter_mode::nearest;
        pool_descriptor.mag_filter = gpu::filter_mode::nearest;
        pool_descriptor.mipmap_filter = gpu::mipmap_mode::none;
        pool_descriptor.address_u = gpu::address_mode::clamp_edge;
        pool_descriptor.address_v = gpu::address_mode::clamp_edge;
        pool_descriptor.address_w = gpu::address_mode::clamp_edge;
        m_pool = gpu.create_texture(pool_descriptor);
        gpu.set_debug_name(m_pool, "virtual shadow pool");

        gpu::render_target_descriptor target_descriptor{};
        target_descriptor.width = m_pool_size;
        target_descriptor.height = m_pool_size;
        target_descriptor.with_depth = true;
        target_descriptor.depth.texture = m_pool;
        target_descriptor.depth.layer = 0;
        m_target = gpu.create_render_target(target_descriptor);

        gpu::sampler_descriptor compare_descriptor{};
        compare_descriptor.min_filter = gpu::filter_mode::linear;
        compare_descriptor.mag_filter = gpu::filter_mode::linear;
        compare_descriptor.mipmap = gpu::mipmap_mode::none;
        compare_descriptor.address_u = gpu::address_mode::clamp_edge;
        compare_descriptor.address_v = gpu::address_mode::clamp_edge;
        compare_descriptor.address_w = gpu::address_mode::clamp_edge;
        compare_descriptor.compare_enabled = true;
        compare_descriptor.compare = gpu::compare_function::less_equal;
        m_compare_sampler = gpu.create_sampler(compare_descriptor);

        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/shadow.hlsl", gpu::shader_stage::vertex);

        gpu::bind_group_layout_entry light_entry{light_frame_binding, gpu::binding_kind::uniform_buffer};
        light_entry.has_dynamic_offset = true;
        gpu::bind_group_layout_descriptor light_layout{};
        light_layout.entries.push_back(light_entry);
        m_light_layout = gpu.create_bind_group_layout(light_layout);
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

        // The cascades' and the atlas's caster state: position only, depth
        // tested and written, and the slope-scaled depth bias against acne;
        // both faces drawn for the sun and the spot lights, so single-sided
        // geometry occludes, and the faces turned toward a point light for
        // its cube, so a light inside a closed mesh is not shadowed by it.
        gpu::rasterizer_state rasterizer{};
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        gpu::depth_bias_state depth_bias{};
        depth_bias.enabled = true;
        depth_bias.constant = shadow_depth_bias_constant;
        depth_bias.slope = std::max(settings.slope_bias, 0.0f);

        rasterizer.cull = gpu::cull_mode::none;
        create_pipelines(m_two_sided, rasterizer, depth_bias);
        rasterizer.cull = gpu::cull_mode::back;
        create_pipelines(m_back_culled, rasterizer, depth_bias);

        // The page clear: the fullscreen triangle, no groups, the far depth
        // written over the page's viewport whatever was there.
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

        LOG_INF("Virtual shadow map: %u levels, first %.2f wide, pool %u (%u pages), %u page renders a frame",
                m_levels,
                static_cast<double>(m_first_extent),
                m_pool_size,
                m_cache.slot_count(),
                m_page_budget);
    }

    void virtual_shadow_pass::create_pipelines(caster_pipelines& out,
                                               const gpu::rasterizer_state& rasterizer,
                                               const gpu::depth_bias_state& depth_bias)
    {
        auto& gpu = *m_device;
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
        pipeline_descriptor.push_constant_ranges.push_back(per_draw_push_constant_range());
        pipeline_descriptor.attachments = {gpu::attachment_formats::depth_only(gpu::texture_format::depth32_float)};
        out.single = gpu.create_pipeline(pipeline_descriptor);
        out.instanced =
            create_instanced_shadow_pipeline(gpu, m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
        out.skinned =
            create_skinned_shadow_pipeline(gpu, m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
        out.alpha_tested =
            make_alpha_tested_shadow_pipeline(m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
    }

    void virtual_shadow_pass::destroy_pipelines(caster_pipelines& pipelines)
    {
        auto& gpu = *m_device;
        destroy_instanced_shadow_pipeline(gpu, pipelines.instanced);
        destroy_skinned_shadow_pipeline(gpu, pipelines.skinned);
        destroy_alpha_tested_shadow_pipeline(gpu, pipelines.alpha_tested);
        if (pipelines.single.valid())
        {
            gpu.destroy(pipelines.single);
            pipelines.single = {};
        }
    }

    virtual_shadow_pass::~virtual_shadow_pass()
    {
        auto& gpu = *m_device;
        destroy_pipelines(m_two_sided);
        destroy_pipelines(m_back_culled);
        const auto destroy = [&gpu](auto& handle)
        {
            if (handle.valid())
            {
                gpu.destroy(handle);
                handle = {};
            }
        };
        destroy(m_clear_pipeline);
        destroy(m_clear_shader);
        destroy(m_clear_vertices);
        destroy(m_light_bind_group);
        destroy(m_draw_layout);
        destroy(m_light_layout);
        destroy(m_vertex_shader);
        destroy(m_compare_sampler);
        // The target imports the pool, so it goes first.
        destroy(m_target);
        destroy(m_pool);
    }

    void virtual_shadow_pass::place_faces(const frame_context& ctx)
    {
        m_face_live.fill(false);
        m_local_count = 0;
        if (ctx.selected_lights != nullptr)
        {
            const auto point_count = static_cast<uint32_t>(ctx.selected_lights->point.size());
            uint32_t spots = 0;
            uint32_t points = 0;
            for (const local_shadow_caster& caster : ctx.selected_lights->shadow_casters)
            {
                const light_type type = caster.light->type;
                const bool point = type == light_type::point;
                if (!point && type != light_type::spot)
                {
                    continue;
                }
                uint32_t& rank = point ? points : spots;
                if (rank >= (point ? m_max_point_lights : m_max_spot_lights))
                {
                    continue;
                }
                const uint32_t count = point ? static_cast<uint32_t>(point_shadow_face_count) : 1u;

                // The light's faces from the frame before, or the first run
                // of free slots that holds them.
                auto owner = std::find_if(
                    m_owners.begin(), m_owners.end(), [&caster](const face_owner& o) { return o.key == caster.key; });
                if (owner != m_owners.end() && owner->count != count)
                {
                    for (uint32_t i = 0; i < owner->count; ++i)
                    {
                        m_face_used[owner->first + i] = false;
                        m_cache.invalidate_face(owner->first + i);
                    }
                    m_owners.erase(owner);
                    owner = m_owners.end();
                }
                if (owner == m_owners.end())
                {
                    uint32_t first = virtual_shadow_max_faces;
                    for (uint32_t start = 0; start + count <= virtual_shadow_max_faces; ++start)
                    {
                        bool free = true;
                        for (uint32_t i = 0; i < count && free; ++i)
                        {
                            free = !m_face_used[start + i];
                        }
                        if (free)
                        {
                            first = start;
                            break;
                        }
                    }
                    if (first == virtual_shadow_max_faces)
                    {
                        continue;
                    }
                    for (uint32_t i = 0; i < count; ++i)
                    {
                        m_face_used[first + i] = true;
                        m_cache.invalidate_face(first + i);
                    }
                    m_owners.push_back({caster.key, first, count, 0});
                    owner = m_owners.end() - 1;
                }
                owner->frame = m_frame;
                ++rank;

                // Each face's view, as the atlas renders it: a spot light's
                // cone, a point light's cube faces on the world axes. A face
                // whose view moved renders again.
                const light_proxy& light = *caster.light;
                const float far = light.range > 0.0f && light.range > light_near ? light.range : default_light_far;
                for (uint32_t i = 0; i < count; ++i)
                {
                    virtual_shadow_face face{};
                    face.light_position = light.position;
                    face.near_plane = light_near;
                    face.far_plane = far;
                    face.cube = point;
                    if (point)
                    {
                        const shadow_cube_face basis = point_shadow_faces()[i];
                        face.tan_half_fov = 1.0f;
                        face.view_projection = math::perspective(0.5f * math::pi, 1.0f, light_near, far) *
                                               math::look_at(light.position, light.position + basis.dir, basis.up);
                    }
                    else
                    {
                        const math::vec3 dir = math::normalize(light.direction);
                        const float outer = std::clamp(light.outer_angle, min_outer_angle, max_outer_angle);
                        face.tan_half_fov = std::tan(outer);
                        face.view_projection =
                            math::perspective(outer * 2.0f, 1.0f, light_near, far) *
                            math::look_at(light.position, light.position + dir, math::reference_up(dir));
                    }
                    const uint32_t slot = owner->first + i;
                    if (face.view_projection != m_faces[slot].view_projection)
                    {
                        m_cache.invalidate_face(slot);
                    }
                    m_faces[slot] = face;
                    m_face_live[slot] = true;
                }
                const uint32_t local_index = point ? caster.index : point_count + caster.index;
                m_local_lights[m_local_count++] = {local_index, -2 - static_cast<int32_t>(owner->first)};
            }
        }

        // A light no longer shadowed gives its faces back.
        for (auto owner = m_owners.begin(); owner != m_owners.end();)
        {
            if (owner->frame == m_frame)
            {
                ++owner;
                continue;
            }
            for (uint32_t i = 0; i < owner->count; ++i)
            {
                m_face_used[owner->first + i] = false;
                m_cache.invalidate_face(owner->first + i);
            }
            owner = m_owners.erase(owner);
        }
    }

    void virtual_shadow_pass::invalidate_bounds(const math::aabb& bounds)
    {
        m_cache.invalidate(bounds);
        for (uint32_t slot = 0; slot < virtual_shadow_max_faces; ++slot)
        {
            if (m_face_live[slot])
            {
                m_cache.invalidate_face(slot, m_faces[slot].cover(bounds));
            }
        }
    }

    void virtual_shadow_pass::invalidate_changed_casters(const frame_context& ctx)
    {
        // A caster that changed drops the pages under it where it is now and
        // where it was the frame before; one without bounds drops them all.
        // One that left the scene drops the pages under where it was.
        const uint64_t previous = m_frame - 1;
        bool all = false;
        for (const mesh_draw& draw : ctx.scene_draws)
        {
            if (!draw.casts_shadow)
            {
                continue;
            }
            if (m_seen.size() <= draw.proxy_index)
            {
                m_seen.resize(static_cast<std::size_t>(draw.proxy_index) + 1);
            }
            caster_record& record = m_seen[draw.proxy_index];
            const bool known = record.frame == previous;
            if (draw.changed || !known || record.drawable != draw.drawable || record.bounded != draw.bounded)
            {
                if (!draw.bounded || (known && !record.bounded))
                {
                    all = true;
                }
                else
                {
                    invalidate_bounds(draw.bounds);
                    if (known)
                    {
                        invalidate_bounds(record.bounds);
                    }
                }
            }
            record.frame = m_frame;
            record.bounds = draw.bounds;
            record.bounded = draw.bounded;
            record.drawable = draw.drawable;
        }
        for (caster_record& record : m_seen)
        {
            if (record.frame == previous)
            {
                if (record.bounded)
                {
                    invalidate_bounds(record.bounds);
                }
                else
                {
                    all = true;
                }
                record.frame = 0;
            }
        }
        if (all)
        {
            m_cache.invalidate_all();
        }
    }

    void virtual_shadow_pass::prepare(const frame_context& ctx)
    {
        view_state& state = ctx.view_state<view_state>(this, *m_device);
        auto& gpu = *m_device;
        m_pages.clear();
        m_page_items.clear();
        m_state = &state;
        m_clear_pool = false;
        m_words.assign(std::size_t{virtual_shadow_buffer_rows} * 4, 0u);

        const camera_proxy* camera = ctx.active_camera;
        if (camera == nullptr)
        {
            // An inactive header: the lit shaders read nothing else.
            m_local_count = 0;
            gpu.write_buffer(state.pages, m_words.data(), 4 * sizeof(uint32_t));
            publish(ctx, state);
            return;
        }

        // The pool holds this view's pages only when this view drew into it
        // last, in the same render space.
        if (m_pool_writer != &state || ctx.render_origin != m_pool_origin)
        {
            m_cache.invalidate_all();
            m_seen.clear();
            m_owners.clear();
            m_face_used.fill(false);
        }
        m_pool_writer = &state;
        m_pool_origin = ctx.render_origin;
        ++m_frame;

        const light_proxy* sun = nullptr;
        int32_t light_index = -1;
        if (ctx.selected_lights != nullptr && ctx.selected_lights->directional_shadow_caster >= 0)
        {
            light_index = ctx.selected_lights->directional_shadow_caster;
            sun = ctx.selected_lights->directional[static_cast<std::size_t>(light_index)];
        }
        const math::vec3 camera_position{camera->world.m[12], camera->world.m[13], camera->world.m[14]};
        m_has_sun = sun != nullptr;
        if (m_has_sun)
        {
            m_clipmap = fit_virtual_shadow_clipmap(sun->direction,
                                                   camera_position,
                                                   camera->view,
                                                   camera->projection,
                                                   m_levels,
                                                   m_first_extent,
                                                   m_depth_range);
        }
        m_cache.begin_frame(m_has_sun ? &m_clipmap : nullptr);
        place_faces(ctx);

        // What a screen pixel spans of a unit distance from the camera, from
        // its projection's vertical scale.
        const float vertical_scale = std::abs(camera->projection.m[5]);
        const float rows = static_cast<float>(std::max(ctx.viewport_height, 1u));
        const float pixel_angle = vertical_scale > 0.0f ? 2.0f / (vertical_scale * rows) : 1.0f;

        // The pages the visible receivers need, and the casters' changes.
        {
            PROFILE_SCOPE("virtual shadow requests");
            m_requests.clear();
            m_face_requests.clear();
            for (const mesh_draw& draw : ctx.scene_draws)
            {
                if (!draw.drawable || (draw.layer_mask & camera->culling_mask) == 0)
                {
                    continue;
                }
                if (!draw.bounded)
                {
                    if (m_has_sun)
                    {
                        m_requests.request_footprint(m_clipmap);
                    }
                    continue;
                }
                if (!camera->frustum.intersects(draw.bounds))
                {
                    continue;
                }
                if (m_has_sun)
                {
                    m_requests.request_receiver(m_clipmap, draw.bounds);
                }
                for (uint32_t slot = 0; slot < virtual_shadow_max_faces; ++slot)
                {
                    if (m_face_live[slot])
                    {
                        m_face_requests.request_receiver(
                            slot, m_faces[slot], draw.bounds, camera_position, pixel_angle);
                    }
                }
            }
            invalidate_changed_casters(ctx);
            order_virtual_shadow_requests(
                m_has_sun ? &m_clipmap : nullptr, m_has_sun ? &m_requests : nullptr, &m_face_requests, m_ordered);
            m_cache.allocate(m_ordered, m_page_budget, m_placed);
        }
        // Nothing kept from before: the whole pool is cleared at once.
        m_clear_pool = !m_placed.empty() && m_cache.resident_count() == m_placed.size();

        if (!m_placed.empty())
        {
            PROFILE_SCOPE("virtual shadow casters");
            m_casters.clear();
            m_caster_rects.clear();
            m_caster_bounds.clear();
            m_caster_bounded.clear();
            m_caster_clusters.clear();
            for (const mesh_draw& draw : ctx.scene_draws)
            {
                if (!draw.casts_shadow || !draw.drawable)
                {
                    continue;
                }
                m_casters.push_back(draw.item);
                m_caster_rects.push_back(draw.bounded && m_has_sun ? light_rect(m_clipmap, draw.bounds) : math::vec4{});
                m_caster_bounds.push_back(draw.bounds);
                m_caster_bounded.push_back(draw.bounded ? 1 : 0);
                m_caster_clusters.push_back(
                    {draw.cluster_buffer, draw.first_cluster, draw.cluster_count, draw.world, draw.world_scale});
                prepare_alpha_tested_shadow_pipeline(gpu, m_two_sided.alpha_tested, draw.item);
                prepare_alpha_tested_shadow_pipeline(gpu, m_back_culled.alpha_tested, draw.item);
            }

            const uint32_t slots_a_side = m_pool_size / virtual_shadow_page_texels;
            for (const virtual_shadow_page& page : m_placed)
            {
                page_render render{};
                render.x = (page.slot % slots_a_side) * virtual_shadow_page_texels;
                render.y = (page.slot / slots_a_side) * virtual_shadow_page_texels;
                render.first = m_page_items.size();
                math::mat4 view_projection{1.0f};
                if (page.level < virtual_shadow_local_level)
                {
                    // A page of the sun: the casters whose square overlaps it.
                    const float size = m_clipmap.page_size(page.level);
                    const float x0 = static_cast<float>(page.x) * size;
                    const float y0 = static_cast<float>(page.y) * size;
                    view_projection = m_clipmap.page_view_projection(page.level, page.x, page.y);
                    render.pipelines = &m_two_sided;
                    for (std::size_t i = 0; i < m_casters.size(); ++i)
                    {
                        const math::vec4& r = m_caster_rects[i];
                        if (m_caster_bounded[i] == 0 ||
                            (r.z >= x0 && r.x <= x0 + size && r.w >= y0 && r.y <= y0 + size))
                        {
                            m_page_items.push_back(static_cast<uint32_t>(i));
                        }
                    }
                }
                else
                {
                    // A page of a face: the casters its cropped view meets.
                    const auto x = static_cast<uint32_t>(page.x);
                    const virtual_shadow_face& face = m_faces[x / virtual_shadow_level_pages];
                    view_projection = face.page_view_projection(page.level - virtual_shadow_local_level,
                                                                x % virtual_shadow_level_pages,
                                                                static_cast<uint32_t>(page.y));
                    render.pipelines = face.cube ? &m_back_culled : &m_two_sided;
                    const math::frustum frustum = math::frustum::from_view_projection(view_projection);
                    for (std::size_t i = 0; i < m_casters.size(); ++i)
                    {
                        if (m_caster_bounded[i] == 0 || frustum.intersects(m_caster_bounds[i]))
                        {
                            m_page_items.push_back(static_cast<uint32_t>(i));
                        }
                    }
                }
                const shadow_light_block block = make_shadow_light_block(view_projection, ctx);
                render.light_offset = gpu::upload(gpu, &block, sizeof(block)).dynamic_offset();
                render.count = m_page_items.size() - render.first;
                render.view_projection = view_projection;
                m_pages.push_back(render);
            }

            // Each run of up to max_cull_views pages is one plan of the GPU
            // culling, which culls every caster of a page, and the clusters of
            // the ones that have them, against the page's view.
            if (m_use_gpu_culling)
            {
                PROFILE_SCOPE("virtual shadow gpu culling");
                const std::size_t groups = (m_pages.size() + max_cull_views - 1) / max_cull_views;
                while (state.cullings.size() < groups)
                {
                    state.cullings.push_back(
                        std::make_unique<shadow_culling>(gpu, "virtual shadow pass", m_use_gpu_culling));
                }
                m_view_projections.clear();
                for (std::size_t group = 0; group < groups; ++group)
                {
                    shadow_culling& culling = *state.cullings[group];
                    culling.begin();
                    m_view_projections.clear();
                    const std::size_t first = group * max_cull_views;
                    const std::size_t last = std::min(m_pages.size(), first + max_cull_views);
                    for (std::size_t p = first; p < last; ++p)
                    {
                        const page_render& page = m_pages[p];
                        culling.add_view(m_casters,
                                         std::span(m_page_items).subspan(page.first, page.count),
                                         m_caster_bounds,
                                         m_caster_bounded,
                                         &page.pipelines->alpha_tested,
                                         m_caster_clusters);
                        m_view_projections.push_back(page.view_projection);
                    }
                    culling.upload(m_view_projections, shadow_lod_eye(ctx));
                }
                m_culling_groups = groups;
            }
            else
            {
                m_culling_groups = 0;
            }
        }
        else
        {
            m_culling_groups = 0;
        }

        virtual_shadow_shading shading{};
        shading.light_index = light_index;
        shading.pcf_kernel = m_pcf_kernel;
        shading.bias_texels = m_bias;
        shading.face_bias = face_bias;
        shading.pool_size = m_pool_size;
        shading.camera = camera_position;
        shading.pixel_angle = pixel_angle;
        std::array<const virtual_shadow_face*, virtual_shadow_max_faces> faces{};
        for (uint32_t slot = 0; slot < virtual_shadow_max_faces; ++slot)
        {
            faces[slot] = m_face_live[slot] ? &m_faces[slot] : nullptr;
        }
        pack_virtual_shadow_buffer(m_has_sun ? &m_clipmap : nullptr, faces, m_cache, shading, m_words);
        gpu.write_buffer(state.pages, m_words.data(), m_words.size() * sizeof(uint32_t));
        publish(ctx, state);
    }

    void virtual_shadow_pass::publish(const frame_context& ctx, const view_state& state) const
    {
        // The cascades stay inactive; the buffer's header says whether the
        // sun's virtual shadow map is, and each face's whether it is in use.
        directional_shadow_data published{};
        published.map = m_pool;
        published.sampler = m_compare_sampler;
        published.active = false;
        published.pcf_kernel = m_pcf_kernel;
        published.virtual_pages = state.pages;
        published.virtual_local_count = m_local_count;
        published.virtual_local_lights = m_local_lights;
        ctx.resources->publish(frame_resources::directional_shadow, published);
    }

    void virtual_shadow_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (m_pages.empty())
        {
            return;
        }
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        descriptor.use_depth = true;
        descriptor.depth.load = m_clear_pool ? gpu::load_op::clear : gpu::load_op::load;
        descriptor.depth.clear_depth = 1.0f;
        for (std::size_t group = 0; group < m_culling_groups; ++group)
        {
            m_state->cullings[group]->cull(encoder);
        }
        auto pass_encoder = encoder.begin_render_pass(descriptor);

        for (std::size_t p = 0; p < m_pages.size(); ++p)
        {
            const page_render& page = m_pages[p];
            const auto size = static_cast<int>(virtual_shadow_page_texels);
            pass_encoder->set_viewport(static_cast<int>(page.x), static_cast<int>(page.y), size, size);
            pass_encoder->set_scissor(static_cast<int>(page.x), static_cast<int>(page.y), size, size);
            if (!m_clear_pool)
            {
                pass_encoder->set_pipeline(m_clear_pipeline);
                pass_encoder->set_vertex_buffer(0, m_clear_vertices, 0, 0);
                pass_encoder->draw(3);
            }
            const caster_pipelines& pipelines = *page.pipelines;
            shadow_caster_dispatch dispatch(*pass_encoder,
                                            pipelines.single,
                                            pipelines.instanced.pipeline,
                                            pipelines.skinned.pipeline,
                                            m_light_bind_group,
                                            page.light_offset,
                                            &pipelines.alpha_tested);
            const std::size_t group = p / max_cull_views;
            if (group < m_culling_groups && m_state->cullings[group]->active())
            {
                m_state->cullings[group]->draw_view(dispatch, m_casters, static_cast<uint32_t>(p % max_cull_views));
                continue;
            }
            for (std::size_t i = page.first; i < page.first + page.count; ++i)
            {
                dispatch.draw(m_casters[m_page_items[i]]);
            }
        }
        pass_encoder->end();
    }
} // namespace rendering_engine
