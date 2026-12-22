// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/shadow_casters.hpp>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <initializer_list>
#include <string>

#include <assets/vertex.hpp>
#include <core/log.hpp>

#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/materials/instanced_material.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/mesh_draws.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/passes/gpu_culling.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/translucent_shadow.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace
{
    // Vertex attribute locations shared with shaders/passes/shadow_instanced.hlsl:
    // the geometry position at 0, then the four model-matrix columns of the
    // per-instance record. The record's trailing tint is not declared —
    // the depth-only stage never reads it.
    constexpr uint32_t position_location = 0;
    constexpr uint32_t model_column0_location = 1;

    // Vertex attribute locations shared with shaders/passes/shadow_skinned.hlsl
    // and the standard material's skinning variant: the joint indices and
    // the weights of the skinned record.
    constexpr uint32_t joints_location = 4;
    constexpr uint32_t weights_location = 5;

    // The slot every caster pipeline reads the draw-data group at (set 1
    // in the shadow stages).
    constexpr uint32_t draw_slot = 1;

    // Locations shared with shaders/passes/shadow_alpha.hlsl, and the
    // texture coordinate's offset in every record a standard material
    // reads (each starts with a position and a uv).
    constexpr uint32_t alpha_uv_location = 1;
    constexpr auto alpha_uv_offset = static_cast<uint32_t>(offsetof(assets::vertex_position_uv_normal, uv));
    static_assert(offsetof(assets::vertex_position_uv_normal_tangent, uv) == alpha_uv_offset);

    // The normal's location and offset, which a template's own caster
    // reads beside the position and the texture coordinate (every record a
    // lit template reads starts with a position, a uv and a normal).
    constexpr uint32_t caster_normal_location = 2;
    constexpr auto caster_normal_offset = static_cast<uint32_t>(offsetof(assets::vertex_position_uv_normal, normal));
    static_assert(offsetof(assets::vertex_position_uv_normal_tangent, normal) == caster_normal_offset);

    // Slot of the caster's per-material group under the alpha-tested
    // pipeline (the light group is at 0, the draw-data group at 1).
    constexpr uint32_t alpha_material_slot = 2;

    // The location of an instanced caster's first model-matrix column,
    // where a template's caster reads it (include/material_graph_caster.hlsli),
    // as the lit stage does.
    constexpr uint32_t caster_instance_location = 6;

    // How the pipelines of a shadow target cut a caster out: by its
    // alpha test, or as its translucent shadow, dithered or coloured; or,
    // for a GPU-animated draw, how its template's caster poses it, opaque.
    enum class caster_cut
    {
        none,
        alpha_test,
        dithered,
        colored,
        posed,
    };

    // Whether @p item is a GPU-animated instanced draw, whose records carry
    // what poses each instance (rendering_engine/animated_instances.hpp).
    bool gpu_animated(const rendering_engine::draw_item& item)
    {
        return item.instance_buffer.valid() && item.instance_stride == rendering_engine::animated_instance_stride;
    }

    // How @p alpha's pipelines cut @p item out: a rigid draw with a
    // per-material group to bind whose material is alpha-tested or casts a
    // translucent shadow, a single draw or, for a template with a caster of
    // its own, which reads the per-instance stream, an instanced one; a
    // coloured target takes the coloured casters alone, and a depth target
    // casts them dithered. A GPU-animated draw casts through its template's
    // caster whatever its material, since that is what poses it.
    caster_cut cut_of(const rendering_engine::alpha_tested_shadow_pipeline& alpha,
                      const rendering_engine::draw_item& item)
    {
        if (item.mat == nullptr || item.mat->is_skinned() || !item.mat->per_material_bind_group().valid() ||
            (item.instance_buffer.valid() && !item.mat->get_template().has_shadow_caster()))
        {
            return caster_cut::none;
        }
        const rendering_engine::translucent_shadow_mode translucent = item.mat->translucent_shadow();
        if (alpha.colored)
        {
            return translucent == rendering_engine::translucent_shadow_mode::colored ? caster_cut::colored
                                                                                     : caster_cut::none;
        }
        if (item.mat->is_alpha_tested())
        {
            return caster_cut::alpha_test;
        }
        if (translucent != rendering_engine::translucent_shadow_mode::opaque)
        {
            return caster_cut::dithered;
        }
        return gpu_animated(item) ? caster_cut::posed : caster_cut::none;
    }

    // The translucent shadow a caster's stages compile for @p cut.
    rendering_engine::translucent_shadow_mode translucent_of(caster_cut cut)
    {
        switch (cut)
        {
        case caster_cut::dithered:
            return rendering_engine::translucent_shadow_mode::dithered;
        case caster_cut::colored:
            return rendering_engine::translucent_shadow_mode::colored;
        case caster_cut::none:
        case caster_cut::alpha_test:
        case caster_cut::posed:
            break;
        }
        return rendering_engine::translucent_shadow_mode::opaque;
    }

    // The caster of @p alpha for @p item's template layout and caster
    // keywords and the translucent shadow of @p cut, or null when none was
    // built.
    const rendering_engine::alpha_tested_shadow_pipeline::template_caster*
    find_template_caster(const rendering_engine::alpha_tested_shadow_pipeline& alpha,
                         const rendering_engine::draw_item& item,
                         caster_cut cut)
    {
        const rendering_engine::gpu::bind_group_layout layout = item.mat->get_template().per_material_layout();
        const uint64_t keywords =
            rendering_engine::material_template::shadow_caster_keywords(item.mat->variant_key().keywords);
        const rendering_engine::translucent_shadow_mode translucent = translucent_of(cut);
        const auto found = std::find_if(alpha.template_casters.begin(),
                                        alpha.template_casters.end(),
                                        [&](const auto& caster) {
                                            return caster.material_layout == layout && caster.keywords == keywords &&
                                                   caster.translucent == translucent;
                                        });
        return found != alpha.template_casters.end() ? &*found : nullptr;
    }

    // The attachments of @p alpha's pipelines: a coloured target's
    // transmittance map, or the depth32f shadow map every depth target is.
    rendering_engine::gpu::attachment_formats
    caster_attachments(const rendering_engine::alpha_tested_shadow_pipeline& alpha)
    {
        return alpha.colored ? rendering_engine::gpu::attachment_formats::single_color(
                                   rendering_engine::translucent_shadow_format)
                             : rendering_engine::gpu::attachment_formats::depth_only(
                                   rendering_engine::gpu::texture_format::depth32_float);
    }
} // namespace

namespace rendering_engine
{
    shadow_light_block make_shadow_light_block(const core::math::mat4& view_projection, const frame_context& ctx)
    {
        shadow_light_block block{};
        block.light_view_projection = view_projection;
        block.camera_position = core::math::vec4{0.0f, 0.0f, 0.0f, 1.0f};
        if (ctx.active_camera != nullptr)
        {
            // The camera sits at the view's inverse translation, as the
            // scene pass's per-frame block places it (view_globals.cpp).
            const core::math::mat4 inverse_view = core::math::inverse(ctx.active_camera->view);
            const float* eye = inverse_view.data() + 12;
            block.camera_position = core::math::vec4{eye[0], eye[1], eye[2], 1.0f};
        }
        block.time = core::math::vec4{ctx.time_seconds, ctx.delta_seconds, 0.0f, 0.0f};
        block.wind = ctx.wind;
        return block;
    }

    instanced_shadow_pipeline create_instanced_shadow_pipeline(gpu::device& device,
                                                               gpu::bind_group_layout light_layout,
                                                               gpu::bind_group_layout draw_layout,
                                                               const gpu::depth_state& depth,
                                                               const gpu::blend_state& blend,
                                                               const gpu::rasterizer_state& rasterizer,
                                                               const gpu::depth_bias_state& depth_bias)
    {
        instanced_shadow_pipeline instanced{};

        instanced.vertex_shader =
            gpu::create_library_shader_module(device, "passes/shadow_instanced.hlsl", gpu::shader_stage::vertex);

        // Slot 0: the shared geometry, position only, stride supplied per
        // draw (the renderables' records differ in width).
        gpu::vertex_buffer_layout geometry_layout{};
        geometry_layout.stride = 0;
        geometry_layout.step_mode = gpu::vertex_step_mode::vertex;
        geometry_layout.attributes.push_back({position_location, 3, gpu::scalar_type::float32, 0});

        // Slot 1: the per-instance stream of mesh_instance records, laid
        // out exactly as instanced_material declares it — a mat4 as four
        // vec4 columns at the front of each record.
        gpu::vertex_buffer_layout instance_layout{};
        instance_layout.stride = instanced_material::instance_buffer_stride;
        instance_layout.step_mode = gpu::vertex_step_mode::instance;
        const auto vec4_size = static_cast<uint32_t>(4 * sizeof(float));
        for (uint32_t column = 0; column < 4; ++column)
        {
            instance_layout.attributes.push_back(
                {model_column0_location + column, 4, gpu::scalar_type::float32, column * vec4_size});
        }

        gpu::pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.vertex_shader = instanced.vertex_shader;
        pipeline_descriptor.vertex_buffers.push_back(geometry_layout);
        pipeline_descriptor.vertex_buffers.push_back(instance_layout);
        pipeline_descriptor.depth = depth;
        pipeline_descriptor.blend = blend;
        pipeline_descriptor.rasterizer = rasterizer;
        pipeline_descriptor.depth_bias = depth_bias;
        // The model matrices come from the vertex stream, but the pipeline
        // shares the other casters' layout (the light group, the draw-data
        // group and the draw index), so switching to it disturbs no binding.
        pipeline_descriptor.bind_group_layouts.push_back(light_layout);
        pipeline_descriptor.bind_group_layouts.push_back(draw_layout);
        pipeline_descriptor.push_constant_ranges.push_back(per_draw_push_constant_range());
        // Every shadow pass renders a depth32f shadow map alone.
        pipeline_descriptor.attachments = {gpu::attachment_formats::depth_only(gpu::texture_format::depth32_float)};
        instanced.pipeline = device.create_pipeline(pipeline_descriptor);

        return instanced;
    }

    void destroy_instanced_shadow_pipeline(gpu::device& device, instanced_shadow_pipeline& instanced)
    {
        if (instanced.pipeline.valid())
        {
            device.destroy(instanced.pipeline);
            instanced.pipeline = {};
        }
        if (instanced.vertex_shader.valid())
        {
            device.destroy(instanced.vertex_shader);
            instanced.vertex_shader = {};
        }
    }

    skinned_shadow_pipeline create_skinned_shadow_pipeline(gpu::device& device,
                                                           gpu::bind_group_layout light_layout,
                                                           gpu::bind_group_layout draw_layout,
                                                           const gpu::depth_state& depth,
                                                           const gpu::blend_state& blend,
                                                           const gpu::rasterizer_state& rasterizer,
                                                           const gpu::depth_bias_state& depth_bias)
    {
        skinned_shadow_pipeline skinned{};

        skinned.vertex_shader =
            gpu::create_library_shader_module(device, "passes/shadow_skinned.hlsl", gpu::shader_stage::vertex);

        // Slot 0: the skinned record's position, joint indices (four
        // uint16 values read as a uvec4) and weights; the stride comes with
        // each draw.
        using skin_vertex = assets::vertex_position_uv_normal_tangent_skin;
        gpu::vertex_buffer_layout geometry_layout{};
        geometry_layout.stride = 0;
        geometry_layout.step_mode = gpu::vertex_step_mode::vertex;
        geometry_layout.attributes.push_back({position_location, 3, gpu::scalar_type::float32, 0});
        gpu::vertex_attribute joints_attribute{
            joints_location, 4, gpu::scalar_type::uint16, static_cast<uint32_t>(offsetof(skin_vertex, joints))};
        joints_attribute.normalized = false;
        geometry_layout.attributes.push_back(joints_attribute);
        geometry_layout.attributes.push_back(
            {weights_location, 4, gpu::scalar_type::float32, static_cast<uint32_t>(offsetof(skin_vertex, weights))});

        gpu::pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.vertex_shader = skinned.vertex_shader;
        pipeline_descriptor.vertex_buffers.push_back(geometry_layout);
        pipeline_descriptor.depth = depth;
        pipeline_descriptor.blend = blend;
        pipeline_descriptor.rasterizer = rasterizer;
        pipeline_descriptor.depth_bias = depth_bias;
        pipeline_descriptor.bind_group_layouts.push_back(light_layout);
        pipeline_descriptor.bind_group_layouts.push_back(draw_layout);
        // The caster pushes its draw index, as a single draw does.
        pipeline_descriptor.push_constant_ranges.push_back(per_draw_push_constant_range());
        // Every shadow pass renders a depth32f shadow map alone.
        pipeline_descriptor.attachments = {gpu::attachment_formats::depth_only(gpu::texture_format::depth32_float)};
        skinned.pipeline = device.create_pipeline(pipeline_descriptor);

        return skinned;
    }

    void destroy_skinned_shadow_pipeline(gpu::device& device, skinned_shadow_pipeline& skinned)
    {
        if (skinned.pipeline.valid())
        {
            device.destroy(skinned.pipeline);
            skinned.pipeline = {};
        }
        if (skinned.vertex_shader.valid())
        {
            device.destroy(skinned.vertex_shader);
            skinned.vertex_shader = {};
        }
    }

    alpha_tested_shadow_pipeline make_alpha_tested_shadow_pipeline(gpu::bind_group_layout light_layout,
                                                                   gpu::bind_group_layout draw_layout,
                                                                   const gpu::depth_state& depth,
                                                                   const gpu::blend_state& blend,
                                                                   const gpu::rasterizer_state& rasterizer,
                                                                   const gpu::depth_bias_state& depth_bias)
    {
        alpha_tested_shadow_pipeline alpha{};
        alpha.light_layout = light_layout;
        alpha.draw_layout = draw_layout;
        alpha.depth = depth;
        alpha.blend = blend;
        alpha.rasterizer = rasterizer;
        alpha.depth_bias = depth_bias;
        return alpha;
    }

    alpha_tested_shadow_pipeline make_colored_shadow_pipeline(gpu::bind_group_layout light_layout,
                                                              gpu::bind_group_layout draw_layout)
    {
        // Every coloured caster in reach is drawn, wherever the opaque
        // ones lie: a receiver behind an opaque caster is in its shadow
        // anyway. Its texel's least transmittance and depth win, so the
        // order the casters are drawn in does not matter.
        gpu::depth_state depth{};
        depth.test_enabled = false;
        depth.write_enabled = false;
        depth.compare = gpu::compare_function::always;

        gpu::blend_state blend{};
        blend.enabled = true;
        blend.src = gpu::blend_factor::one;
        blend.dst = gpu::blend_factor::one;
        blend.op = gpu::blend_op::min;

        // Both faces filter the light through them.
        gpu::rasterizer_state rasterizer{};
        rasterizer.cull = gpu::cull_mode::none;
        rasterizer.front = gpu::front_face::counter_clockwise;
        rasterizer.polygon = gpu::polygon_mode::fill;

        alpha_tested_shadow_pipeline colored =
            make_alpha_tested_shadow_pipeline(light_layout, draw_layout, depth, blend, rasterizer, {});
        colored.colored = true;
        return colored;
    }

    namespace
    {
        // Builds the pipeline of @p item's template's own caster for its
        // per-material layout, caster keywords and @p cut into @p alpha.
        void prepare_template_caster(gpu::device& device,
                                     alpha_tested_shadow_pipeline& alpha,
                                     const draw_item& item,
                                     caster_cut cut)
        {
            const material_template& tmpl = item.mat->get_template();
            alpha_tested_shadow_pipeline::template_caster caster{};
            caster.material_layout = tmpl.per_material_layout();
            caster.keywords = material_template::shadow_caster_keywords(item.mat->variant_key().keywords);
            caster.translucent = translucent_of(cut);
            const gpu::shader_variant variant = tmpl.shadow_caster_variant(caster.keywords, caster.translucent);
            try
            {
                caster.vertex_shader = gpu::create_library_shader_module(device, variant, gpu::shader_stage::vertex);
                caster.fragment_shader =
                    gpu::create_library_shader_module(device, variant, gpu::shader_stage::fragment);
            }
            catch (const std::exception& error)
            {
                LOG_ERR("shadow casters: the shadow caster of the material template '%s' does not compile, so its "
                        "alpha-tested or translucent instances cast opaque: %s",
                        tmpl.name().c_str(),
                        error.what());
            }

            if (caster.vertex_shader.valid() && caster.fragment_shader.valid())
            {
                // Slot 0: position, uv and normal, stride supplied per draw
                // like the single-draw pipeline's.
                gpu::vertex_buffer_layout vertex_layout{};
                vertex_layout.stride = 0;
                vertex_layout.attributes.push_back({position_location, 3, gpu::scalar_type::float32, 0});
                vertex_layout.attributes.push_back({alpha_uv_location, 2, gpu::scalar_type::float32, alpha_uv_offset});
                vertex_layout.attributes.push_back(
                    {caster_normal_location, 3, gpu::scalar_type::float32, caster_normal_offset});
                // Any attribute of the template's own record past those (a
                // posed caster's joints), at the template's locations; the
                // pipeline declares those its caster reads.
                if (!tmpl.descriptor().vertex_layouts.empty())
                {
                    for (const gpu::vertex_attribute& attribute : tmpl.descriptor().vertex_layouts.front().attributes)
                    {
                        if (attribute.location > caster_normal_location &&
                            attribute.location != tmpl.descriptor().tangent_location)
                        {
                            vertex_layout.attributes.push_back(attribute);
                        }
                    }
                }

                gpu::pipeline_descriptor pipeline_descriptor{};
                pipeline_descriptor.vertex_shader = caster.vertex_shader;
                pipeline_descriptor.fragment_shader = caster.fragment_shader;
                pipeline_descriptor.vertex_buffers.push_back(vertex_layout);
                if ((caster.keywords & keyword_bit(material_keyword::instanced)) != 0)
                {
                    // Slot 1: the template's own instance records, at the
                    // locations its lit stage reads them at; the caster
                    // reads the model matrix's four columns at the front of
                    // each and, posed, the animation after them. A template
                    // without a layout of its own has mesh_instance records.
                    gpu::vertex_buffer_layout instance_layout = tmpl.descriptor().instance_layout;
                    if (instance_layout.attributes.empty())
                    {
                        instance_layout.stride = static_cast<uint32_t>(sizeof(mesh_instance));
                        instance_layout.step_mode = gpu::vertex_step_mode::instance;
                        const auto vec4_size = static_cast<uint32_t>(4 * sizeof(float));
                        for (uint32_t column = 0; column < 4; ++column)
                        {
                            instance_layout.attributes.push_back(
                                {caster_instance_location + column, 4, gpu::scalar_type::float32, column * vec4_size});
                        }
                    }
                    pipeline_descriptor.vertex_buffers.push_back(instance_layout);
                }
                pipeline_descriptor.depth = alpha.depth;
                pipeline_descriptor.blend = alpha.blend;
                pipeline_descriptor.rasterizer = alpha.rasterizer;
                pipeline_descriptor.depth_bias = alpha.depth_bias;
                pipeline_descriptor.bind_group_layouts.push_back(alpha.light_layout);
                pipeline_descriptor.bind_group_layouts.push_back(alpha.draw_layout);
                pipeline_descriptor.bind_group_layouts.push_back(caster.material_layout);
                pipeline_descriptor.push_constant_ranges.push_back(per_draw_push_constant_range());
                pipeline_descriptor.attachments = {caster_attachments(alpha)};
                caster.pipeline = device.create_pipeline(pipeline_descriptor);
            }
            // Kept when it failed too, so the pass does not try again every
            // frame.
            alpha.template_casters.push_back(caster);
        }
    } // namespace

    void prepare_alpha_tested_shadow_pipeline(gpu::device& device,
                                              alpha_tested_shadow_pipeline& alpha,
                                              const draw_item& item)
    {
        const caster_cut cut = cut_of(alpha, item);
        if (cut == caster_cut::none)
        {
            return;
        }
        if (item.mat->get_template().has_shadow_caster())
        {
            if (find_template_caster(alpha, item, cut) == nullptr)
            {
                prepare_template_caster(device, alpha, item, cut);
            }
            return;
        }
        // The standard material's stages are built against the first
        // layout a caster brings.
        const gpu::bind_group_layout layout = item.mat->get_template().per_material_layout();
        if (alpha.material_layout.valid() && alpha.material_layout != layout)
        {
            return;
        }
        // The fragment stage marks the pipeline as tried, built or not.
        gpu::shader_module& fragment_shader =
            cut == caster_cut::dithered ? alpha.dithered_fragment_shader : alpha.fragment_shader;
        if (fragment_shader.valid())
        {
            return;
        }

        if (!alpha.vertex_shader.valid())
        {
            alpha.vertex_shader =
                gpu::create_library_shader_module(device, "passes/shadow_alpha.hlsl", gpu::shader_stage::vertex);
        }
        fragment_shader = gpu::create_library_shader_module(
            device,
            gpu::shader_variant{"passes/shadow_alpha.hlsl", translucent_shadow_defines(translucent_of(cut))},
            gpu::shader_stage::fragment);

        // Slot 0: position and uv, stride supplied per draw like the
        // single-draw pipeline's.
        gpu::vertex_buffer_layout vertex_layout{};
        vertex_layout.stride = 0;
        vertex_layout.attributes.push_back({position_location, 3, gpu::scalar_type::float32, 0});
        vertex_layout.attributes.push_back({alpha_uv_location, 2, gpu::scalar_type::float32, alpha_uv_offset});

        alpha.material_layout = layout;

        gpu::pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.vertex_shader = alpha.vertex_shader;
        pipeline_descriptor.fragment_shader = fragment_shader;
        pipeline_descriptor.vertex_buffers.push_back(vertex_layout);
        pipeline_descriptor.depth = alpha.depth;
        pipeline_descriptor.blend = alpha.blend;
        pipeline_descriptor.rasterizer = alpha.rasterizer;
        pipeline_descriptor.depth_bias = alpha.depth_bias;
        pipeline_descriptor.bind_group_layouts.push_back(alpha.light_layout);
        pipeline_descriptor.bind_group_layouts.push_back(alpha.draw_layout);
        pipeline_descriptor.bind_group_layouts.push_back(alpha.material_layout);
        pipeline_descriptor.push_constant_ranges.push_back(per_draw_push_constant_range());
        if (alpha.colored)
        {
            pipeline_descriptor.attachments = {caster_attachments(alpha)};
        }
        (cut == caster_cut::dithered ? alpha.dithered_pipeline : alpha.pipeline) =
            device.create_pipeline(pipeline_descriptor);
    }

    gpu::pipeline alpha_tested_shadow_pipeline_for(const alpha_tested_shadow_pipeline& alpha, const draw_item& item)
    {
        const caster_cut cut = cut_of(alpha, item);
        if (cut == caster_cut::none)
        {
            return {};
        }
        if (item.mat->get_template().has_shadow_caster())
        {
            const alpha_tested_shadow_pipeline::template_caster* caster = find_template_caster(alpha, item, cut);
            return caster != nullptr ? caster->pipeline : gpu::pipeline{};
        }
        if (item.mat->get_template().per_material_layout() != alpha.material_layout)
        {
            return {};
        }
        return cut == caster_cut::dithered ? alpha.dithered_pipeline : alpha.pipeline;
    }

    void destroy_alpha_tested_shadow_pipeline(gpu::device& device, alpha_tested_shadow_pipeline& alpha)
    {
        for (alpha_tested_shadow_pipeline::template_caster& caster : alpha.template_casters)
        {
            for (gpu::shader_module* module : {&caster.vertex_shader, &caster.fragment_shader})
            {
                if (module->valid())
                {
                    device.destroy(*module);
                }
            }
            if (caster.pipeline.valid())
            {
                device.destroy(caster.pipeline);
            }
        }
        alpha.template_casters.clear();
        for (gpu::pipeline* pipeline : {&alpha.pipeline, &alpha.dithered_pipeline})
        {
            if (pipeline->valid())
            {
                device.destroy(*pipeline);
                *pipeline = {};
            }
        }
        for (gpu::shader_module* module : {&alpha.fragment_shader, &alpha.dithered_fragment_shader})
        {
            if (module->valid())
            {
                device.destroy(*module);
                *module = {};
            }
        }
        if (alpha.vertex_shader.valid())
        {
            device.destroy(alpha.vertex_shader);
            alpha.vertex_shader = {};
        }
        alpha.material_layout = {};
    }

    bool shadow_cullable(const draw_item& item, bool bounded)
    {
        return bounded && !item.instance_buffer.valid() && !item.indirect_buffer.valid() && item.index_buffer.valid() &&
               item.draw_index != no_draw_index && item.per_draw_bind_group.valid() && item.instance_count <= 1;
    }

    cull_batch_key shadow_batch_key(const draw_item& item, const alpha_tested_shadow_pipeline* alpha)
    {
        // Which of the dispatch's pipelines the caster takes: 0 single,
        // 1 skinned, 2 alpha-tested (the pipeline, with its material
        // group).
        const bool skinned = item.mat != nullptr && item.mat->is_skinned();
        const gpu::pipeline alpha_tested =
            skinned || alpha == nullptr ? gpu::pipeline{} : alpha_tested_shadow_pipeline_for(*alpha, item);
        const uint64_t kind = skinned ? 1u : (alpha_tested.valid() ? 2u : 0u);
        const uint64_t material_group =
            alpha_tested.valid() && item.mat != nullptr ? item.mat->per_material_bind_group().id : 0u;
        return {kind,
                material_group,
                (static_cast<uint64_t>(item.vertex_stride) << 32) | item.vertex_buffer.id,
                (static_cast<uint64_t>(item.index_format) << 32) | item.index_buffer.id,
                item.per_draw_bind_group.id,
                alpha_tested.id};
    }

    shadow_caster_dispatch::shadow_caster_dispatch(gpu::render_pass_encoder& encoder,
                                                   gpu::pipeline single_pipeline,
                                                   gpu::pipeline instanced_pipeline,
                                                   gpu::pipeline skinned_pipeline,
                                                   gpu::bind_group light_bind_group,
                                                   uint32_t light_offset,
                                                   const alpha_tested_shadow_pipeline* alpha)
        : m_encoder(encoder), m_single_pipeline(single_pipeline), m_instanced_pipeline(instanced_pipeline),
          m_skinned_pipeline(skinned_pipeline), m_light_bind_group(light_bind_group), m_light_offset(light_offset),
          m_alpha(alpha)
    {
    }

    bool shadow_caster_dispatch::bind_caster(const draw_item& item)
    {
        // An item with a per-instance stream carries its transforms there;
        // any other one needs its draw record.
        const bool instanced = item.instance_buffer.valid();
        if (!instanced && (item.draw_index == no_draw_index || !item.per_draw_bind_group.valid()))
        {
            // No model matrix to place the caster with: nothing sensible
            // could be rasterized into the map.
            return false;
        }
        if (item.indirect_buffer.valid() && !item.index_buffer.valid())
        {
            // Only the indexed path is drawn indirect.
            return false;
        }

        // A skinned caster is posed by the joint palette its record points
        // at in the draw-data group.
        const bool skinned = !instanced && item.mat != nullptr && item.mat->is_skinned();
        // A GPU-animated caster is posed by its template's caster alone: one
        // the pass has none for casts no shadow rather than its bind pose.
        if (gpu_animated(item) && (m_alpha == nullptr || !alpha_tested_shadow_pipeline_for(*m_alpha, item).valid()))
        {
            return false;
        }

        // Switch pipelines only when the item kind changes; the light group
        // is re-bound with it since every pipeline takes it at slot 0.
        // A skinned caster keeps the skinned pipeline; a rigid single draw,
        // or an instanced draw of a template with a caster of its own, can
        // take the alpha-tested one.
        const gpu::pipeline alpha_tested =
            skinned || m_alpha == nullptr ? gpu::pipeline{} : alpha_tested_shadow_pipeline_for(*m_alpha, item);
        gpu::pipeline wanted = instanced ? m_instanced_pipeline : (skinned ? m_skinned_pipeline : m_single_pipeline);
        if (alpha_tested.valid())
        {
            wanted = alpha_tested;
        }
        if (wanted != m_bound_pipeline)
        {
            m_encoder.set_pipeline(wanted);
            m_encoder.set_bind_group(0, m_light_bind_group, {&m_light_offset, 1});
            m_bound_pipeline = wanted;
            m_bound_material_group = {};
            m_bound_draw_group = {};
        }
        if (alpha_tested.valid() && item.mat != nullptr)
        {
            // The caster's own material group: what its cut-out reads.
            const gpu::bind_group material_group = item.mat->per_material_bind_group();
            if (material_group != m_bound_material_group)
            {
                m_encoder.set_bind_group(alpha_material_slot, material_group);
                m_bound_material_group = material_group;
            }
        }
        return true;
    }

    void shadow_caster_dispatch::draw_batch(const draw_item& item,
                                            const gpu_culling& culling,
                                            uint32_t batch,
                                            uint32_t record_set)
    {
        if (!bind_caster(item))
        {
            return;
        }
        // Every draw of the batch names its record by its first instance.
        draw_item batch_item = item;
        batch_item.draw_index = 0;
        bind_per_draw(m_encoder, batch_item, draw_slot, m_bound_draw_group);
        m_encoder.set_vertex_buffer(0, item.vertex_buffer, 0, item.vertex_stride);
        m_encoder.set_index_buffer(item.index_buffer, item.index_format);
        culling.draw(m_encoder, batch, record_set);
    }

    void shadow_caster_dispatch::draw(const draw_item& item)
    {
        if (!bind_caster(item))
        {
            return;
        }
        const bool instanced = item.instance_buffer.valid();

        m_encoder.set_vertex_buffer(0, item.vertex_buffer, 0, item.vertex_stride);
        if (instanced)
        {
            // The instance stream at vertex slot 1 carries the transforms.
            m_encoder.set_vertex_buffer(1, item.instance_buffer, 0, item.instance_stride);
        }
        else
        {
            // The same record the scene pass reads, through the same
            // draw-data group.
            bind_per_draw(m_encoder, item, draw_slot, m_bound_draw_group);
        }

        if (item.index_buffer.valid())
        {
            m_encoder.set_index_buffer(item.index_buffer, item.index_format);
            if (item.indirect_buffer.valid())
            {
                // The indirect record carries the index and instance counts.
                m_encoder.draw_indexed_indirect(item.indirect_buffer, 0);
            }
            else
            {
                m_encoder.draw_indexed(item.index_count, item.instance_count, item.first_index, item.vertex_offset);
            }
        }
        else
        {
            m_encoder.draw(item.vertex_count, item.instance_count, static_cast<uint32_t>(item.vertex_offset));
        }
    }

    cull_eye shadow_lod_eye(const frame_context& ctx)
    {
        if (ctx.active_camera == nullptr)
        {
            return {};
        }
        return camera_cull_eye(
            ctx.active_camera->world, ctx.active_camera->projection, ctx.viewport_height, ctx.lod_error_pixels, false);
    }

    shadow_culling::shadow_culling(gpu::device& device, const char* name, bool enabled)
    {
        if (enabled)
        {
            m_culling = std::make_unique<gpu_culling>(device, name);
        }
    }

    shadow_culling::~shadow_culling() = default;

    void shadow_culling::begin()
    {
        m_plan.clear();
        m_walks.clear();
        m_cluster_buffer = {};
        m_active = false;
    }

    void shadow_culling::add_view(std::span<const draw_item> items,
                                  std::span<const uint32_t> reaching,
                                  std::span<const core::math::aabb> bounds,
                                  std::span<const uint8_t> bounded,
                                  const alpha_tested_shadow_pipeline* alpha,
                                  std::span<const shadow_caster_clusters> clusters)
    {
        if (m_culling == nullptr || !m_culling->supported())
        {
            return;
        }
        const auto view = static_cast<uint32_t>(m_walks.size());
        if (m_view_items.size() <= view)
        {
            m_view_items.resize(view + 1);
        }
        m_view_items[view].assign(reaching.begin(), reaching.end());
        m_candidates.assign(reaching.size(), cull_candidate{});
        for (std::size_t k = 0; k < reaching.size(); ++k)
        {
            const uint32_t index = reaching[k];
            const draw_item& item = items[index];
            cull_candidate& candidate = m_candidates[k];
            candidate.eligible = shadow_cullable(item, bounded[index] != 0);
            if (!candidate.eligible)
            {
                continue;
            }
            candidate.key = shadow_batch_key(item, alpha);
            candidate.bounds = bounds[index];
            candidate.index_count = item.index_count;
            candidate.first_index = item.first_index;
            candidate.base_vertex = item.vertex_offset;
            candidate.draw_index = item.draw_index;
            if (index < clusters.size())
            {
                const shadow_caster_clusters& caster = clusters[index];
                if (caster.count > 0 && caster.buffer.valid() &&
                    (!m_cluster_buffer.valid() || caster.buffer == m_cluster_buffer))
                {
                    m_cluster_buffer = caster.buffer;
                    candidate.first_cluster = caster.first;
                    candidate.cluster_count = caster.count;
                    candidate.world = caster.world;
                    candidate.world_scale = caster.world_scale;
                    candidate.cone_cull = false;
                }
            }
        }
        m_walks.push_back(m_plan.add_view(m_candidates, view));
    }

    void shadow_culling::upload(std::span<const core::math::mat4> view_projections, const cull_eye& main_eye)
    {
        if (m_culling == nullptr || !m_culling->supported() || m_plan.batches().empty())
        {
            return;
        }
        // Every view picks the main view's levels.
        m_eyes.assign(view_projections.size(), main_eye);
        m_culling->set_cluster_buffer(m_cluster_buffer);
        m_culling->upload(m_plan, view_projections, m_eyes);
        m_active = true;
    }

    void shadow_culling::cull(gpu::command_encoder& encoder)
    {
        if (m_active)
        {
            m_culling->cull(encoder, cull_phase::single, 0, nullptr);
        }
    }

    void
    shadow_culling::draw_view(shadow_caster_dispatch& dispatch, std::span<const draw_item> items, uint32_t view) const
    {
        const std::vector<uint32_t>& reaching = m_view_items[view];
        for (const cull_segment& segment : m_plan.segments(m_walks[view]))
        {
            if (segment.batch)
            {
                dispatch.draw_batch(
                    items[reaching[m_plan.batch_candidate(segment.index)]], *m_culling, segment.index, 0);
            }
            else
            {
                dispatch.draw(items[reaching[segment.index]]);
            }
        }
    }

    uint32_t shadow_culling::draw_calls(uint32_t view) const
    {
        return static_cast<uint32_t>(m_plan.segments(m_walks[view]).size());
    }
} // namespace rendering_engine
