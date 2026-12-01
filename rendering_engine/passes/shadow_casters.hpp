// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shadow_casters.hpp
 * @brief The instanced and skinned depth-only pipelines and the caster
 *        dispatch shared by the directional, omni and spot shadow passes.
 */

#pragma once

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/renderables/draw_item.hpp>

namespace rendering_engine::gpu
{
    struct device;
    struct render_pass_encoder;
} // namespace rendering_engine::gpu

namespace rendering_engine
{
    /**
     * @brief The instanced twin of a shadow pass's depth-only pipeline.
     *
     * The single-draw shadow pipeline takes each caster's model matrix from
     * its draw record, read through the draw-data group at slot 1. An
     * instanced draw's record is unused: its transforms travel in the
     * per-instance vertex stream it binds at vertex slot 1 (four vec4 model
     * columns, then a tint; see @ref mesh_instance) and it draws
     * indexed-indirect. The instanced pipeline still declares the draw-data
     * group and the draw index, so its layout matches the other casters'.
     * This
     * pipeline reads the same stream through
     * @c shaders/passes/shadow_instanced.vert.glsl, so instanced batches
     * cast with the same light view-projection and fixed-function state as
     * every other caster.
     */
    struct instanced_shadow_pipeline
    {
        gpu::shader_module vertex_shader{};
        gpu::pipeline pipeline{};
    };

    // Builds the instanced pipeline on @p device (vertex stage only: the
    // depth-only target has no colour attachment) over @p light_layout at
    // slot 0 and the given depth / blend / rasterizer / depth-bias state,
    // which the caller passes unchanged from its single-draw pipeline so
    // both rasterize identically.
    instanced_shadow_pipeline create_instanced_shadow_pipeline(gpu::device& device,
                                                               gpu::bind_group_layout light_layout,
                                                               gpu::bind_group_layout draw_layout,
                                                               const gpu::depth_state& depth,
                                                               const gpu::blend_state& blend,
                                                               const gpu::rasterizer_state& rasterizer,
                                                               const gpu::depth_bias_state& depth_bias);

    // Releases the pipeline and its vertex shader on @p device, the one
    // they were built on; no-op for invalid handles.
    void destroy_instanced_shadow_pipeline(gpu::device& device, instanced_shadow_pipeline& instanced);

    /**
     * @brief The skinned twin of a shadow pass's depth-only pipeline.
     *
     * A skinned caster pushes its draw index like any single draw, and its
     * record points at its joint palette in the draw-data group at slot 1;
     * the pipeline reads the position, joint indices and weights of the
     * skinned record (@c assets::vertex_position_uv_normal_tangent_skin)
     * through @c shaders/passes/shadow_skinned.vert.glsl, which skins the
     * vertex as the standard material's skinning variant does.
     */
    struct skinned_shadow_pipeline
    {
        gpu::shader_module vertex_shader{};
        gpu::pipeline pipeline{};
    };

    // Builds the skinned pipeline on @p device over @p light_layout at slot
    // 0 and @p draw_layout (the draw-data group) at slot 1, with the same
    // fixed-function state the caller's single-draw pipeline uses.
    skinned_shadow_pipeline create_skinned_shadow_pipeline(gpu::device& device,
                                                           gpu::bind_group_layout light_layout,
                                                           gpu::bind_group_layout draw_layout,
                                                           const gpu::depth_state& depth,
                                                           const gpu::blend_state& blend,
                                                           const gpu::rasterizer_state& rasterizer,
                                                           const gpu::depth_bias_state& depth_bias);

    // Releases the pipeline and its vertex shader on @p device,
    // the one they were built on; no-op for invalid handles.
    void destroy_skinned_shadow_pipeline(gpu::device& device, skinned_shadow_pipeline& skinned);

    /**
     * @brief The alpha-tested twin of a shadow pass's depth-only pipeline.
     *
     * A caster whose material is alpha-tested (@ref material::is_alpha_tested,
     * the standard material's @c ALPHA_TEST variant) is cut out of the
     * shadow map as the scene pass cuts it out of the image: this pipeline
     * reads the texture coordinate beside the position
     * (@c shaders/passes/shadow_alpha.vert.glsl) and discards in a fragment
     * stage below the material's cutoff (@c shadow_alpha.frag.glsl). It
     * binds the light group at slot 0, the draw-data group at slot 1 and the
     * caster's own per-material group at slot 2, so it is built against
     * that group's layout: on the
     * first alpha-tested caster a pass meets (@ref
     * prepare_alpha_tested_shadow_pipeline), not at construction. Its
     * depth, blend, rasterizer and depth-bias state are the pass's
     * single-draw pipeline's, so cut-out casters rasterize like every
     * other one.
     */
    struct alpha_tested_shadow_pipeline
    {
        gpu::bind_group_layout light_layout{};
        gpu::bind_group_layout draw_layout{};
        gpu::depth_state depth{};
        gpu::blend_state blend{};
        gpu::rasterizer_state rasterizer{};
        gpu::depth_bias_state depth_bias{};

        gpu::shader_module vertex_shader{};
        gpu::shader_module fragment_shader{};

        // The per-material layout @ref pipeline was built against; a
        // caster whose material binds another layout casts opaque.
        gpu::bind_group_layout material_layout{};
        gpu::pipeline pipeline{};
    };

    // Records the state the alpha-tested pipeline is built with; the
    // caller passes the same state as its single-draw pipeline. Builds
    // nothing on the device yet.
    alpha_tested_shadow_pipeline make_alpha_tested_shadow_pipeline(gpu::bind_group_layout light_layout,
                                                                   gpu::bind_group_layout draw_layout,
                                                                   const gpu::depth_state& depth,
                                                                   const gpu::blend_state& blend,
                                                                   const gpu::rasterizer_state& rasterizer,
                                                                   const gpu::depth_bias_state& depth_bias);

    // Makes @p alpha ready to draw @p item when it is an alpha-tested
    // caster: builds the shaders on first use and the pipeline against the
    // per-material layout of the item's material (once; a second layout
    // is not built and its casters cast opaque). Called from a pass's
    // prepare, for every caster it collects; a no-op for any other item.
    void prepare_alpha_tested_shadow_pipeline(gpu::device& device,
                                              alpha_tested_shadow_pipeline& alpha,
                                              const draw_item& item);

    // Releases the pipeline and its shaders on @p device; no-op for
    // invalid handles.
    void destroy_alpha_tested_shadow_pipeline(gpu::device& device, alpha_tested_shadow_pipeline& alpha);

    /**
     * @brief Records caster draw items into an open shadow render pass.
     *
     * Picks the single-draw, the instanced or the skinned pipeline per item
     * (an item with a per-instance stream is an instanced batch, one whose
     * material skins a skinned caster), binding the light
     * bind group at slot 0, with the light block's dynamic offset, again
     * whenever the pipeline changes, and issues
     * the matching draw — indexed-indirect when the item carries an
     * indirect command, else with the item's own counts and geometry
     * offsets. A single draw pushes its draw index and binds the draw-data
     * group at slot 1 (@ref bind_per_draw), reading the very record the
     * scene pass does, joint palette included. A rigid single draw whose material is
     * alpha-tested draws with the alpha-tested pipeline when one was
     * prepared for its material's layout, with its per-material group at
     * slot 2. Items that carry neither a
     * draw record nor an instance stream have no model matrix to cast
     * with, and are skipped.
     */
    class shadow_caster_dispatch
    {
    public:
        shadow_caster_dispatch(gpu::render_pass_encoder& encoder,
                               gpu::pipeline single_pipeline,
                               gpu::pipeline instanced_pipeline,
                               gpu::pipeline skinned_pipeline,
                               gpu::bind_group light_bind_group,
                               uint32_t light_offset,
                               const alpha_tested_shadow_pipeline* alpha = nullptr);

        void draw(const draw_item& item);

    private:
        // The alpha-tested pipeline, when @p item is a single draw it can
        // cut out; invalid otherwise.
        gpu::pipeline alpha_tested_pipeline(const draw_item& item) const;

        gpu::render_pass_encoder& m_encoder;
        gpu::pipeline m_single_pipeline{};
        gpu::pipeline m_instanced_pipeline{};
        gpu::pipeline m_skinned_pipeline{};
        gpu::bind_group m_light_bind_group{};
        // The light block's offset in the device's upload buffer, the
        // light group's dynamic offset.
        uint32_t m_light_offset{0};

        const alpha_tested_shadow_pipeline* m_alpha{nullptr};

        // The per-material group bound at slot 2 under the alpha-tested
        // pipeline; invalid while none is.
        gpu::bind_group m_bound_material_group{};

        // The draw-data group bound at slot 1 since the last pipeline
        // switch; invalid while none is.
        gpu::bind_group m_bound_draw_group{};

        // The pipeline currently set on the encoder; invalid until the
        // first draw.
        gpu::pipeline m_bound_pipeline{};
    };
} // namespace rendering_engine
