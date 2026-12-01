// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/spot_shadow_pass.hpp>

#include <algorithm>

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

    // Perspective frustum: the vertical FOV is twice the caster's outer
    // cone half-angle, so the map exactly covers the cone and no texels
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

    // The far plane for a caster: its range, or the default when it has
    // no cutoff. Never closer than the near plane. Mirrors
    // point_shadow_pass::face_far_plane.
    float far_plane(const rendering_engine::light_proxy& caster)
    {
        const float far = caster.range > 0.0f ? caster.range : default_light_far;
        return far > light_near ? far : default_light_far;
    }

    constexpr uint32_t light_frame_binding = 0;
} // namespace

namespace rendering_engine
{
    spot_shadow_pass::spot_shadow_pass(gpu::device& device,
                                       const rendering_engine::shadow_settings& settings,
                                       bool use_gpu_culling)
        : m_device(&device), m_use_gpu_culling(use_gpu_culling)
    {
        auto& gpu = *m_device;

        // Square map of the configured shadow resolution (the same edge
        // as each directional cascade): a single map, unlike the six the
        // omni pass keeps resident, so it affords the full size. Clamped
        // to the device's 2D limit.
        uint32_t shadow_map_size = std::max(settings.resolution, 1u);
        if (const uint32_t max_size = gpu.limits().max_texture_size_2d; max_size != 0)
        {
            shadow_map_size = std::min(shadow_map_size, max_size);
        }

        // Off-screen depth-only target: the sampled depth32_float
        // attachment the lit materials read is its only attachment.
        // begin_render_pass clears and z-tests against it automatically.
        m_target = gpu.create_render_target(gpu::render_target_descriptor::depth_only(
            gpu::texture_format::depth32_float, shadow_map_size, shadow_map_size));
        m_depth_texture = gpu.render_target_depth_texture(m_target);

        // Vertex stage only: with no colour attachment there is nothing
        // for a fragment stage to write, and the rasteriser writes the
        // depth the lit materials sample.
        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/shadow.vert.glsl", gpu::shader_stage::vertex);

        // Light-frame layout (slot 0): the view-projection block, uploaded
        // every frame with a caster and bound by offset.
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
        // of every mesh's vertex record), depth tested and
        // written, no blend, no culling so single-sided geometry such
        // as the ground plane still occludes. The rasteriser's
        // slope-scaled depth bias pushes each caster's stored depth
        // away from the light in proportion to its slope, so grazing
        // faces do not self-shadow; the lit shader's receiver-side
        // bias (@ref depth_bias) stays on top of it for the PCF kernel.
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
        // It renders the depth32f shadow map alone.
        pipeline_descriptor.attachments = {gpu::attachment_formats::depth_only(gpu::texture_format::depth32_float)};
        m_pipeline = gpu.create_pipeline(pipeline_descriptor);

        // Instanced casters rasterize with the same state through the
        // pipeline that reads their per-instance transform stream.
        m_instanced = create_instanced_shadow_pipeline(
            *m_device, m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
        // Skinned casters through the pipeline that poses them by their
        // joint palette.
        m_skinned = create_skinned_shadow_pipeline(
            *m_device, m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
        m_alpha_tested =
            make_alpha_tested_shadow_pipeline(m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
    }

    spot_shadow_pass::~spot_shadow_pass()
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
        // The depth texture is owned by the render target, so destroying
        // the target releases it.
        if (m_target.valid())
        {
            gpu.destroy(m_target);
            m_target = {};
            m_depth_texture = {};
        }
    }

    void spot_shadow_pass::set_caster_mask(uint32_t mask) noexcept
    {
        m_caster_mask = mask;
    }

    uint32_t spot_shadow_pass::caster_mask() const noexcept
    {
        return m_caster_mask;
    }

    void spot_shadow_pass::prepare(const frame_context& ctx)
    {
        m_culling =
            &ctx.view_state<shadow_culling_view_state>(this, *m_device, "spot shadow pass", m_use_gpu_culling).culling;
        // Nothing but the light list shapes a spot map: it is a fixed
        // perspective view from the light, independent of the camera, so
        // the pass reads only the world's lights and the frame's mesh
        // draws, like point_shadow_pass.
        auto& gpu = *m_device;
        m_culled = 0;
        m_items.clear();
        m_item_bounds.clear();
        m_item_bounded.clear();
        m_culling->begin();

        // The view's most relevant shadow-casting spot light, with its
        // index among the packed spot lights so the lit shader can match
        // it.
        const light_proxy* caster = nullptr;
        m_shadow_spot_index = -1;
        if (const local_shadow_caster* first =
                ctx.selected_lights != nullptr ? ctx.selected_lights->first_shadow_caster(light_type::spot) : nullptr)
        {
            caster = first->light;
            m_shadow_spot_index = static_cast<int>(first->index);
        }

        m_has_shadow = caster != nullptr;
        if (!m_has_shadow)
        {
            publish(ctx);
            return;
        }

        // Build the light's perspective view-projection: the vertical FOV
        // is twice the outer cone half-angle (clamped away from the
        // degenerate edges), the far plane follows the caster's range,
        // and the basis is built on the engine up axis; reference_up
        // swaps in a horizontal axis for a light pointing straight up or
        // down so look_at stays well-defined.
        const math::vec3 dir = math::normalize(caster->direction);
        const math::vec3 up = math::reference_up(dir);
        const float outer = std::clamp(caster->outer_angle, min_outer_angle, max_outer_angle);
        const math::mat4 view = math::look_at(caster->position, caster->position + dir, up);
        const math::mat4 projection = math::perspective(outer * 2.0f, 1.0f, light_near, far_plane(*caster));
        m_light_view_projection = projection * view;

        m_light_offset = gpu::upload(gpu, m_light_view_projection.data(), sizeof(math::mat4)).dynamic_offset();

        // Every mesh draw casts. Reuse the draw record each points at (or,
        // for an instanced batch, its per-instance transform stream); the
        // depth-only pipelines read only position so the differing vertex
        // strides are absorbed by the per-draw stride override. Casters
        // whose bounds lie outside the light's perspective frustum could
        // never rasterize into the map, so they are skipped; a draw
        // without bounds always casts.
        // The frustum test runs on the world's spatial index, split over
        // the job pool, which marks exactly the casters it passes.
        const math::frustum light_frustum = math::frustum::from_view_projection(m_light_view_projection);
        {
            PROFILE_SCOPE("spot shadow cull");
            ctx.world->spatial_index().query([&light_frustum](const math::aabb& bounds)
                                             { return light_frustum.intersects(bounds); },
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
                ++m_culled;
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

        // The one view, every caster in order.
        m_reaching.resize(m_items.size());
        for (std::size_t i = 0; i < m_items.size(); ++i)
        {
            m_reaching[i] = static_cast<uint32_t>(i);
        }
        m_culling->add_view(m_items, m_reaching, m_item_bounds, m_item_bounded, &m_alpha_tested);
        m_culling->upload({&m_light_view_projection, 1});
        publish(ctx);
    }

    void spot_shadow_pass::publish(const frame_context& ctx) const
    {
        // Published every frame, caster or not: the scene pass binds the
        // map either way, and the active flag tells the lit shaders whether
        // to sample it.
        spot_shadow_data published{};
        published.map = m_depth_texture;
        published.active = m_has_shadow;
        published.light_index = m_shadow_spot_index;
        published.light_view_projection = m_light_view_projection;
        published.depth_bias = shadow_bias;
        published.culled = m_culled;
        ctx.resources->publish(frame_resources::spot_shadow, published);
    }

    void spot_shadow_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        // Always open the pass so the depth map is cleared even on
        // no-caster frames; the lit shader keys off has_shadow rather
        // than the (possibly stale) contents. The target has no colour
        // attachment, so only the depth ops matter.
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        descriptor.use_depth = true;
        descriptor.depth.load = gpu::load_op::clear;
        descriptor.depth.clear_depth = 1.0f;

        if (m_has_shadow)
        {
            m_culling->cull(encoder);
        }
        auto pass_encoder = encoder.begin_render_pass(descriptor);

        if (!m_has_shadow)
        {
            pass_encoder->end();
            return;
        }

        shadow_caster_dispatch dispatch(*pass_encoder,
                                        m_pipeline,
                                        m_instanced.pipeline,
                                        m_skinned.pipeline,
                                        m_light_bind_group,
                                        m_light_offset,
                                        &m_alpha_tested);
        if (m_culling->active())
        {
            m_culling->draw_view(dispatch, m_items, 0);
        }
        else
        {
            for (const auto& item : m_items)
            {
                dispatch.draw(item);
            }
        }

        pass_encoder->end();
    }
} // namespace rendering_engine
