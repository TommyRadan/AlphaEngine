// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/point_shadow_pass.hpp>

#include <algorithm>
#include <array>
#include <string>

#include <core/profiler.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/coordinate_convention.hpp>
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

    // Perspective frustum per face: 90 degrees covers exactly one cube face.
    // The near plane hugs the light; the far plane is the caster's
    // point_light::range — nothing beyond it receives the light, so nothing
    // beyond it needs a shadow — which keeps the perspective depth precise
    // enough to avoid acne. A light with no cutoff (range 0) falls back to
    // the fixed default.
    constexpr float light_near = 0.1f;
    constexpr float default_light_far = 20.0f;
    constexpr float shadow_bias = 0.0025f;

    // The face far plane for a caster: its range, or the default when it
    // has no cutoff. Never closer than the near plane.
    float face_far_plane(const rendering_engine::light_proxy& caster)
    {
        const float far_plane = caster.range > 0.0f ? caster.range : default_light_far;
        return far_plane > light_near ? far_plane : default_light_far;
    }

    // Constant term of the depth-only pipeline's rasteriser depth bias
    // (see shadow_pass for the rationale): one depth step. The slope term
    // is rendering_engine::shadow_settings::slope_bias times the caster's slope.
    constexpr float shadow_depth_bias_constant = 1.0f;

    constexpr uint32_t light_frame_binding = 0;

    // Look direction and up for each of the six faces, in cube-map face
    // order +X, -X, +Y, -Y, +Z, -Z. The ups are the ones the cube-map face
    // convention prescribes: a face rendered through look_at(light, dir,
    // up) then lands with row 0 / column 0 where a samplerCube lookup
    // expects them (for the +X face, +Y at the first row and +Z at the
    // first column), so the hardware face selection and the rendered
    // image agree. With these ups the first row is the bottom of the
    // y-up picture, so each face renders through
    // gpu::cube_face_projection, which mirrors clip-space y and puts it
    // at the top, and its pipelines take the reversed winding.
    struct face_basis
    {
        math::vec3 dir;
        math::vec3 up;
    };

    constexpr std::array<face_basis, 6> face_bases = {{
        {{1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}},
        {{-1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}},
        {{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
        {{0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
        {{0.0f, 0.0f, 1.0f}, {0.0f, -1.0f, 0.0f}},
        {{0.0f, 0.0f, -1.0f}, {0.0f, -1.0f, 0.0f}},
    }};
} // namespace

namespace rendering_engine
{
    point_shadow_pass::point_shadow_pass(gpu::device& device,
                                         const rendering_engine::shadow_settings& settings,
                                         bool use_gpu_culling)
        : m_device(&device), m_use_gpu_culling(use_gpu_culling)
    {
        auto& gpu = *m_device;

        // Per-face resolution: half the configured shadow resolution,
        // because six faces are kept resident (the default 2048 gives
        // 1024-texel faces, plenty for the demo's small bodies). Clamped
        // to the device's cube limit.
        uint32_t shadow_map_size = std::max(settings.resolution / 2u, 1u);
        if (const uint32_t max_size = gpu.limits().max_texture_size_cube; max_size != 0)
        {
            shadow_map_size = std::min(shadow_map_size, max_size);
        }

        // One depth cube map, sampled by the lit materials as a
        // samplerCube, and six depth-only targets each attached to one of
        // its faces. Nearest, clamped sampling: the lit shader does its
        // own PCF over raw depth.
        gpu::texture_descriptor cube_descriptor{};
        cube_descriptor.dimension = gpu::texture_dimension::cube;
        cube_descriptor.format = gpu::texture_format::depth32_float;
        cube_descriptor.width = shadow_map_size;
        cube_descriptor.height = shadow_map_size;
        cube_descriptor.usage = gpu::texture_usage_default | gpu::texture_usage_render_attachment;
        cube_descriptor.min_filter = gpu::filter_mode::nearest;
        cube_descriptor.mag_filter = gpu::filter_mode::nearest;
        cube_descriptor.mipmap_filter = gpu::mipmap_mode::none;
        cube_descriptor.address_u = gpu::address_mode::clamp_edge;
        cube_descriptor.address_v = gpu::address_mode::clamp_edge;
        cube_descriptor.address_w = gpu::address_mode::clamp_edge;
        m_depth_texture = gpu.create_texture(cube_descriptor);

        for (int face = 0; face < point_shadow_face_count; ++face)
        {
            gpu::render_target_descriptor target_descriptor{};
            target_descriptor.width = shadow_map_size;
            target_descriptor.height = shadow_map_size;
            target_descriptor.with_depth = true;
            target_descriptor.depth.texture = m_depth_texture;
            target_descriptor.depth.layer = static_cast<uint32_t>(face);
            m_targets[face] = gpu.create_render_target(target_descriptor);
        }

        // Vertex stage only: the faces have no colour attachment, and
        // the rasteriser writes the depth the lit materials sample.
        m_vertex_shader = gpu::create_library_shader_module(gpu, "passes/shadow.vert.glsl", gpu::shader_stage::vertex);

        // Light-frame layout (slot 0): a face's view-projection block.
        // Each face uploads its own matrix every frame, and one bind group
        // over the device's upload buffer serves all six, bound with the
        // face's offset.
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
        // Cull back faces (keep light-facing front faces). Critical here: the
        // caster point light sits at the centre of the emissive sun sphere, so
        // the sun's outward surface is back-facing as seen from the light and
        // is culled — otherwise the sun would occlude the entire scene in every
        // face of its own shadow map. Ordinary occluders (planets, moons) cast
        // via their light-facing front faces. Assumes outward-CCW winding,
        // which the faces' mirrored projection reverses.
        rasterizer.cull = gpu::cull_mode::back;
        rasterizer.front = gpu::cube_face_winding(gpu::front_face::counter_clockwise);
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
        // It renders each face of the depth32f shadow cube alone.
        pipeline_descriptor.attachments = {gpu::attachment_formats::depth_only(gpu::texture_format::depth32_float)};
        m_pipeline = gpu.create_pipeline(pipeline_descriptor);

        // Instanced casters rasterize with the same state (back-face culling
        // included) through the pipeline that reads their transform stream.
        m_instanced = create_instanced_shadow_pipeline(
            *m_device, m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
        // Skinned casters through the pipeline that poses them by their
        // joint palette.
        m_skinned = create_skinned_shadow_pipeline(
            *m_device, m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
        m_alpha_tested =
            make_alpha_tested_shadow_pipeline(m_light_layout, m_draw_layout, depth, blend, rasterizer, depth_bias);
    }

    point_shadow_pass::~point_shadow_pass()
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
        // The face targets import the cube, so they go first and the
        // cube last.
        for (int face = 0; face < point_shadow_face_count; ++face)
        {
            if (m_targets[face].valid())
            {
                gpu.destroy(m_targets[face]);
                m_targets[face] = {};
            }
        }
        if (m_depth_texture.valid())
        {
            gpu.destroy(m_depth_texture);
            m_depth_texture = {};
        }
    }

    void point_shadow_pass::set_caster_mask(uint32_t mask) noexcept
    {
        m_caster_mask = mask;
    }

    uint32_t point_shadow_pass::caster_mask() const noexcept
    {
        return m_caster_mask;
    }

    void point_shadow_pass::prepare(const frame_context& ctx)
    {
        m_culling =
            &ctx.view_state<shadow_culling_view_state>(this, *m_device, "point shadow pass", m_use_gpu_culling).culling;
        // Nothing but the light list shapes an omni map: the six faces
        // are fixed 90-degree views from the light, independent of the
        // camera, so the pass reads only the world's lights and the
        // frame's mesh draws.
        auto& gpu = *m_device;
        m_culled = 0;

        // The view's most relevant shadow-casting point light, with its
        // index among the packed point lights so the lit shader can match
        // it.
        const light_proxy* caster = nullptr;
        m_shadow_point_index = -1;
        if (const local_shadow_caster* first =
                ctx.selected_lights != nullptr ? ctx.selected_lights->first_shadow_caster(light_type::point) : nullptr)
        {
            caster = first->light;
            m_shadow_point_index = static_cast<int>(first->index);
        }

        m_has_shadow = caster != nullptr;

        // 90-degree vertical FOV (pi/2), square aspect: exactly one cube face.
        // The far plane follows the caster's range; the matrix is only used
        // (and the position only read) when there is a caster.
        constexpr float face_fov_y = 1.57079633f;
        math::mat4 projection{};
        if (m_has_shadow)
        {
            m_light_position = caster->position;
            m_light_far = face_far_plane(*caster);
            projection = gpu::cube_face_projection(math::perspective(face_fov_y, 1.0f, light_near, m_light_far));
        }

        // Walk the draws once per frame, not once per face: every caster's
        // item is gathered exactly once, and its world bounds are recorded
        // beside its item range so each face can cull against its own
        // frustum. A caster without bounds casts into every face.
        m_items.clear();
        m_casters.clear();
        m_item_bounds.clear();
        m_item_bounded.clear();
        m_culling->begin();
        if (!m_has_shadow)
        {
            publish(ctx);
            return;
        }

        // Refresh each face's matrix and UBO, and its frustum.
        std::array<math::frustum, point_shadow_face_count> face_frustums{};
        for (int face = 0; face < point_shadow_face_count; ++face)
        {
            const math::vec3 eye = m_light_position;
            const math::mat4 view = math::look_at(eye, eye + face_bases[face].dir, face_bases[face].up);
            m_light_view_projections[face] = projection * view;
            m_light_offsets[face] =
                gpu::upload(gpu, m_light_view_projections[face].data(), sizeof(math::mat4)).dynamic_offset();
            face_frustums[face] = math::frustum::from_view_projection(m_light_view_projections[face]);
        }

        // The world's spatial index marks, split over the job pool, the
        // casters that meet any face's frustum; an unmarked one misses
        // every face, so it is culled in each without being gathered.
        {
            PROFILE_SCOPE("point shadow cull");
            ctx.world->spatial_index().query(
                [&face_frustums](const math::aabb& bounds)
                {
                    return std::any_of(face_frustums.begin(),
                                       face_frustums.end(),
                                       [&bounds](const math::frustum& face) { return face.intersects(bounds); });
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
                    m_culled += static_cast<uint32_t>(point_shadow_face_count);
                }
                continue;
            }
            caster_range range{};
            range.first = m_items.size();
            range.bounded = draw.bounded;
            range.bounds = draw.bounds;
            if (draw.drawable)
            {
                m_items.push_back(draw.item);
                m_item_bounds.push_back(draw.bounds);
                m_item_bounded.push_back(draw.bounded ? 1 : 0);
                prepare_alpha_tested_shadow_pipeline(*m_device, m_alpha_tested, draw.item);
            }
            range.count = m_items.size() - range.first;
            if (range.count != 0)
            {
                m_casters.push_back(range);
            }
        }

        // Cull every gathered caster against each face: only casters whose
        // bounds touch a face's 90-degree frustum can rasterize into its
        // map, so each caster records the faces it reaches and record()
        // draws it into those alone.
        for (int face = 0; face < point_shadow_face_count; ++face)
        {
            const uint32_t bit = 1u << static_cast<uint32_t>(face);
            for (auto& caster : m_casters)
            {
                if (caster.bounded && !face_frustums[face].intersects(caster.bounds))
                {
                    ++m_culled;
                    continue;
                }
                caster.faces |= bit;
            }
        }

        // One culling view per face: the casters that reach it, in order.
        for (int face = 0; face < point_shadow_face_count; ++face)
        {
            const uint32_t bit = 1u << static_cast<uint32_t>(face);
            m_reaching.clear();
            for (const caster_range& caster : m_casters)
            {
                if ((caster.faces & bit) == 0)
                {
                    continue;
                }
                for (std::size_t i = caster.first; i < caster.first + caster.count; ++i)
                {
                    m_reaching.push_back(static_cast<uint32_t>(i));
                }
            }
            m_culling->add_view(m_items, m_reaching, m_item_bounds, m_item_bounded, &m_alpha_tested);
        }
        m_culling->upload(m_light_view_projections);
        publish(ctx);
    }

    void point_shadow_pass::publish(const frame_context& ctx) const
    {
        // Published every frame, caster or not: the scene pass binds the
        // cube either way, and the active flag tells the lit shader whether
        // to sample it.
        point_shadow_data published{};
        published.map = m_depth_texture;
        published.active = m_has_shadow;
        published.light_index = m_shadow_point_index;
        published.face_view_projection = m_light_view_projections;
        published.light_position = m_light_position;
        published.near_plane = light_near;
        published.far_plane = m_light_far;
        published.depth_bias = shadow_bias;
        published.culled = m_culled;
        ctx.resources->publish(frame_resources::point_shadow, published);
    }

    void point_shadow_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        // Render each face. Faces are always cleared (even with no caster)
        // so the lit shader keys off has_shadow, not stale depth.
        m_culling->cull(encoder);
        for (int face = 0; face < point_shadow_face_count; ++face)
        {
            // Depth-only face target: only the depth ops matter.
            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_targets[face];
            descriptor.use_depth = true;
            descriptor.depth.load = gpu::load_op::clear;
            descriptor.depth.clear_depth = 1.0f;

            auto pass_encoder = encoder.begin_render_pass(descriptor);
            if (!m_has_shadow)
            {
                pass_encoder->end();
                continue;
            }

            // Only the casters prepare() found reaching this face. The
            // dispatch picks the single-draw or instanced pipeline per item
            // and binds this face's light group with it.
            const uint32_t bit = 1u << static_cast<uint32_t>(face);
            if (m_culling->active())
            {
                shadow_caster_dispatch culled_dispatch(*pass_encoder,
                                                       m_pipeline,
                                                       m_instanced.pipeline,
                                                       m_skinned.pipeline,
                                                       m_light_bind_group,
                                                       m_light_offsets[face],
                                                       &m_alpha_tested);
                m_culling->draw_view(culled_dispatch, m_items, static_cast<uint32_t>(face));
                pass_encoder->end();
                continue;
            }
            shadow_caster_dispatch dispatch(*pass_encoder,
                                            m_pipeline,
                                            m_instanced.pipeline,
                                            m_skinned.pipeline,
                                            m_light_bind_group,
                                            m_light_offsets[face],
                                            &m_alpha_tested);
            for (const auto& caster : m_casters)
            {
                if ((caster.faces & bit) == 0)
                {
                    continue;
                }
                for (std::size_t i = caster.first; i < caster.first + caster.count; ++i)
                {
                    dispatch.draw(m_items[i]);
                }
            }

            pass_encoder->end();
        }
    }
} // namespace rendering_engine
