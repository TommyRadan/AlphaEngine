// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file frame_resources.hpp
 * @brief The resources the renderer and the built-in passes publish in the
 *        frame's @ref resource_store, and the values they hold.
 *
 * Every key below is published once per frame by the renderer (before any
 * pass prepares) or by the pass that produces it (from its prepare), and
 * is absent on a frame nothing published it: a pass that is not in the
 * list, is disabled, or has nothing to hand on this frame. Its consumers
 * then fall back as their declarations say (@ref pass_io_builder).
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/acceleration_structure.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/lighting/atmosphere.hpp>
#include <rendering_engine/lighting/global_distance_field_volume.hpp>
#include <rendering_engine/lighting/packed_lights.hpp>
#include <rendering_engine/passes/resource_store.hpp>
#include <rendering_engine/passes/shadow_settings.hpp>
#include <rendering_engine/view.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct command_encoder;
        struct render_pass_descriptor;
        struct render_pass_encoder;
    } // namespace gpu

    // Upper bound of the directional cascades: the lit shaders' Shadow
    // block holds this many light-space matrices and split depths
    // (SHADOW_MAX_CASCADES in shaders/include/shadows.hlsli).
    constexpr int max_shadow_cascades = static_cast<int>(shadow_settings::max_cascade_count);

    // The six cube faces a point light's shadow is rendered in, one atlas
    // tile each, in the order +X, -X, +Y, -Y, +Z, -Z.
    constexpr int point_shadow_face_count = 6;

    /// A colour render target and its colour attachment, sampleable once drawn.
    struct ALPHA_API color_target
    {
        gpu::render_target target{};
        gpu::texture texture{};
    };

    template<>
    struct graph_textures<color_target>
    {
        static void append(const color_target& value, std::vector<gpu::texture>& out)
        {
            graph_textures<gpu::texture>::append(value.texture, out);
        }
    };

    /**
     * @brief Records the depth-only share of a scene draw list into a pass
     *        the caller describes.
     *
     * The scene pass implements it, so the depth pre-pass lays down the
     * depth of exactly the items, per-draw blocks and order the scene pass
     * shades (see @ref scene_view_data::depth_prepass).
     */
    struct ALPHA_API depth_prepass_source
    {
        /**
         * @brief Begins @p descriptor's pass on @p encoder, draws the
         *        list's pre-passed items through their depth-only
         *        pipelines and ends the pass.
         */
        virtual void record_depth_prepass(gpu::command_encoder& encoder,
                                          const gpu::render_pass_descriptor& descriptor) const = 0;

    protected:
        ~depth_prepass_source() = default;
    };

    /**
     * @brief Draws the order-independent share of a scene draw list into a
     *        pass the caller began.
     *
     * The scene pass implements it, so the order-independent transparency
     * pass draws the transparent surfaces that blend order-independently
     * (@ref material::draws_order_independent) with the per-frame group,
     * per-draw data and pipelines the scene pass resolved for them (see
     * @ref scene_view_data::order_independent).
     */
    struct ALPHA_API order_independent_source
    {
        /** @brief The order-independent items of this frame's list. */
        virtual std::size_t order_independent_count() const = 0;

        /**
         * @brief Binds the per-frame group and draws the list's
         *        order-independent items through their pipelines on
         *        @p encoder, a pass over the order-independent transparency
         *        targets and the scene depth.
         */
        virtual void draw_order_independent(gpu::render_pass_encoder& encoder) const = 0;

    protected:
        ~order_independent_source() = default;
    };

    /**
     * @brief The view the scene pass rendered this frame, for the passes
     *        that draw with the same camera, lights and shadows.
     */
    /// @brief The uniform blocks of the scene's per-frame group, each a dynamic slot.
    constexpr size_t scene_frame_block_count = 3;

    struct ALPHA_API scene_view_data
    {
        // The per-frame layout the lit materials reserve slot 0 for.
        gpu::bind_group_layout frame_layout{};

        // The per-frame group at slot 0: the view_globals block, the
        // lights and the shadow blocks and maps. Its five uniform blocks
        // are this frame's slices of the device's upload buffer, so every
        // bind passes one of the offset sets below.
        gpu::bind_group frame_group{};

        // The dynamic offsets that bind @ref frame_group to this frame's
        // blocks, in binding order (view_globals, lights and directional
        // shadow): the view with the temporal-AA jitter the
        // scene was rasterised with.
        std::array<uint32_t, scene_frame_block_count> frame_offsets{};

        // The same offsets with the view unjittered, for passes that draw
        // after the TAA resolve (the debug pass); equal to
        // @ref frame_offsets while temporal AA is off.
        std::array<uint32_t, scene_frame_block_count> overlay_frame_offsets{};

        // The scene pass's draw list, as the depth pre-pass records it.
        // Filled once the scene pass prepared, so the pre-pass, which
        // prepares ahead of it, looks it up while it records.
        const depth_prepass_source* depth_prepass{nullptr};
        // The scene pass's order-independent transparent items, as the
        // order-independent transparency pass draws them; like
        // @ref depth_prepass, read once the scene pass prepared.
        const order_independent_source* order_independent{nullptr};
    };

    /** @brief Upper bound of the spot and point lights one view shadows through the virtual shadow map. */
    constexpr uint32_t max_virtual_local_shadow_lights =
        shadow_settings::max_spot_shadow_count + shadow_settings::max_point_shadow_count;

    /**
     * @brief This frame's directional shadow: the cascade depth array and
     *        the fit the lit shaders sample it with.
     */
    struct ALPHA_API directional_shadow_data
    {
        // The depth 2D array, one layer per cascade, and the comparison
        // sampler the lit shaders read it through (sampler2DArrayShadow);
        // both stable for the producing pass's lifetime.
        gpu::texture map{};
        gpu::sampler sampler{};

        // Whether a shadow-casting directional light was found and the
        // map holds usable depth; everything below is meaningful only then.
        bool active{false};

        // Cascades holding depth: the configured count with a camera, one
        // for the camera-less fallback box.
        int cascade_count{0};

        // Index of the caster in the packed directional-light array, so
        // the lit shader shadows that one light only.
        int light_index{-1};

        // Hardware-filtered PCF taps per side of the lit shader's kernel.
        uint32_t pcf_kernel{1};

        // Width of the band before each split over which the lit shader
        // cross-fades into the next cascade, as a fraction of the
        // cascade's depth range.
        float cascade_blend{0.0f};

        // Per cascade: the light-space view-projection, the view depth at
        // which the cascade ends and its receiver-side depth bias.
        std::array<core::math::mat4, max_shadow_cascades> light_view_projection{};
        std::array<float, max_shadow_cascades> split_depth{};
        std::array<float, max_shadow_cascades> depth_bias{};

        // Caster / cascade pairs culled this frame, for the render stats.
        uint32_t culled{0};

        // The buffer of the directional virtual shadow map's clipmap and
        // page tables (passes/virtual_shadow_map.hpp), when the virtual
        // shadow pass publishes this in place of the cascades: @ref map is
        // then its page pool, one layer of square pages, @ref active stays
        // false and the lit shaders read the buffer's own active flag.
        // Invalid from the cascaded pass.
        gpu::buffer virtual_pages{};

        // The local lights the virtual shadow pass shadows through faces of
        // its pool, the first @ref virtual_local_count of them: each one's
        // packed index and, as its first tile, -2 - its first face, which the
        // scene pass writes into the light's packed entry beside the atlas's
        // tiles (@ref set_shadow_tiles).
        uint32_t virtual_local_count{0};
        std::array<local_shadow_light, max_virtual_local_shadow_lights> virtual_local_lights{};

        // The transmittance map beside the cascades, one layer each
        // (passes/translucent_shadow.hpp): the light the coloured
        // translucent casters let through and their depth. Invalid until
        // the cascaded pass first meets such a caster, and from the virtual
        // shadow pass, which casts them dithered.
        gpu::texture transmittance{};

        // Whether @ref transmittance holds this frame's coloured casters,
        // so the lit shaders read it.
        bool transmittance_active{false};
    };

    /** @brief Upper bound of the local lights one view shadows through the atlas. */
    constexpr uint32_t max_local_shadow_lights = shadow_settings::max_spot_shadow_count +
                                                 shadow_settings::max_point_shadow_count +
                                                 shadow_settings::max_area_shadow_count;

    /**
     * @brief Upper bound of the atlas tiles one view renders: a tile per spot light, six per point light and at
     *        most six per area light.
     */
    constexpr uint32_t max_local_shadow_tiles =
        shadow_settings::max_spot_shadow_count +
        (shadow_settings::max_point_shadow_count + shadow_settings::max_area_shadow_count) *
            static_cast<uint32_t>(point_shadow_face_count);

    /**
     * @brief This frame's local-light shadows: the depth atlas, the tiles
     *        the view's shadowed point, spot and area lights were rendered into,
     *        and which packed local light each tile set belongs to.
     */
    struct ALPHA_API local_shadow_data
    {
        // The depth atlas the tiles are rendered into; stable for the
        // producing pass's lifetime.
        gpu::texture atlas{};

        // The storage buffer of the view's tiles (@ref gpu_shadow_tile),
        // the lit shaders' ShadowTiles; one per view of the producing pass.
        gpu::buffer tiles{};

        // The lights with a tile this frame, the first @ref light_count of
        // @ref lights; the scene pass hands each its first tile through
        // @ref set_shadow_tiles.
        uint32_t light_count{0};
        std::array<local_shadow_light, max_local_shadow_lights> lights{};

        // Shadow-casting lights the view shades with that got no tile:
        // past the count the settings allow, or with no room left.
        uint32_t unshadowed{0};

        // Caster / tile pairs culled this frame, for the render stats.
        uint32_t culled{0};

        // Tiles rendered this frame, and tiles that kept the depth they
        // held because nothing they show changed.
        uint32_t tiles_rendered{0};
        uint32_t tiles_kept{0};
    };

    /**
     * @brief The light clusters of the view, as the light cluster pass
     *        assigned them this frame (see @c lighting/light_clusters.hpp):
     *        the buffers the scene pass binds in its per-frame group for
     *        the lit materials.
     */
    struct ALPHA_API light_cluster_data
    {
        // The grid's parameters (the LightClusterParams uniform block).
        gpu::buffer params{};

        // Each cluster's lights and decals in @ref indices (uvec4): x the
        // offset of its lights, y their count, z the offset of its decals,
        // w their count.
        gpu::buffer clusters{};

        // The index list: each cluster's local light indices, then, past
        // every cluster's lights, each cluster's decal indices, then, past
        // every cluster's decals, each cluster's reflection probe count and
        // indices, in the order a fragment blends them
        // (light_cluster_probe_block, lighting/light_clusters.hpp).
        gpu::buffer indices{};

        // The local lights the clusters were assigned from.
        uint32_t light_count{0};

        // The view's decals (gpu_decal records, decals/packed_decals.hpp),
        // in blend order; each cluster lists them in @ref indices after
        // every cluster's lights (see @ref clusters).
        gpu::buffer decals{};
        // The decals the clusters were assigned from.
        uint32_t decal_count{0};
    };

    /**
     * @brief The frame's local reflection probes: the atlas holding their
     *        captures and the records the light cluster pass assigns and the
     *        lit materials blend (see @c lighting/reflection_probes.hpp).
     */
    struct ALPHA_API reflection_probe_data
    {
        // The atlas: a 2D array, a probe's capture per layer in the
        // octahedral layout, prefiltered per mip for a roughness.
        gpu::texture atlas{};

        // The ready probes as gpu_reflection_probe records, in blend order.
        gpu::buffer probes{};

        // How many records @ref probes holds, and the atlas's mips.
        uint32_t count{0};
        uint32_t mips{1};
    };

    struct particle_system;
    struct surface_cache;

    /**
     * @brief The frame's GPU particles (see @c particles/particle_system.hpp):
     *        the renderer's particle system, which the particle simulation
     *        pass moves the particles of and the particle pass draws them
     *        through.
     */
    struct particle_data
    {
        particle_system* system{nullptr};
    };

    /**
     * @brief The frame's surface cache (see @c lighting/surface_cache.hpp),
     *        published while dynamic global illumination runs; the capture
     *        pass draws its cards.
     */
    struct surface_cache_data
    {
        surface_cache* cache{nullptr};
    };

    class baked_lighting;
    class ray_tracing_scene;

    /**
     * @brief The frame's ray-tracing scene for the ray-traced reflections
     *        (see @c lighting/ray_tracing_scene.hpp): its top level, and what
     *        a ray tells of the surface it hit, each instance's surface and
     *        the geometries' triangle normals.
     *
     * The top level travels here rather than as
     * @ref frame_resources::ray_tracing_scene, whose presence turns the
     * ray-traced shadows on.
     */
    struct ray_tracing_surface_data
    {
        gpu::acceleration_structure scene{};
        gpu::buffer surfaces{};
        gpu::buffer normals{};
    };

    /**
     * @brief What the screen probes trace (passes/screen_probe_pass.hpp):
     *        the ray-tracing scene with its surfaces, or the global distance
     *        field, and the surface cache whose trace records name each of
     *        its instances' cards.
     */
    struct screen_probe_scene_data
    {
        ray_tracing_surface_data scene{};
        const surface_cache* cache{nullptr};
        /**
         * @brief Whether the probes trace through the global distance field
         *        (@ref frame_resources::global_distance_field) in place of
         *        @ref scene, whose instance records the cache then writes by
         *        proxy handle index.
         */
        bool field{false};
    };

    /**
     * @brief What the dynamic irradiance pass updates the dynamic volumes'
     *        probes from (see @c lighting/dynamic_irradiance.hpp): the
     *        renderer's baked lighting, which holds the volumes' pages, and
     *        the ray-tracing scene, with its surfaces.
     */
    struct dynamic_irradiance_data
    {
        const baked_lighting* baked{nullptr};
        const ray_tracing_scene* scene{nullptr};
    };

    struct volume_proxy;
    struct volume_grid_pack;
    struct fluid_frame_entry;
    struct hair_frame_entry;
    class hair_renderer;

    /** @brief The strand hair the renderer stepped this frame (see @c hair/hair_simulator.hpp), with its buffers. */
    struct hair_data
    {
        const std::vector<hair_frame_entry>* entries{nullptr};
    };

    /** @brief The strand hair the renderer draws this frame (see @c hair/hair_renderer.hpp). */
    struct hair_draw_data
    {
        hair_renderer* renderer{nullptr};
    };

    /** @brief The grid fluids the renderer stepped this frame (see @c volumes/fluid_simulator.hpp), with their
     * textures. */
    struct fluid_data
    {
        const std::vector<fluid_frame_entry>* entries{nullptr};
    };

    /**
     * @brief The frame's sparse volumes as the renderer publishes them (see
     *        @c volumes/volume_grids.hpp): the buffer of every drawn volume's
     *        grids, where each grid lies in it, and the drawn volumes, which
     *        each view selects its own from (@c volumes/packed_volumes.hpp).
     */
    struct volume_data
    {
        gpu::buffer grids{};
        const volume_grid_pack* pack{nullptr};
        const std::vector<const volume_proxy*>* drawn{nullptr};
    };

    /**
     * @brief The IES profile atlas as the renderer publishes it (see
     *        @c lighting/light_profiles.hpp): the texture array and which
     *        layer holds which profile.
     */
    struct light_profile_data
    {
        gpu::texture texture{};
        const light_profile_layers* layers{nullptr};
    };

    /**
     * @brief The light-function atlas as the renderer publishes it (see
     *        @c lighting/light_functions.hpp): the texture array, drawn this
     *        frame, and which light holds which layer.
     */
    struct light_function_data
    {
        gpu::texture texture{};
        const light_function_layers* layers{nullptr};
    };

    /**
     * @brief The frame's baked lighting (see @c lighting/baked_lighting.hpp):
     *        the lightmap pages and the data the lit materials read them
     *        through.
     */
    struct baked_lighting_data
    {
        // The lightmap pages: a 2D array of RGBA16F, a lightmap per layer at
        // its corner, with its levels.
        gpu::texture atlas{};

        // The bytes the draws index: every lightmapped geometry's lightmap
        // UVs, two floats each.
        gpu::buffer data{};
    };

    /**
     * @brief Records this frame's scene colour and depth into the view's
     *        reflection history, for the next frame's screen-space
     *        reflections to trace.
     *
     * The screen-space reflection pass implements it and publishes it for
     * the reflection history pass, which calls it once the scene stage has
     * drawn (see @ref screen_space_reflection_pass).
     */
    struct ALPHA_API screen_space_reflection_history_source
    {
        /**
         * @brief Takes this frame's scene colour and depth, @p color and
         *        @p depth, as the textures the history copies; called while
         *        the passes prepare, after the scene stage's passes that
         *        draw into them.
         */
        virtual void prepare_history(gpu::texture color, gpu::texture depth) = 0;

        /** @brief Records the history's copy and its mip chain into @p encoder. */
        virtual void record_history(gpu::command_encoder& encoder) = 0;

    protected:
        ~screen_space_reflection_history_source() = default;
    };

    /**
     * @brief The view's reflection history, which the lit materials trace
     *        their screen-space reflections through (see
     *        @c passes/screen_space_reflections.hpp).
     */
    struct ALPHA_API screen_space_reflection_data
    {
        // The previous frame's scene colour in rgb and its view depth in a,
        // rgba16f, at the view's render size with its full chain: the
        // colour averaged and the depth the nearest beneath, level by level.
        gpu::texture history{};

        // The traces' settings, the rows of a
        // gpu_screen_space_reflection_params, which the scene pass writes
        // into its view_globals block.
        core::math::vec4 trace{0.0f, 0.0f, 0.0f, 0.0f};
        core::math::vec4 history_info{0.0f, 0.0f, 0.0f, 0.0f};
        core::math::vec4 lens{0.0f, 0.0f, 0.0f, 0.0f};

        // What records this frame into @ref history.
        screen_space_reflection_history_source* source{nullptr};
    };

    template<>
    struct graph_textures<screen_space_reflection_data>
    {
        static void append(const screen_space_reflection_data& value, std::vector<gpu::texture>& out)
        {
            graph_textures<gpu::texture>::append(value.history, out);
        }
    };

    /**
     * @brief The view's atmosphere tables (see @c passes/atmosphere_pass.hpp),
     *        which the skybox pass draws the sky from and the aerial
     *        perspective pass marches the air through.
     */
    struct ALPHA_API atmosphere_data
    {
        // The precomputed transmittance toward the top of the atmosphere,
        // rgba16f, atmosphere_model::transmittance_width by
        // transmittance_height.
        gpu::texture transmittance{};

        // The precomputed light scattered more than once, rgba16f,
        // atmosphere_model::multiple_scattering_size squared.
        gpu::texture multiple_scattering{};

        // The sky seen from the view's camera, rgba16f,
        // atmosphere_model::sky_view_width by sky_view_height.
        gpu::texture sky_view{};
    };

    template<>
    struct graph_textures<atmosphere_data>
    {
        static void append(const atmosphere_data& value, std::vector<gpu::texture>& out)
        {
            graph_textures<gpu::texture>::append(value.transmittance, out);
            graph_textures<gpu::texture>::append(value.multiple_scattering, out);
            graph_textures<gpu::texture>::append(value.sky_view, out);
        }
    };

    /**
     * @brief The view's aerial perspective volume (see
     *        @c passes/aerial_perspective_pass.hpp), which the scene pass
     *        binds for the surfaces and the particles and the volumetric
     *        clouds pass reads at the clouds' distance.
     */
    struct ALPHA_API aerial_perspective_data
    {
        // The light the air scatters in and what it lets through, rgba16f,
        // aerial_perspective_size columns across and up, their slices twice
        // over along the depth.
        gpu::texture volume{};

        // The view_globals block's lane: where the near and the far slices
        // end, in kilometres, and 1 for an orthographic view, else 0.
        core::math::vec4 params{0.0f, 0.0f, 0.0f, 0.0f};

        // The block's terms for the same air without the volume, which the
        // surfaces of the reduced lit path are seen through.
        aerial_perspective_estimate estimate{};
    };

    template<>
    struct graph_textures<aerial_perspective_data>
    {
        static void append(const aerial_perspective_data& value, std::vector<gpu::texture>& out)
        {
            graph_textures<gpu::texture>::append(value.volume, out);
        }
    };

    /**
     * @brief The keys of the renderer's and the built-in passes' resources.
     *
     * A custom pass looks these up and declares them like the built-in
     * ones do, and may publish resources of its own under keys it declares
     * itself.
     */
    /**
     * @brief Where the view being rendered puts its final image: its output
     *        target and the rectangle of it the view covers.
     *
     * The last pass of a view's post chain (FXAA) draws the view's LDR
     * image into @ref viewport of @ref target. Several views can share a
     * target (split screen on the swapchain): the first of them this frame
     * clears it (@ref clear) and the others load what the earlier ones
     * drew.
     */
    struct ALPHA_API view_output
    {
        // The swapchain's target, or the render target the view renders to.
        gpu::render_target target{};

        // The rectangle of @ref target the view draws into, from the
        // target's top-left corner; its size is the view's output size.
        view_rect viewport{};

        // How far over SDR white the tonemap may take a highlight, as a
        // ratio: above 1 while the view draws into the composition target of
        // HDR output (see rendering_engine::hdr_headroom), 1 otherwise, which
        // keeps the SDR curve.
        float hdr_headroom{1.0f};

        // Whether the pass that writes the output clears the whole target
        // first: true for the first view to write it in the frame.
        bool clear{true};

        // Whether the target encodes sRGB on store (an sRGB swapchain, a
        // render texture): the post chain then hands it linear colour
        // rather than gamma-encoding it itself.
        bool srgb{false};
    };

    namespace frame_resources
    {
        // The swapchain image this frame presents; the renderer publishes
        // it and imports it as valid at frame start. Without HDR output the
        // views draw into it and the UI and debug passes composite on top
        // (see @ref composition); in HDR output the display output pass
        // writes it.
        inline constexpr resource_key<gpu::render_target> swapchain{"swapchain"};

        // The target the views on the swapchain draw into and the UI and
        // debug passes composite on top of; the renderer publishes it and
        // imports it as valid at frame start. Without HDR output
        // (graphics_settings::hdr_output) it is the swapchain, with no
        // texture; in HDR output it is the renderer's rgba16f composition
        // target, holding gamma-2.2-encoded colour with 1 at SDR white, as
        // the SDR swapchain does, which the display output pass samples and
        // encodes into the swapchain.
        inline constexpr resource_key<color_target> composition{"composition"};

        // The image the frame generator made between the frame before and
        // this one (passes/post/frame_generator.hpp), published on a frame
        // it generates; the renderer composes the UI over it and presents
        // it before the rendered image.
        inline constexpr resource_key<color_target> generated_frame{"generated_frame"};

        // The view's output (see @ref view_output); the renderer publishes
        // it for every view and imports it as valid at frame start. FXAA
        // writes the view's final image into it.
        inline constexpr resource_key<view_output> output{"output"};

        // The HDR scene colour: the renderer's off-screen rgba16f target
        // (with the depth below), which the scene pass clears and draws
        // into and the skybox, volumetric fog and bloom add to. A post pass
        // that cannot work in place republishes it with its own output
        // (motion blur does), and the passes after it read that instead.
        inline constexpr resource_key<color_target> scene_color{"scene_color"};

        // The depth attachment of the scene colour target, sampleable once
        // the scene and skybox passes are done with it; looked up from the
        // target every frame, so a resize that swaps the attachment reaches
        // every consumer.
        //
        // Encoding: reversed 32-bit float depth, .r in [0, 1], holding the
        // NDC z itself: 1 on the camera's near plane and 0 on its far plane
        // (view_depth.hpp), so a clip-space reprojection takes the sampled
        // value unchanged. shaders/include/depth_utils.hlsli ships the HLSL
        // to compare and linearise it. The depth pre-pass, on frames it
        // runs, and otherwise the scene pass clear it to view_depth_far, so
        // untouched background texels linearise to the far plane.
        //
        // A pass declares the state it needs it in (depth_write for the
        // passes that draw into it, shader_read for those that sample it)
        // and the frame graph moves it there before the pass records.
        inline constexpr resource_key<gpu::texture> scene_depth{"scene_depth"};

        // The view's surface target (passes/surface_target.hpp): each
        // pixel's normal and roughness, which the depth pre-pass draws
        // beside the depth while a pass asks for it
        // (frame_context::surface_target).
        inline constexpr resource_key<gpu::texture> surface{"surface"};

        // The off-screen rgba8 LDR target tonemap resolves into; TAA and
        // FXAA sample it, since the swapchain cannot be sampled.
        inline constexpr resource_key<color_target> ldr_color{"ldr_color"};

        // The colour-grading strip LUT (see @c color_grading_settings),
        // published by the renderer while one is loaded; tonemap applies it.
        inline constexpr resource_key<gpu::texture> grading_lut{"grading_lut"};

        // The decal atlas (decals/decal_atlas.hpp): the 2D array each set
        // of decal maps was resampled into, three layers a set (albedo,
        // normal, surface), published by the renderer while a decal needs
        // it, drawn before any pass records; the scene pass binds it.
        inline constexpr resource_key<gpu::texture> decal_atlas{"decal_atlas"};

        // The sparse volumes (volumes/volume_grids.hpp), published by the
        // renderer while a volume is drawn; the volumetric fog pass marches
        // them.
        inline constexpr resource_key<volume_data> volumes{"volumes"};

        // The grid fluids (volumes/fluid_simulator.hpp), stepped by the
        // renderer before any pass records and published while one is
        // drawn; the volumetric fog pass marches the nearest in view.
        inline constexpr resource_key<fluid_data> fluids{"fluids"};

        // The strand hair (hair/hair_simulator.hpp), stepped by the renderer
        // before any pass records and published while any is drawn: each
        // hair's render strands' points in render space.
        inline constexpr resource_key<hair_data> hair{"hair"};
        // The hair renderer (hair/hair_renderer.hpp), published by the
        // renderer every frame; the hair passes draw through it.
        inline constexpr resource_key<hair_draw_data> hair_draws{"hair_draws"};

        // The IES profile atlas (lighting/light_profiles.hpp), published by
        // the renderer while a light names a profile; the scene pass packs
        // each light's layer and binds the array.
        inline constexpr resource_key<light_profile_data> light_profiles{"light_profiles"};

        // The light-function atlas (lighting/light_functions.hpp), published
        // by the renderer while a light names a function, drawn before any
        // pass records; the scene pass packs each light's layer and binds
        // the array.
        inline constexpr resource_key<light_function_data> light_functions{"light_functions"};

        // The baked lighting's lightmap pages and data
        // (lighting/baked_lighting.hpp), published by the renderer while a
        // drawn mesh names a lightmap; the scene pass binds them.
        inline constexpr resource_key<baked_lighting_data> baked_lighting{"baked_lighting"};

        // The atmosphere pass's tables, published on a frame it draws the
        // view's sky-view table; the skybox pass draws the sky from them.
        inline constexpr resource_key<atmosphere_data> atmosphere{"atmosphere"};

        // The aerial perspective pass's volume, published on a frame it
        // marches the air in front of the view's surfaces.
        inline constexpr resource_key<aerial_perspective_data> aerial_perspective{"aerial_perspective"};

        // The shadow passes' maps and fits, which the scene pass binds and
        // uploads for the lit materials.
        inline constexpr resource_key<directional_shadow_data> directional_shadow{"directional_shadow"};
        inline constexpr resource_key<local_shadow_data> local_shadows{"local_shadows"};

        // Published by the depth pre-pass on a frame it lays the opaque
        // depth down, holding the depth-only target it clears and fills:
        // the scene pass then loads that depth instead of clearing it.
        inline constexpr resource_key<gpu::render_target> depth_prepass{"depth_prepass"};

        // The ambient occlusion pass's full-resolution result (visibility in
        // r, the view depth it was computed at in g), published on a frame
        // it runs; the scene pass binds it for the lit materials.
        inline constexpr resource_key<gpu::texture> ambient_occlusion{"ambient_occlusion"};

        // The ray-tracing scene's top-level acceleration structure
        // (lighting/ray_tracing_scene.hpp), built at the head of the frame
        // and published by the renderer at the top of every view while
        // ray-traced shadows run; the ray-traced shadow pass traces it.
        inline constexpr resource_key<gpu::acceleration_structure> ray_tracing_scene{"ray_tracing_scene"};

        // What the dynamic irradiance pass works from, published by the
        // renderer at the top of every view while it runs dynamic irradiance
        // volumes and the frame has one.
        inline constexpr resource_key<dynamic_irradiance_data> dynamic_irradiance{"dynamic_irradiance"};

        // The baked lighting's pages, published by the dynamic irradiance
        // pass on the frame it wrote the dynamic volumes' probes into them;
        // the scene pass samples them after.
        inline constexpr resource_key<gpu::texture> dynamic_irradiance_probes{"dynamic_irradiance_probes"};

        // The ray-traced shadow pass's result (the sun's visibility in r,
        // the view depth it was traced at in g, the light's index in b),
        // published on a frame it runs; the scene pass binds it for the lit
        // materials.
        inline constexpr resource_key<gpu::texture> ray_traced_shadows{"ray_traced_shadows"};

        // The ray-tracing scene with its surfaces, published by the renderer
        // while the ray-traced reflections run.
        inline constexpr resource_key<ray_tracing_surface_data> ray_tracing_surfaces{"ray_tracing_surfaces"};

        // The ray-traced reflection pass's result (the radiance its rays'
        // hits brought in rgb, the share of them that hit in a) and the
        // view depth each pixel was traced at (r), published on a frame it
        // runs; the scene pass binds both for the lit materials.
        inline constexpr resource_key<gpu::texture> ray_traced_reflections{"ray_traced_reflections"};
        inline constexpr resource_key<gpu::texture> ray_traced_reflection_depth{"ray_traced_reflection_depth"};

        // The screen probes' irradiance gathered into each pixel of the
        // view (over pi in rgb, 1 in a where the probes held the pixel),
        // published on a frame the screen probe pass runs; the scene pass
        // binds it, and the lit materials take it in place of the baked
        // diffuse light where alpha is 1.
        inline constexpr resource_key<gpu::texture> screen_probe_irradiance{"screen_probe_irradiance"};

        // What the screen probes trace, published to every view while the
        // renderer runs dynamic global illumination on a device with ray
        // queries.
        inline constexpr resource_key<screen_probe_scene_data> screen_probe_scene{"screen_probe_scene"};

        // The global distance field's levels and where they lie, published
        // by the renderer to every view while its distance fields run
        // (lighting/global_distance_field_volume.hpp).
        inline constexpr resource_key<global_distance_field_data> global_distance_field{"global_distance_field"};

        // The renderer's reflection probes, published at the top of every
        // view; the light cluster pass assigns them and the scene pass binds
        // them.
        inline constexpr resource_key<reflection_probe_data> reflection_probes{"reflection_probes"};

        // The renderer's particles, published at the top of every view; the
        // particle simulation pass moves them on and the particle pass draws
        // them.
        inline constexpr resource_key<particle_data> particles{"particles"};

        // The renderer's surface cache, published at the top of every view
        // while dynamic global illumination runs
        // (lighting/surface_cache.hpp); the capture pass draws its cards.
        inline constexpr resource_key<surface_cache_data> surface_cache{"surface_cache"};

        // The view's reflection history, published by the screen-space
        // reflection pass on a frame its settings are active: the scene
        // pass binds it for the lit materials, and the reflection history
        // pass records this frame into it after the scene stage.
        inline constexpr resource_key<screen_space_reflection_data> screen_space_reflections{
            "screen_space_reflections"};

        // The light cluster pass's lists, which the scene pass binds.
        inline constexpr resource_key<light_cluster_data> light_clusters{"light_clusters"};

        // The scene pass's view (see @ref scene_view_data).
        inline constexpr resource_key<scene_view_data> scene_view{"scene_view"};

        // Per-pixel motion vectors (signed UV displacement in xy) the
        // velocity pass writes while temporal AA or motion blur reads them.
        inline constexpr resource_key<gpu::texture> velocity{"velocity"};

        // The reactive mask (r8: how far a temporal upscaler trusts the
        // current frame over its history, in FidelityFX FSR 2's
        // convention), which the reactive mask pass draws while FSR 2 reads
        // it.
        inline constexpr resource_key<gpu::texture> reactive_mask{"reactive_mask"};

        // The 1x1 eye-adaptation result (r: adapted EV100, g: log2 of the
        // exposure), published while auto exposure holds a valid one;
        // tonemap takes its exposure from it then.
        inline constexpr resource_key<gpu::texture> exposure{"exposure"};
    } // namespace frame_resources
} // namespace rendering_engine
