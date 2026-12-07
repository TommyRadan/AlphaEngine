// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/virtual_shadow_pass.hpp>

#include <algorithm>
#include <cmath>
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
#include <rendering_engine/passes/post/fullscreen_triangle.hpp>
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
    };

    virtual_shadow_pass::virtual_shadow_pass(gpu::device& device, const rendering_engine::shadow_settings& settings)
        : m_device(&device), m_levels(std::clamp(settings.virtual_levels, 1u, virtual_shadow_max_levels)),
          m_first_extent(std::max(settings.virtual_first_extent, 0.25f)),
          m_depth_range(std::max(settings.virtual_depth_range, 1.0f)),
          m_page_budget(std::max(settings.virtual_page_budget, 1u)), m_bias(std::max(settings.virtual_bias, 0.0f)),
          m_pcf_kernel(std::clamp(settings.pcf_kernel, 1u, rendering_engine::shadow_settings::max_pcf_kernel))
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

        // The cascades' caster state: position only, depth tested and
        // written, both faces drawn so single-sided geometry occludes, and
        // the slope-scaled depth bias against acne.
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
        pipeline_descriptor.push_constant_ranges.push_back(per_draw_push_constant_range());
        pipeline_descriptor.attachments = {gpu::attachment_formats::depth_only(gpu::texture_format::depth32_float)};
        m_pipeline = gpu.create_pipeline(pipeline_descriptor);

        m_instanced = create_instanced_shadow_pipeline(
            *m_device, m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
        m_skinned = create_skinned_shadow_pipeline(
            *m_device, m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
        m_alpha_tested =
            make_alpha_tested_shadow_pipeline(m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);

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

    virtual_shadow_pass::~virtual_shadow_pass()
    {
        auto& gpu = *m_device;
        destroy_instanced_shadow_pipeline(gpu, m_instanced);
        destroy_skinned_shadow_pipeline(gpu, m_skinned);
        destroy_alpha_tested_shadow_pipeline(gpu, m_alpha_tested);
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
        destroy(m_pipeline);
        destroy(m_light_bind_group);
        destroy(m_draw_layout);
        destroy(m_light_layout);
        destroy(m_vertex_shader);
        destroy(m_compare_sampler);
        // The target imports the pool, so it goes first.
        destroy(m_target);
        destroy(m_pool);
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
                    m_cache.invalidate(draw.bounds);
                    if (known)
                    {
                        m_cache.invalidate(record.bounds);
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
                    m_cache.invalidate(record.bounds);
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
        m_items.clear();
        m_clear_pool = false;

        const light_proxy* caster = nullptr;
        int32_t light_index = -1;
        if (ctx.selected_lights != nullptr && ctx.selected_lights->directional_shadow_caster >= 0)
        {
            light_index = ctx.selected_lights->directional_shadow_caster;
            caster = ctx.selected_lights->directional[static_cast<std::size_t>(light_index)];
        }
        const camera_proxy* camera = ctx.active_camera;
        if (caster == nullptr || camera == nullptr)
        {
            // An inactive header: the lit shaders read nothing else.
            m_words.assign(4, 0u);
            gpu.write_buffer(state.pages, m_words.data(), m_words.size() * sizeof(uint32_t));
            publish(ctx, state);
            return;
        }

        // The pool holds this view's pages only when this view drew into it
        // last.
        if (m_pool_writer != &state)
        {
            m_cache.invalidate_all();
            m_seen.clear();
        }
        m_pool_writer = &state;
        ++m_frame;

        const math::vec3 camera_position{camera->world.m[12], camera->world.m[13], camera->world.m[14]};
        m_clipmap = fit_virtual_shadow_clipmap(caster->direction,
                                               camera_position,
                                               camera->view,
                                               camera->projection,
                                               m_levels,
                                               m_first_extent,
                                               m_depth_range);
        m_cache.begin_frame(m_clipmap);

        // The pages the visible receivers need, and the casters' changes.
        {
            PROFILE_SCOPE("virtual shadow requests");
            m_requests.clear();
            for (const mesh_draw& draw : ctx.scene_draws)
            {
                if (!draw.drawable || (draw.layer_mask & camera->culling_mask) == 0)
                {
                    continue;
                }
                if (!draw.bounded)
                {
                    m_requests.request_footprint(m_clipmap);
                    continue;
                }
                if (camera->frustum.intersects(draw.bounds))
                {
                    m_requests.request_receiver(m_clipmap, draw.bounds);
                }
            }
            invalidate_changed_casters(ctx);
            m_cache.allocate(m_requests, m_page_budget, m_placed);
        }
        // Nothing kept from before: the whole pool is cleared at once.
        m_clear_pool = !m_placed.empty() && m_cache.resident_count() == m_placed.size();

        if (!m_placed.empty())
        {
            PROFILE_SCOPE("virtual shadow casters");
            m_casters.clear();
            m_caster_rects.clear();
            m_caster_bounded.clear();
            for (const mesh_draw& draw : ctx.scene_draws)
            {
                if (!draw.casts_shadow || !draw.drawable)
                {
                    continue;
                }
                m_casters.push_back(draw.item);
                m_caster_rects.push_back(draw.bounded ? light_rect(m_clipmap, draw.bounds) : math::vec4{});
                m_caster_bounded.push_back(draw.bounded ? 1 : 0);
                prepare_alpha_tested_shadow_pipeline(gpu, m_alpha_tested, draw.item);
            }

            const uint32_t slots_a_side = m_pool_size / virtual_shadow_page_texels;
            for (const virtual_shadow_page& page : m_placed)
            {
                const float size = m_clipmap.page_size(page.level);
                const float x0 = static_cast<float>(page.x) * size;
                const float y0 = static_cast<float>(page.y) * size;
                page_render render{};
                render.x = (page.slot % slots_a_side) * virtual_shadow_page_texels;
                render.y = (page.slot / slots_a_side) * virtual_shadow_page_texels;
                const shadow_light_block block =
                    make_shadow_light_block(m_clipmap.page_view_projection(page.level, page.x, page.y), ctx);
                render.light_offset = gpu::upload(gpu, &block, sizeof(block)).dynamic_offset();
                render.first = m_items.size();
                for (std::size_t i = 0; i < m_casters.size(); ++i)
                {
                    const math::vec4& r = m_caster_rects[i];
                    if (m_caster_bounded[i] == 0 || (r.z >= x0 && r.x <= x0 + size && r.w >= y0 && r.y <= y0 + size))
                    {
                        m_items.push_back(m_casters[i]);
                    }
                }
                render.count = m_items.size() - render.first;
                m_pages.push_back(render);
            }
        }

        virtual_shadow_shading shading{};
        shading.light_index = light_index;
        shading.pcf_kernel = m_pcf_kernel;
        shading.bias_texels = m_bias;
        shading.pool_size = m_pool_size;
        m_words.resize(std::size_t{virtual_shadow_buffer_rows} * 4);
        pack_virtual_shadow_buffer(&m_clipmap, m_cache, shading, m_words);
        gpu.write_buffer(state.pages, m_words.data(), m_words.size() * sizeof(uint32_t));
        publish(ctx, state);
    }

    void virtual_shadow_pass::publish(const frame_context& ctx, const view_state& state) const
    {
        // The cascades stay inactive; the buffer's header says whether the
        // virtual shadow map is.
        directional_shadow_data published{};
        published.map = m_pool;
        published.sampler = m_compare_sampler;
        published.active = false;
        published.pcf_kernel = m_pcf_kernel;
        published.virtual_pages = state.pages;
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
        auto pass_encoder = encoder.begin_render_pass(descriptor);

        for (const page_render& page : m_pages)
        {
            const auto size = static_cast<int>(virtual_shadow_page_texels);
            pass_encoder->set_viewport(static_cast<int>(page.x), static_cast<int>(page.y), size, size);
            pass_encoder->set_scissor(static_cast<int>(page.x), static_cast<int>(page.y), size, size);
            if (!m_clear_pool)
            {
                pass_encoder->set_pipeline(m_clear_pipeline);
                pass_encoder->set_vertex_buffer(0, m_clear_vertices, 0, 0);
                pass_encoder->draw(3);
            }
            shadow_caster_dispatch dispatch(*pass_encoder,
                                            m_pipeline,
                                            m_instanced.pipeline,
                                            m_skinned.pipeline,
                                            m_light_bind_group,
                                            page.light_offset,
                                            &m_alpha_tested);
            for (std::size_t i = page.first; i < page.first + page.count; ++i)
            {
                dispatch.draw(m_items[i]);
            }
        }
        pass_encoder->end();
    }
} // namespace rendering_engine
