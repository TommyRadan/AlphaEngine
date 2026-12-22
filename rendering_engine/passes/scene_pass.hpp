// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/lighting/packed_lights.hpp>
#include <rendering_engine/passes/cull_plan.hpp>
#include <rendering_engine/passes/depth_pyramid.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/gpu_culling.hpp>
#include <rendering_engine/passes/instance_culling.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/post/variable_rate_shading_pass.hpp>
#include <rendering_engine/passes/scene_color_copy.hpp>
#include <rendering_engine/passes/view_globals.hpp>
#include <rendering_engine/render_stats.hpp>
#include <rendering_engine/renderables/draw_item.hpp>

namespace core
{
    struct job_pool;
}

namespace rendering_engine
{
    /**
     * @brief 3D scene pass. Clears the HDR scene colour and depth (or
     *        loads the depth the @ref depth_prepass laid down this frame),
     *        layer-filters and frustum-culls the frame's mesh draws
     *        (@ref frame_context::scene_draws, one per mesh proxy) against
     *        the camera, collects the survivors' draw items, sorts them by
     *        @ref draw_item::sort_key (opaque by pipeline, material and
     *        depth bucket, then transmissive the same way; transparent
     *        back-to-front), and dispatches them. Every draw reaches the pass as a mesh
     *        proxy's @ref draw_item; @ref record runs no event listener.
     *
     * The per-frame uploads, the sorted draw list and the pipeline every
     * item binds are built once per frame by @ref prepare; @ref record
     * (and @ref record_depth_prepass, which the depth pre-pass calls
     * ahead of it through the published @ref scene_view_data) then only
     * encode from that list, so both passes draw the same items with the
     * same per-frame and per-draw data. The depth pre-pass publishes
     * @ref frame_resources::depth_prepass on the frames it runs, before
     * this pass prepares: the pass then resolves each pre-passed item's
     * depth-only twin (@ref material::depth_prepass_pipeline) for it,
     * loads the scene depth rather than clearing it and draws every
     * pre-passed item (@ref material::draws_in_depth_prepass) with its
     * @ref material::depth_prepassed_pipeline — depth writes off, a
     * nearer-or-equal test — so each covered pixel shades once; the other
     * items keep their ordinary variant.
     *
     * A frame whose draw list is longer than the parallel draw threshold
     * (@c rendering_engine::graphics_settings::parallel_draw_threshold) is recorded
     * in parallel: the sorted list is cut into contiguous chunks of at
     * least that many draws, at most one per recording thread (the job
     * pool's workers plus the main thread), the pass is begun with
     * @c render_pass_descriptor::parallel and every chunk is dispatched
     * into a secondary encoder of its own on a worker, in the list's
     * order, while the main thread helps and waits; the primary then
     * executes the secondaries in order, so the frame's draws land
     * exactly as the serial walk would issue them. Each chunk binds the
     * per-frame group and its pipelines itself, since bound state does
     * not carry into a secondary. Below the threshold, with it at 0 or
     * without workers the list is dispatched serially on the primary.
     * The shading pass and the depth pre-pass both take this path; the
     * render stats are tallied from the list in @ref prepare, so they are
     * the same either way.
     *
     * A mesh draw whose @ref mesh_draw::layer_mask shares no bit with the
     * camera's culling mask is skipped outright. Culling then skips those
     * whose @ref mesh_draw::bounds lie wholly outside the camera frustum; a
     * draw without bounds is always collected. The tallies land in
     * @ref render_stats::submitted / @ref render_stats::culled. Each
     * survivor's item is then keyed by @ref make_sort_key from the item's
     * material queue (opaque, transmissive or transparent), the view-space depth to the
     * draw's bounds centre, the item's pipeline and its material's rank,
     * so the final sort draws opaque geometry grouped by state — each
     * pipeline and material bound once, front-to-back within a group —
     * and transparent geometry back-to-front. The transparent surfaces that
     * blend order-independently (@ref material::draws_order_independent)
     * leave the list for one of their own, sorted by state, which this pass
     * does not draw: the order-independent transparency pass draws it
     * through @ref scene_view_data::order_independent.
     *
     * The transmissive queue holds the surfaces that refract what lies
     * behind them (@ref material::reads_scene_color). On a frame that
     * draws one, or a transparent surface that reads the copy, the pass
     * ends after the opaque queue, copies the scene colour and depth into
     * the view's @ref scene_color_copy, a mip chain the per-frame group
     * binds, and draws the transmissive and transparent queues in a pass
     * that loads the colour and depth. A view whose scene holds no such
     * surface makes no copy and binds in its place a black texel with
     * nothing behind it.
     *
     * Owns the per-frame bind-group layout (the @ref view_globals block at
     * binding 0, the packed lights block at binding 2, the local-light
     * storage buffer and the light cluster pass's grid and lists, all in
     * slot 0;
     * plus the directional cascade block and its depth array with the
     * comparison sampler, and the local-light shadow atlas with the storage
     * buffer of its tiles, at the numbers in gpu/shader_bindings.hpp).
     * The matching lit materials read the layout via
     * @ref frame_bind_group_layout so the pipeline and the runtime bind
     * group agree on slot shape. Every frame the pass publishes the layout
     * and its group, with the offsets of the frame's uniform blocks, as
     * @ref frame_resources::scene_view, for the passes that draw with the
     * scene's camera, lights and shadows later in the frame (the
     * volumetric fog, the debug pass) and for the depth pre-pass, which
     * records this pass's list through it.
     *
     * Draws into @ref frame_resources::scene_color and its depth; skipped
     * when no camera is attached.
     *
     * Its depth is a view's: reversed, near 1 and far 0, cleared to 0 and
     * tested with @ref view_depth_compare (view_depth.hpp).
     */

    struct scene_pass : pass, depth_prepass_source, order_independent_source
    {
        // The shadow passes that run ahead of this one publish their maps
        // and fits (@ref frame_resources::directional_shadow,
        // @c local_shadows): the maps (and the directional
        // comparison sampler, and the atlas's tiles buffer) go into the
        // per-frame bind group, rebuilt if one of them changes, and the
        // fitted matrices, biases and caster indices are uploaded each
        // frame (each shadowed local light's first tile into its packed
        // entry) so the lit materials can sample them. A shadow that is not
        // published disables that kind of shadowing.
        // @p stats is filled with this frame's draw statistics each record();
        // non-owning, owned by the renderer and surfaced to the debug
        // overlay. May be null to disable stats collection.
        // While temporal AA runs (@c frame_context::post.taa.enabled, which
        // can change from frame to frame) the pass applies the jitter the
        // renderer publishes in @ref frame_context::jitter to the
        // projection it uploads, and uploads an unjittered twin of the view
        // block for the overlay (see @ref m_overlay_frame_offsets).
        // @p parallel_draw_threshold is the draw count above which a frame
        // is recorded in parallel, and the fewest draws per chunk (see the
        // class comment); 0 keeps every frame serial. The chunks record on
        // @p jobs, whose workers set how many there are; null keeps every
        // frame serial too. @p local_light_budget is the most point and
        // spot lights a view packs (@ref frame_context::selected_lights
        // holds no more), which sizes the local-light storage buffer.
        // @p use_gpu_culling hands the opaque, indexed draws to GPU culling
        // (see @ref m_culling) where the device supports it.
        scene_pass(gpu::device& device,
                   core::job_pool* jobs,
                   render_stats* stats,
                   uint32_t parallel_draw_threshold,
                   uint32_t local_light_budget,
                   bool use_gpu_culling = false);
        ~scene_pass() override;

        scene_pass(const scene_pass&) = delete;
        scene_pass& operator=(const scene_pass&) = delete;

        // The per-frame group's layout (slot 0 of every lit material): the
        // view, the lights and their clusters, the shadows, the ambient
        // occlusion, the reflection probes, the decals, the screen-space
        // reflections' history and the baked lighting. Its texture slots
        // count against a stage's sampler limit beside the material's.
        static gpu::bind_group_layout_descriptor frame_layout_descriptor();

        // Whether an item of @p items from @p first on reads the scene colour
        // copy (@ref material::reads_scene_color): the transmissive queue's
        // and the transparent queue's alike, both drawn after the copy, so a
        // frame whose only refracting surfaces are blended still copies.
        static bool reads_scene_color_after(std::span<const draw_item> items, std::size_t first);

        // Builds this frame's state: resets the stats, (re)builds and
        // publishes the per-frame groups, uploads the per-frame blocks
        // (view_globals, lights, the shadow blocks — from the shadow
        // passes, which prepared ahead of this one), collects, keys and
        // sorts the draw list and resolves the pipeline every item binds
        // in each of the two dispatches, the depth pre-pass's included when
        // it published @ref frame_resources::depth_prepass. With no camera
        // it only resets the stats and leaves the list empty.
        void prepare(const frame_context& ctx) override;

        // Opens the scene pass over the HDR target and dispatches the
        // list @ref prepare built (in parallel above the threshold).
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::scene;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read_optional(frame_resources::directional_shadow);
            io.read_optional(frame_resources::local_shadows);
            // The lit materials shade each fragment with its cluster's
            // lights, so the clusters must be assigned first.
            io.read(frame_resources::light_clusters);
            // The lit materials darken their ambient light by it, on a
            // frame the ambient occlusion pass ran.
            io.read_optional(frame_resources::ambient_occlusion, gpu::resource_state::shader_read);
            // The lit materials take the sun's shadow from it, on a frame the
            // ray-traced shadow pass ran.
            io.read_optional(frame_resources::ray_traced_shadows, gpu::resource_state::shader_read);
            // The lit materials blend the probes the light clusters list.
            io.read_optional(frame_resources::reflection_probes);
            // The lit materials blend the decals of their fragment's cluster
            // from it, while a decal needs it.
            io.read_optional(frame_resources::decal_atlas, gpu::resource_state::shader_read);
            // The lit materials shape the point and spot lights by their IES
            // profiles from it, while a light names one.
            io.read_optional(frame_resources::light_profiles);
            // ... and multiply the lights' colours by their functions from
            // it, while a light names one.
            io.read_optional(frame_resources::light_functions);
            // The lit materials take the ray-traced reflections from it, on a
            // frame the ray-traced reflection pass ran.
            io.read_optional(frame_resources::ray_traced_reflections, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::ray_traced_reflection_depth, gpu::resource_state::shader_read);
            io.read_optional(frame_resources::screen_probe_irradiance, gpu::resource_state::shader_read);
            // Every surface with fog, and the passes that bind the per-frame
            // group after this one, sees through the air of the atmosphere
            // from it, on a frame the aerial perspective pass ran.
            io.read_optional(frame_resources::aerial_perspective, gpu::resource_state::shader_read);
            // The lit materials read their diffuse ambient from the lightmaps,
            // while a drawn mesh names one.
            io.read_optional(frame_resources::baked_lighting);
            // ... after the dynamic irradiance pass wrote the dynamic
            // volumes' probes into its pages, on a frame it did.
            io.read_optional(frame_resources::dynamic_irradiance_probes, gpu::resource_state::shader_read);
            // The lit materials trace their reflections through the view's
            // reflection history, on a frame the screen-space reflection
            // pass published it.
            io.read_optional(frame_resources::screen_space_reflections, gpu::resource_state::shader_read);
            // Loaded rather than cleared on frames the depth pre-pass ran.
            io.read_optional(frame_resources::depth_prepass);
            io.read_optional(frame_resources::scene_depth);
            io.write(frame_resources::scene_color, gpu::resource_state::render_target);
            io.write(frame_resources::scene_depth, gpu::resource_state::depth_write);
            io.write(frame_resources::scene_view);
        }

        // Draws this frame's pre-passed items (the opaque queue, filtered
        // by @ref material::draws_in_depth_prepass, front-to-back) through
        // their @ref material::depth_prepass_pipeline into a pass begun
        // on @p encoder with @p descriptor, a depth-only pass the
        // @ref depth_prepass describes over the scene depth attachment;
        // this pass begins and ends it, since above the threshold it is
        // begun for parallel recording and the items are dispatched from
        // worker threads like the shading pass's. Called by the depth
        // pre-pass while it records, on a frame it published
        // @ref frame_resources::depth_prepass for.
        void record_depth_prepass(gpu::command_encoder& encoder,
                                  const gpu::render_pass_descriptor& descriptor) const override;

        // The order-independent items @ref prepare set apart this frame,
        // and their draws, serially, with the per-frame group and the
        // pipelines it resolved, into a pass the order-independent
        // transparency pass began over its targets and the scene depth.
        std::size_t order_independent_count() const override;
        void draw_order_independent(gpu::render_pass_encoder& encoder) const override;

        // Layout for the per-frame bind group bound at slot 0 each
        // frame. The matching material's pipeline_descriptor must
        // reserve slot 0 for this layout.
        gpu::bind_group_layout frame_bind_group_layout() const;

        // The variable-rate shading pass whose classification of the view's
        // previous frame the opaque, not alpha-tested draws take their rate
        // from (its rate_image, as this pass's
        // render_pass_descriptor::shading_rate_image), or on a rate-map
        // device the opaque queue draws through (its rate_mapped, resolved
        // into the scene colour and depth before the other queues); null,
        // the default, shades everything at full rate. Non-owning: the
        // renderer keeps both in its pass list.
        void set_variable_rate_shading(const variable_rate_shading_pass* rates) noexcept
        {
            m_rates = rates;
        }

        // No resize override: the pass renders into the scene target the
        // renderer publishes each frame, and the jitter it applies arrives
        // through frame_context already scaled to the live target size.

    private:
        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        // The pool a parallel dispatch records its chunks on (null: none);
        // handed in by the renderer and outlives the pass.
        core::job_pool* m_jobs{nullptr};

        // Which of the two passes a @ref dispatch walk records for.
        enum class draw_phase
        {
            // The depth pre-pass: pre-passed items only, depth-only
            // variants.
            depth_prepass,
            // This pass: every item, pre-passed ones through their
            // depth-prepassed variants when the pre-pass ran this frame.
            shading,
        };

        // The pipelines one item of @ref m_items binds, resolved by
        // @ref prepare in the list's order (@ref m_pipelines): the one the
        // shading pass draws it with (its ordinary variant, or the
        // depth-prepassed twin on a pre-passed frame) and the depth-only
        // twin the pre-pass draws it with — invalid for an item the
        // pre-pass skips.
        struct item_pipelines
        {
            gpu::pipeline shading{};
            gpu::pipeline depth{};
            // The pipelines are the material's mesh twins, which draw the
            // clusters of the item's batch the GPU culling kept
            // (gpu_culling::draw_meshes).
            bool mesh{false};
            // The buffer the mesh stage reads the clusters' geometry from.
            gpu::buffer cluster_geometry{};
        };

        // The slot-1 group a mesh batch of record set @p record_set binds,
        // over the frame's draw records, the culling's buffers, the
        // clusters' geometry @p geometry and the vertices of @p vertices;
        // built on first use and again when any of them changes.
        gpu::bind_group mesh_group(uint32_t record_set, gpu::buffer vertices, gpu::buffer geometry) const;

        struct view_state;

        // (Re)builds @p state's per-frame group when it does not exist yet
        // or a shadow map, a light cluster or decal buffer, the ambient
        // occlusion, the ray-traced shadows, the probes, the decal atlas, the
        // reflection history or the baked lighting differs from the one it
        // was built with; a null shadow binds nothing for that kind, an
        // invalid @p ambient_occlusion or @p ray_traced_shadows the pass's
        // texel of no occlusion, null
        // @p reflection_probes no probes, an invalid @p decal_atlas the
        // pass's empty array, a null @p reflections the texel of no history
        // and a null @p baked_lighting the pass's empty pages and data, and an
        // invalid @p light_profiles or @p light_functions the pass's
        // one-layer stand-ins.
        // Called by @ref prepare.
        void update_frame_bind_groups(view_state& state,
                                      const light_cluster_data& clusters,
                                      const directional_shadow_data* shadow,
                                      const local_shadow_data* local_shadows,
                                      gpu::texture ambient_occlusion,
                                      gpu::texture ray_traced_shadows,
                                      const reflection_probe_data* reflection_probes,
                                      gpu::texture decal_atlas,
                                      const screen_space_reflection_data* reflections,
                                      const baked_lighting_data* baked_lighting,
                                      gpu::texture light_profiles,
                                      gpu::texture light_functions,
                                      gpu::texture ray_traced_reflections,
                                      gpu::texture ray_traced_reflection_depth,
                                      gpu::texture screen_probe_irradiance,
                                      gpu::texture aerial_perspective,
                                      gpu::texture scene_color_copy);

        // Makes @p state's copy of the opaque scene colour, at the view's
        // size, while a surface of the frame's scene draws that the camera
        // sees and reads it (@ref material::reads_scene_color), and
        // releases it while none does; returns the copy for the per-frame
        // group, or an invalid handle for the stand-in. Points
        // @ref m_color_copy at it. Called by @ref prepare.
        gpu::texture prepare_scene_color_copy(view_state& state, const frame_context& ctx);

        // Uploads this frame's view_globals (and its unjittered overlay
        // twin), lights and shadow blocks into the device's upload buffer,
        // and the local lights into @p state's buffer, and records their
        // offsets. Called by @ref prepare every frame; without a camera it
        // repeats the view's last view blocks.
        void upload_frame_blocks(view_state& state,
                                 const frame_context& ctx,
                                 const directional_shadow_data* shadow,
                                 const local_shadow_data* local_shadows);

        // The chunks a dispatch of @p draw_count items is cut into: 1 (a
        // serial walk on the primary) at or below the threshold, with the
        // threshold at 0, without a parallel-recording device or without
        // workers; otherwise draw_count / threshold contiguous chunks, at
        // least two and at most one per recording thread.
        uint32_t plan_chunks(size_t draw_count) const;

        // Begins @p descriptor's pass on @p encoder, dispatches the items of
        // @ref m_items in [@p begin, @p end) for @p phase — serially, or in
        // parallel through one secondary encoder per chunk (see the class
        // comment) — and ends the pass.
        void record_phase(gpu::command_encoder& encoder,
                          gpu::render_pass_descriptor descriptor,
                          draw_phase phase,
                          size_t begin,
                          size_t end) const;

        // Binds and draws @ref m_items in [@p first, @p last) for @p phase
        // into @p pass_encoder: the per-frame group once, the pipeline
        // when it changes, the per-material group when the instance
        // changes, then each item's per-draw block, vertex / index streams
        // and draw call. Reads only what @ref prepare left, so several
        // chunks run on several threads at once.
        void dispatch(gpu::render_pass_encoder& pass_encoder, draw_phase phase, size_t first, size_t last) const;
        // Records the frame through this frame's rate map (m_rate_mapped):
        // the opaque queue into its physical target, the resolve, and the
        // rest of the list over the scene colour and depth.
        void record_rate_mapped(gpu::command_encoder& encoder,
                                const gpu::render_pass_descriptor& descriptor,
                                const gpu::render_pass_descriptor& resume);
        // Sets the rate @p item shades at where the pass has a shading rate
        // image: the image's for the opaque queue's draws that are not
        // alpha-tested, full rate for the rest; @p coarse_bound is what the
        // encoder was last set to.
        void apply_shading_rate(gpu::render_pass_encoder& pass_encoder,
                                const draw_item& item,
                                draw_phase phase,
                                bool& coarse_bound) const;

        // Which steps of the GPU-culled walk a @ref dispatch_walk issues.
        enum class walk_part
        {
            // Every batch and every direct draw, in order.
            all,
            // The opaque queue: every batch and the direct draws before
            // @ref m_opaque_end (the first phase of two).
            opaque,
            // Every batch, then the direct draws from @ref m_opaque_end on
            // (the second phase of two).
            rest,
            // Every batch alone (the second phase of two, on a frame that
            // copies the scene colour before the direct draws after the
            // opaque queue).
            second_batches,
            // The direct draws from @ref m_opaque_end on alone: the
            // transmissive and transparent queues, after the scene colour
            // copy.
            after_opaque,
        };

        // Builds this frame's cull plan from @ref m_items and uploads it,
        // when GPU culling runs (@ref m_gpu_culled). Called by
        // @ref prepare once the pipelines are resolved.
        void plan_gpu_culling(const frame_context& ctx);

        // Hands every instanced draw of this frame's list to the view's
        // instance culling, which points it at the instances the view's
        // frustum holds. Called by @ref prepare once the list is sorted.
        void plan_instance_culling();

        // Begins @p descriptor's pass on @p encoder and issues @p part of
        // this frame's cull walk for @p phase, drawing each batch from
        // record set @p record_set, then ends the pass.
        void record_walk(gpu::command_encoder& encoder,
                         const gpu::render_pass_descriptor& descriptor,
                         draw_phase phase,
                         walk_part part,
                         uint32_t record_set) const;

        // The per-frame layout, created at construction. Each view keeps
        // a group over it (view_state), built by the view's first
        // prepare() and released with the view. The group's three uniform
        // blocks are slices of the device's upload buffer that prepare()
        // uploads every frame: the @ref view_globals block (camera
        // matrices, viewport, clock, jitter and fog) at binding 0, the
        // packed @ref gpu_lights block at binding 2, and the directional
        // shadow block. It also holds the view's local lights buffer,
        // the light cluster pass's buffers for the view, the shadow maps
        // and the local shadow atlas's tiles. The group is bound at slot 0 with
        // @ref m_frame_offsets.
        gpu::bind_group_layout m_frame_layout{};

        // The one-tile buffer the per-frame group binds as the shadow tiles
        // on a frame no local shadow pass publishes its own.
        gpu::buffer m_no_shadow_tiles{};

        // The inactive header the per-frame group binds as the virtual
        // shadow map on a frame no virtual shadow pass publishes its own.
        gpu::buffer m_no_virtual_shadow{};

        // What the per-frame group binds as the shadow transmittance map
        // before the directional shadow pass has one: a one-layer array,
        // never read while the shadow block says it holds no caster.
        gpu::texture m_no_shadow_transmittance{};

        // The texel the per-frame group binds as the ambient occlusion on a
        // frame no ambient occlusion pass publishes it: full visibility at a
        // view depth no surface has, so the lit materials darken nothing.
        gpu::texture m_no_ambient_occlusion{};

        // The probe records the per-frame group binds on a view no
        // renderer publishes probes to.
        gpu::buffer m_no_reflection_probes{};

        // What the per-frame group binds as the decal atlas before any
        // decal needed one: a one-layer array no cluster's decal names.
        gpu::texture m_no_decal_atlas{};
        // The light profile array bound while no light names a profile, a
        // layer no light reads.
        gpu::texture m_no_light_profiles{};
        // The ray-traced reflections' stand-ins while the pass does not run:
        // a texel of no reflection and one of no traced depth.
        gpu::texture m_no_ray_traced_reflections{};
        gpu::texture m_no_ray_traced_reflection_depth{};
        gpu::texture m_no_screen_probe_irradiance{};
        // The aerial perspective volume's stand-in while the view has none.
        gpu::texture m_no_aerial_perspective{};
        // Which layer of the published profile atlas holds which profile,
        // for this frame's packing; null while none is published.
        const light_profile_layers* m_light_profile_layers{nullptr};
        // The light-function array bound while no light names a function,
        // and the published atlas's layers for this frame's packing.
        gpu::texture m_no_light_functions{};
        const light_function_layers* m_light_function_layers{nullptr};
        // The lightmap pages and baked lighting data bound while the renderer
        // publishes none.
        gpu::texture m_no_lightmaps{};
        gpu::buffer m_no_baked_data{};

        // The history texel the per-frame group binds on a frame no
        // screen-space reflection pass publishes its history, when the
        // per-frame block's reflection settings trace nothing.
        gpu::texture m_no_reflection_history{};

        // The texel the per-frame group binds as the scene colour copy while
        // no surface of the view reads it, and the clamped trilinear sampler
        // the group binds for the reflection history, which the copy is read
        // through as well.
        gpu::texture m_no_scene_color_copy{};
        gpu::sampler m_screen_sampler{};

        // The group of the view being drawn, picked by prepare().
        gpu::bind_group m_frame_bind_group{};

        // This frame's block offsets, in binding order (view_globals,
        // lights and directional shadow).
        std::array<uint32_t, scene_frame_block_count> m_frame_offsets{};

        // The same offsets with the view block unjittered, for passes that
        // draw after the TAA resolve (the debug pass), which would
        // otherwise show the projection jitter as an un-averaged sub-pixel
        // wobble. Equal to @ref m_frame_offsets when temporal-AA jitter is
        // off.
        std::array<uint32_t, scene_frame_block_count> m_overlay_frame_offsets{};

        // Non-owning; filled each prepare() of the primary view
        // (frame_context::primary_view) with its draw stats.
        // Owned by the renderer, which outlives the pass. Null
        // disables collection.
        render_stats* m_stats{nullptr};

        // Reused across frames so the underlying allocation persists.
        // The sorted list and, in the same order, the pipelines each item
        // binds; @ref m_depth_item_end is one past the last item the
        // pre-pass draws (the list sorts the opaque queue first, so the
        // pre-passed items are a prefix bar the ones their material opts
        // out of). Written by @ref prepare, read by the dispatches.
        std::vector<draw_item> m_items;
        std::vector<item_pipelines> m_pipelines;
        size_t m_depth_item_end{0};

        // The order-independent items, sorted by state, and the pipeline
        // each draws with, set apart from @ref m_items by @ref prepare.
        std::vector<draw_item> m_order_independent_items;
        std::vector<gpu::pipeline> m_order_independent_pipelines;

        // Scratch for @ref prepare's sort, reused across frames: the items
        // as collected, their sort entries, and the rank of each material
        // instance, in the order the frame first met it.
        std::vector<draw_item> m_collected;
        std::vector<draw_sort_entry> m_sort_entries;

        // The marks of this frame's spatial-index query (scene_index::query),
        // indexed by proxy handle index.
        std::vector<uint8_t> m_marks;
        std::unordered_map<const material*, uint32_t> m_material_ranks;

        // How many local lights a view's buffer holds.
        uint32_t m_local_light_budget{1};

        // Scratch for packing the local lights, reused across frames.
        std::vector<gpu_local_light> m_local_lights;

        // Draw count above which a dispatch is recorded in parallel and
        // the fewest draws per chunk (0: never); fixed at construction.
        uint32_t m_parallel_draw_threshold{0};

        // The scene colour target this frame draws into, looked up by
        // @ref prepare.
        gpu::render_target m_target{};

        // GPU culling of the opaque queue. Each frame @ref plan_gpu_culling
        // cuts the sorted list into batches (@ref m_plan) of adjacent
        // opaque, indexed, bounded draws that bind the same state, and the
        // record walks the plan in the list's order, issuing each batch as
        // one draw-count indirect call over what @ref m_culling kept, so
        // the kept draws land in the order the direct walk would draw them.
        // Without the depth pre-pass the culling runs in two phases: the
        // draws visible the frame before are drawn first, the depth they
        // leave is reduced into @ref m_pyramid, and the rest are tested
        // against it and drawn in a second pass that loads the first's
        // colour and depth, followed by the transmissive and transparent
        // queues. With the
        // pre-pass a single frustum-culling dispatch, recorded before the
        // pre-pass, serves both walks. Each view keeps its own culling,
        // with its history, and pyramid (in its view_state); these point
        // at the view being drawn's, picked by prepare(), and are null
        // when the setting is off.
        gpu_culling* m_culling{nullptr};
        // This frame's view state, whose mesh groups the walk binds, and
        // the frame's draw records they read.
        view_state* m_state{nullptr};
        gpu::buffer m_draw_records{};
        depth_pyramid* m_pyramid{nullptr};
        // The view being drawn's instance culling (its view_state's);
        // null when the setting is off.
        instance_culling* m_instance_culling{nullptr};
        // Whether a view's state gets GPU culling, and the view-projection
        // this frame's plan is culled against.
        bool m_use_gpu_culling{false};
        core::math::mat4 m_view_projection{};
        // The camera's world position this frame, which the instance
        // culling measures its distances from.
        core::math::vec3 m_camera_position{};
        cull_plan m_plan;
        std::vector<cull_candidate> m_candidates;
        std::size_t m_walk{0};
        // Whether this frame's draws go through the plan, and in two
        // phases; the index of the first item of the list after the opaque
        // queue.
        bool m_gpu_culled{false};
        bool m_two_phase{false};
        size_t m_opaque_end{0};

        // The scene colour and depth this frame draws into, the view's copy
        // of them (its view_state's, null while the view holds none) and
        // whether this frame copies them, after the opaque queue and before
        // the transmissive one (@ref render_queue::transmissive) and the
        // transparent surfaces that read the copy; decided by
        // @ref prepare. Without the copy's kernels the readers read the
        // stand-in, which is warned about once.
        gpu::texture m_scene_color{};
        // The classification pass and this frame's shading rate image from
        // it (set_variable_rate_shading), or none.
        const variable_rate_shading_pass* m_rates{nullptr};
        gpu::texture m_rate_image{};
        // On a rate-map device, this frame's map with its physical target
        // and resolve, while m_rate_mapped_active.
        variable_rate_shading_pass::rate_mapped_scene m_rate_mapped;
        bool m_rate_mapped_active{false};
        gpu::texture m_copy_depth{};
        scene_color_copy* m_color_copy{nullptr};
        bool m_copy_scene_color{false};
        bool m_warned_no_color_copy{false};
        // The world bounds of each collected item (@ref m_collected), and
        // whether it has any, for the plan.
        std::vector<core::math::aabb> m_collected_bounds;
        std::vector<uint8_t> m_collected_bounded;
        // The object-space bounds of each collected item's geometry, which
        // the instance culling places by each instance's matrix, and the
        // distance past which it culls them.
        std::vector<core::math::aabb> m_collected_geometry_bounds;
        // The draw each collected item came from, whose clusters the plan
        // culls one by one.
        std::vector<const mesh_draw*> m_collected_draws;
        std::vector<float> m_collected_instance_distances;
        // The scene depth this frame draws into, and its size, which the
        // pyramid is reduced from.
        gpu::texture m_scene_depth{};
        uint32_t m_depth_width{0};
        uint32_t m_depth_height{0};

        // Whether the depth pre-pass runs this frame (it published
        // @ref frame_resources::depth_prepass), decided by @ref prepare:
        // picks load vs clear and the pre-passed variants.
        bool m_depth_prepassed{false};
        // Whether the depth pre-pass also draws the surface target this
        // frame, so its items take their surface twins.
        bool m_surface_prepassed{false};
    };
} // namespace rendering_engine
