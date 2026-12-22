// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shadow_casters.hpp
 * @brief The instanced and skinned depth-only pipelines and the caster
 *        dispatch shared by the directional and local-light shadow passes.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/passes/cull_plan.hpp>
#include <rendering_engine/passes/gpu_culling.hpp>
#include <rendering_engine/passes/pass_view_state.hpp>
#include <rendering_engine/renderables/draw_item.hpp>
#include <rendering_engine/wind/wind_field.hpp>

namespace rendering_engine::gpu
{
    struct device;
    struct command_encoder;
    struct render_pass_encoder;
} // namespace rendering_engine::gpu

namespace rendering_engine
{
    struct mesh_draw;
    struct frame_context;

    /**
     * @brief The eye a shadow view picks the clusters' levels by: the view's
     *        active camera's (@ref camera_cull_eye, without a cone test), so
     *        a caster casts the levels the camera draws; the finest level
     *        without a camera.
     */
    ALPHA_API cull_eye shadow_lod_eye(const frame_context& ctx);

    class gpu_culling;
    struct frame_context;

    /**
     * @brief The light block every pipeline of the shadow passes reads at
     *        binding 0 of group 0 (@c shaders/include/shadow_light.hlsli).
     *
     * Each cascade of the directional shadow pass and each tile of the
     * local-light shadow atlas uploads its own and binds it with its
     * offset. Beside the light's view-projection it carries what a
     * template's own shadow caster may read of the frame
     * (@ref material_template_descriptor::shadow_caster): the position of
     * the camera the view renders with, the clock and the wind, as the scene
     * pass's per-frame block does.
     */
    struct shadow_light_block
    {
        core::math::mat4 light_view_projection{};
        /** @brief xyz the camera's world position, w = 1. */
        core::math::vec4 camera_position{};
        /** @brief x seconds since the start, y this frame's delta. */
        core::math::vec4 time{};
        /** @brief The scene's wind, all zero without one. */
        wind_block wind{};
    };
    static_assert(sizeof(shadow_light_block) == 672, "shadow_light_block must match shadow_light.hlsli's LightFrame");

    /**
     * @brief The light block of the cascade or tile whose view-projection is
     *        @p view_projection, in the frame @p ctx describes: the camera
     *        at the origin when the view has none.
     */
    shadow_light_block make_shadow_light_block(const core::math::mat4& view_projection, const frame_context& ctx);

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
     * @c shaders/passes/shadow_instanced.hlsl, so instanced batches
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
     * through @c shaders/passes/shadow_skinned.hlsl, which skins the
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
     * @brief The alpha-tested twins of a shadow pass's depth-only pipeline.
     *
     * A caster whose material is alpha-tested (@ref material::is_alpha_tested,
     * the @c ALPHA_TEST variant) is cut out of the shadow map as the scene
     * pass cuts it out of the image. A template that names its own shadow
     * caster (@ref material_template::has_shadow_caster, a material
     * graph's) casts through a pipeline of its caster's stages, one per
     * per-material layout and caster keywords
     * (@ref material_template::shadow_caster_keywords), in
     * @ref template_casters; an instanced draw of such a template casts
     * through one compiled with @c INSTANCED, which reads its per-instance
     * stream at vertex slot 1. Any other alpha-tested caster takes the
     * pipeline that reads the standard material's block: it reads the
     * texture coordinate beside the position
     * (@c shaders/passes/shadow_alpha.hlsl) and discards in a fragment
     * stage below the material's cutoff (@c shadow_alpha.hlsl). Each binds
     * the light group at slot 0, the draw-data group at slot 1 and the
     * caster's own per-material group at slot 2, so it is built against
     * that group's layout: on the first caster a pass meets that needs it
     * (@ref prepare_alpha_tested_shadow_pipeline), not at construction.
     * Their depth, blend, rasterizer and depth-bias state are the pass's
     * single-draw pipeline's, so cut-out casters rasterize like every
     * other one.
     *
     * A transparent caster that casts a translucent shadow
     * (@ref material::translucent_shadow, @c passes/translucent_shadow.hpp)
     * is cut out the same way, by the same stages compiled with the
     * translucent shadow's define (@ref translucent_shadow_defines): a
     * depth target's pipelines cut it dithered by its opacity, a coloured
     * caster among them, and the pipelines of a coloured target
     * (@ref make_colored_shadow_pipeline, the directional shadow pass's
     * transmittance map) draw a coloured caster's transmittance and depth
     * and cast nothing else.
     */
    struct alpha_tested_shadow_pipeline
    {
        /** @brief The pipeline of a template's own shadow caster, for one variant of it. */
        struct template_caster
        {
            // The template's per-material layout, the caster keywords and
            // the translucent shadow the pipeline was built for (opaque for
            // the alpha test's cut-out).
            gpu::bind_group_layout material_layout{};
            uint64_t keywords{0};
            translucent_shadow_mode translucent{translucent_shadow_mode::opaque};

            gpu::shader_module vertex_shader{};
            gpu::shader_module fragment_shader{};
            // Invalid when the caster's stages do not compile or the
            // device refuses the pipeline: its casters then cast opaque.
            gpu::pipeline pipeline{};
        };

        gpu::bind_group_layout light_layout{};
        gpu::bind_group_layout draw_layout{};
        gpu::depth_state depth{};
        gpu::blend_state blend{};
        gpu::rasterizer_state rasterizer{};
        gpu::depth_bias_state depth_bias{};

        // Whether the pipelines draw into a coloured target, the
        // transmittance map, rather than a depth-only shadow map: they
        // then cast the coloured casters alone.
        bool colored{false};

        gpu::shader_module vertex_shader{};
        gpu::shader_module fragment_shader{};

        // The per-material layout @ref pipeline was built against; a
        // caster whose template names no caster of its own and whose
        // material binds another layout casts opaque.
        gpu::bind_group_layout material_layout{};
        // The cut-out pipeline over the standard material's block, or a
        // coloured target's coloured one.
        gpu::pipeline pipeline{};

        // The dithered twin of @ref pipeline over the same layout, for a
        // depth target's translucent casters.
        gpu::shader_module dithered_fragment_shader{};
        gpu::pipeline dithered_pipeline{};

        // The templates' own casters built so far.
        std::vector<template_caster> template_casters;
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

    // The pipelines of the directional shadow pass's transmittance map:
    // a colour target its coloured casters write the light they let
    // through and their depth into, untested against any depth, with no
    // culling and the least of each channel kept (passes/translucent_shadow.hpp).
    // Builds nothing on the device yet.
    alpha_tested_shadow_pipeline make_colored_shadow_pipeline(gpu::bind_group_layout light_layout,
                                                              gpu::bind_group_layout draw_layout);

    // Makes @p alpha ready to draw @p item when it is an alpha-tested
    // caster, or one that casts a translucent shadow @p alpha's target
    // takes: for a template with a caster of its own, builds the caster's
    // pipeline for the item's per-material layout, caster keywords and
    // translucent shadow the first time they meet the pass; for any other,
    // builds the shaders on first use and the pipeline against the
    // per-material layout of the item's material (once; a second layout is
    // not built and its casters cast opaque). Called from a pass's prepare,
    // for every caster it collects; a no-op for any other item.
    void prepare_alpha_tested_shadow_pipeline(gpu::device& device,
                                              alpha_tested_shadow_pipeline& alpha,
                                              const draw_item& item);

    // The pipeline @p alpha cuts @p item out with, or draws its
    // translucent shadow with: its template's own caster, or the standard
    // one; invalid when the item is no rigid, alpha-tested or translucent
    // single draw (or instanced draw of a template with a caster of its
    // own) @p alpha's target takes, or none was prepared for it, and it
    // casts opaque.
    gpu::pipeline alpha_tested_shadow_pipeline_for(const alpha_tested_shadow_pipeline& alpha, const draw_item& item);

    // Releases the pipelines and their shaders on @p device; no-op for
    // invalid handles.
    void destroy_alpha_tested_shadow_pipeline(gpu::device& device, alpha_tested_shadow_pipeline& alpha);

    /**
     * @brief Whether a shadow pass can hand @p item to GPU culling: a
     *        single, indexed draw with a draw record and a draw-data group
     *        (not an instanced batch). @p bounded says whether the caster
     *        has world bounds to test.
     */
    bool shadow_cullable(const draw_item& item, bool bounded);

    /**
     * @brief The key a GPU-culled shadow batch shares (see @ref cull_plan):
     *        the pipeline @p item casts with (single, skinned or, when
     *        @p alpha has one for it, alpha-tested, with the material
     *        group), its buffers and its draw-data group.
     */
    cull_batch_key shadow_batch_key(const draw_item& item, const alpha_tested_shadow_pipeline* alpha);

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
     * alpha-tested, or an instanced one whose template casts through a
     * caster of its own, draws with the alpha-tested pipeline prepared for
     * it (@ref alpha_tested_shadow_pipeline_for), with its per-material
     * group at slot 2. Items that carry neither a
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

        /**
         * @brief Issues GPU-culled batch @p batch from record set
         *        @p record_set of @p culling, whose members all draw as
         *        @p item does (same pipeline, groups and buffers): binds
         *        @p item's state with a pushed draw index of 0 and lets each
         *        kept draw name its record by its first instance.
         */
        void draw_batch(const draw_item& item, const gpu_culling& culling, uint32_t batch, uint32_t record_set);

    private:
        // Binds the pipeline @p item casts with, the light group and, for
        // an alpha-tested caster, its material group; false when the item
        // cannot cast.
        bool bind_caster(const draw_item& item);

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

    /**
     * @brief GPU culling for a shadow pass's views (cascades or atlas
     *        tiles): every view's casters in one cull plan, one
     *        frustum-culling dispatch for all of them, and each view's walk.
     *
     * In prepare the pass hands each view's casters, in the order it draws
     * them, to @ref add_view (the items it collected, which of them reach
     * the view, and each one's bounds), then the views' view-projections to
     * @ref upload; in record it records @ref cull before its first render
     * pass and @ref draw_view inside each view's pass, which issues the
     * direct casters and the batches in that order. Runs of cullable
     * casters (@ref shadow_cullable) that cast with the same pipeline and
     * buffers (@ref shadow_batch_key) become one draw-count indirect call.
     * Inactive (the pass draws as before) when the setting is off, the
     * device cannot, or no view has a batch.
     */
    /**
     * @brief A shadow caster's clusters, for a shadow pass's GPU culling to
     *        cull one by one: the buffer they are in (the mesh arena's), the
     *        first and how many, and the world matrix that places them
     *        (@ref mesh_draw::cluster_buffer, @ref mesh_draw::first_cluster,
     *        @ref mesh_draw::cluster_count, @ref mesh_draw::world). A count of
     *        0 culls the caster whole.
     */
    struct shadow_caster_clusters
    {
        gpu::buffer buffer{};
        uint32_t first{0};
        uint32_t count{0};
        core::math::mat4 world{};
        // The world matrix's longest axis, which scales the clusters' errors.
        float world_scale{1.0f};
    };

    class shadow_culling
    {
    public:
        shadow_culling(gpu::device& device, const char* name, bool enabled);
        ~shadow_culling();

        shadow_culling(const shadow_culling&) = delete;
        shadow_culling& operator=(const shadow_culling&) = delete;
        shadow_culling(shadow_culling&&) = delete;
        shadow_culling& operator=(shadow_culling&&) = delete;

        /** @brief Starts a frame's plan. */
        void begin();

        /**
         * @brief Adds the next view: @p items[@p reaching[k]] for each k, in
         *        that order, each with @p bounds and @p bounded and, when
         *        @p clusters is not empty, its clusters, at the same index of
         *        @p items. A caster with clusters in the plan's cluster buffer
         *        (the first such caster's) is culled cluster by cluster against
         *        the view's frustum, with no backface test, since a shadow view
         *        draws either face; a cluster hierarchy's caster casts the
         *        levels the main view draws (see @ref upload), so the shadow
         *        matches the surface it falls on.
         */
        void add_view(std::span<const draw_item> items,
                      std::span<const uint32_t> reaching,
                      std::span<const core::math::aabb> bounds,
                      std::span<const uint8_t> bounded,
                      const alpha_tested_shadow_pipeline* alpha,
                      std::span<const shadow_caster_clusters> clusters = {});

        /**
         * @brief Uploads the plan with one view-projection per view added,
         *        picking the clusters' levels for @p main_eye, the main
         *        camera's eye without a cone test (@ref camera_cull_eye).
         */
        void upload(std::span<const core::math::mat4> view_projections, const cull_eye& main_eye = {});

        /** @brief Whether this frame's casters go through the plan. */
        bool active() const noexcept
        {
            return m_active;
        }

        /** @brief Records this frame's culling dispatch. */
        void cull(gpu::command_encoder& encoder);

        /** @brief Draws view @p view's walk through @p dispatch. */
        void draw_view(shadow_caster_dispatch& dispatch, std::span<const draw_item> items, uint32_t view) const;

        /** @brief Draw calls view @p view's walk issues. */
        uint32_t draw_calls(uint32_t view) const;

        /** @brief This frame's plan: its members (with their clusters) and batches. */
        const cull_plan& plan() const noexcept
        {
            return m_plan;
        }

    private:
        std::unique_ptr<gpu_culling> m_culling;
        cull_plan m_plan;
        std::vector<cull_candidate> m_candidates;
        // Per view: its walk in the plan and the items its candidates are.
        std::vector<std::size_t> m_walks;
        std::vector<std::vector<uint32_t>> m_view_items;
        // The buffer this frame's clusters are in; invalid while no caster
        // brings clusters.
        gpu::buffer m_cluster_buffer{};
        // Every view's eye.
        std::vector<cull_eye> m_eyes;
        bool m_active{false};
    };

    /**
     * @brief What a shadow pass keeps for one view: its @ref shadow_culling,
     *        whose buffers the view's culling writes and reads within the
     *        frame, so two views never share them.
     */
    struct shadow_culling_view_state final : pass_view_state
    {
        shadow_culling_view_state(gpu::device& device, const char* name, bool enabled) : culling(device, name, enabled)
        {
        }

        shadow_culling culling;
    };
} // namespace rendering_engine
