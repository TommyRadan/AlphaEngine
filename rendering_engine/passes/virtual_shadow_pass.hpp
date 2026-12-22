// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/lighting/packed_lights.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/passes/shadow_casters.hpp>
#include <rendering_engine/passes/shadow_settings.hpp>
#include <rendering_engine/passes/virtual_shadow_map.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/renderables/draw_item.hpp>

namespace rendering_engine
{
    /**
     * @brief Virtual shadow map pass: the sun's shadow, the alternative to the cascaded @ref shadow_pass, and the
     *        shadows of the view's shadowed spot and point lights, in place of their atlas tiles.
     *
     * Registered under the cascaded pass's name (@ref builtin_passes::shadow) in its place while
     * @ref shadow_settings::virtual_shadow_maps is set; the local shadow pass then shadows the area lights
     * alone. Each frame it fits the clipmap (@ref fit_virtual_shadow_clipmap) to the view's camera and the first
     * shadow-casting directional light, and gives each of the view's most relevant shadow-casting spot lights
     * (up to @ref shadow_settings::max_shadowed_spot_lights) a face and point lights (up to
     * @ref shadow_settings::max_shadowed_point_lights) six, one per cube face (@ref virtual_shadow_face), each
     * a pyramid of mips of 128-texel pages, kept from frame to frame under the light's key. It asks for the
     * pages each visible receiver needs (every mesh draw the camera's frustum and culling mask keep: its
     * footprint in each clipmap level that reaches it, @ref virtual_shadow_requests, and in each face it lies
     * in, at the mips its distance from the camera reads, @ref virtual_shadow_face_requests), drops the cached
     * pages a changed caster reaches (a draw whose @ref mesh_draw::changed is set, or one that left the scene,
     * at its bounds this frame and the frame before) and every page of a face whose light moved, and gives the
     * asked-for pages slots of the physical pool (@ref virtual_shadow_page_cache), up to
     * @ref shadow_settings::virtual_page_budget renders a frame, the coarsest level and mip first. It then
     * renders each new or stale page into its slot of the pool — one @c depth32_float texture of 128-texel
     * slots — as a view of its square (orthographic for the sun, the face's perspective cropped to the page
     * for a local light), through the depth-only caster pipelines the cascades and the atlas use, drawing the
     * casters whose bounds reach the page.
     *
     * It publishes @ref frame_resources::directional_shadow with the pool as the map, @c active false (no
     * cascade), the view's buffer of the clipmap, the faces and their page tables
     * (@ref directional_shadow_data::virtual_pages, @ref pack_virtual_shadow_buffer) and the local lights with
     * faces, which the scene pass binds and marks in their packed entries; the lit shaders read the buffer
     * through @c virtual_shadow_filtered and @c virtual_face_shadow in @c shaders/include/shadows.hlsli. The
     * pool is shared by the views, each keeping its own buffer; a view that renders after another view drew
     * into the pool starts from an empty cache, as the local-light atlas does.
     *
     * The pool keeps the light's convention, not a view's: near 0 and far 1, cleared to 1 and tested with less.
     */
    struct virtual_shadow_pass : pass
    {
        /**
         * @brief Builds the pool and the caster pipelines; @p settings supplies the clipmap's levels, extent,
         *        depth range, pool size, page budget, biases, PCF kernel and the shadowed local light counts,
         *        fixed for the pass's lifetime. @p use_gpu_culling renders the pages through GPU culling
         *        (@ref shadow_culling), which culls clustered casters cluster by cluster, where the device supports it.
         */
        virtual_shadow_pass(gpu::device& device,
                            const rendering_engine::shadow_settings& settings,
                            bool use_gpu_culling = false);
        ~virtual_shadow_pass() override;

        virtual_shadow_pass(const virtual_shadow_pass&) = delete;
        virtual_shadow_pass& operator=(const virtual_shadow_pass&) = delete;

        /**
         * @brief Fits the clipmap and the faces, asks for and places the pages, collects the pages to render
         *        with their casters and publishes the pool and the view's buffer.
         */
        void prepare(const frame_context& ctx) override;

        /** @brief Renders the pages @ref prepare placed into their slots of the pool. */
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::shadow;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.write(frame_resources::directional_shadow);
        }

    private:
        struct view_state;

        // The depth-only pipelines one kind of view draws its casters with:
        // the single-draw one and its instanced, skinned and alpha-tested
        // twins, all with one rasteriser state.
        struct caster_pipelines
        {
            gpu::pipeline single{};
            instanced_shadow_pipeline instanced{};
            skinned_shadow_pipeline skinned{};
            alpha_tested_shadow_pipeline alpha_tested{};
        };

        // What the pass last saw of a shadow caster, by proxy handle index:
        // the frame it was seen, its bounds and whether it was drawable.
        struct caster_record
        {
            uint64_t frame{0};
            core::math::aabb bounds{};
            bool bounded{false};
            bool drawable{false};
        };

        // A local light holding faces: its key, its first face slot and how
        // many it holds (1 for a spot light, 6 for a point light), and the
        // frame it was last shadowed.
        struct face_owner
        {
            uint64_t key{0};
            uint32_t first{0};
            uint32_t count{0};
            uint64_t frame{0};
        };

        // One page to render: its slot's corner in the pool, its light
        // block's offset, its casters (a run of m_page_items, each an index
        // into m_casters), the pipelines they draw with and its view.
        struct page_render
        {
            uint32_t x{0};
            uint32_t y{0};
            uint32_t light_offset{0};
            std::size_t first{0};
            std::size_t count{0};
            const caster_pipelines* pipelines{nullptr};
            core::math::mat4 view_projection{};
        };

        void create_pipelines(caster_pipelines& out,
                              const gpu::rasterizer_state& rasterizer,
                              const gpu::depth_bias_state& depth_bias);
        void destroy_pipelines(caster_pipelines& pipelines);

        // Gives the view's shadowed spot and point lights their faces, fits
        // each face and drops the pages of a face whose light moved or left.
        void place_faces(const frame_context& ctx);

        // Drops the pages a caster's change reaches, from the frame's draws.
        void invalidate_changed_casters(const frame_context& ctx);

        // Drops the pages world bounds @p bounds reach, in the sun's levels
        // and the faces in use.
        void invalidate_bounds(const core::math::aabb& bounds);

        void publish(const frame_context& ctx, const view_state& state) const;

        gpu::device* m_device{nullptr};
        bool m_use_gpu_culling{false};

        // Configuration, fixed at construction.
        uint32_t m_levels{1};
        float m_first_extent{1.0f};
        float m_depth_range{1.0f};
        uint32_t m_pool_size{0};
        uint32_t m_page_budget{1};
        float m_bias{1.0f};
        uint32_t m_pcf_kernel{1};
        uint32_t m_max_spot_lights{0};
        uint32_t m_max_point_lights{0};

        // The pool (one layer of a depth array, sampled through the
        // comparison sampler at the cascades' binding), its depth target and
        // the comparison sampler.
        gpu::texture m_pool{};
        gpu::render_target m_target{};
        gpu::sampler m_compare_sampler{};

        gpu::shader_module m_vertex_shader{};
        gpu::bind_group_layout m_light_layout{};
        gpu::bind_group_layout m_draw_layout{};
        gpu::bind_group m_light_bind_group{};
        // The sun's and the spot lights' casters draw both faces of every
        // triangle; a point light's draw the faces turned toward it, as the
        // atlas's do.
        caster_pipelines m_two_sided{};
        caster_pipelines m_back_culled{};

        // The page clear: a fullscreen triangle at the far depth, drawn in a
        // page's viewport while the pool keeps other pages.
        gpu::buffer m_clear_vertices{};
        gpu::shader_module m_clear_shader{};
        gpu::pipeline m_clear_pipeline{};

        // The pool's pages, shared by the views, and the view that last drew
        // into the pool.
        virtual_shadow_page_cache m_cache{};
        const view_state* m_pool_writer{nullptr};
        // The render origin the pool's pages were drawn relative to.
        core::math::dvec3 m_pool_origin{};
        virtual_shadow_clipmap m_clipmap{};
        bool m_has_sun{false};
        std::vector<caster_record> m_seen;
        // Counts this pass's frames from 1, so a record never seen reads as
        // frame 0, never the frame before.
        uint64_t m_frame{1};

        // The faces: each slot's face and whether it is in use this frame,
        // the lights holding them, and the local lights with faces this frame
        // (their packed index and first face, marked for the scene pass).
        std::array<virtual_shadow_face, virtual_shadow_max_faces> m_faces{};
        std::array<bool, virtual_shadow_max_faces> m_face_used{};
        std::array<bool, virtual_shadow_max_faces> m_face_live{};
        std::vector<face_owner> m_owners;
        uint32_t m_local_count{0};
        std::array<local_shadow_light, max_virtual_local_shadow_lights> m_local_lights{};

        // Reused from frame to frame: the requests, the pages placed, the
        // casters (their draws, clipmap rectangles and bounds) and what each
        // page draws.
        virtual_shadow_requests m_requests{};
        virtual_shadow_face_requests m_face_requests{};
        std::vector<virtual_shadow_request> m_ordered;
        std::vector<virtual_shadow_page> m_placed;
        std::vector<draw_item> m_casters;
        std::vector<core::math::vec4> m_caster_rects;
        std::vector<core::math::aabb> m_caster_bounds;
        std::vector<uint8_t> m_caster_bounded;
        std::vector<shadow_caster_clusters> m_caster_clusters;
        std::vector<uint32_t> m_page_items;
        std::vector<core::math::mat4> m_view_projections;
        // The view prepared last, whose culling record() runs, and how many
        // of its culling plans this frame uses.
        view_state* m_state{nullptr};
        std::size_t m_culling_groups{0};
        std::vector<page_render> m_pages;
        std::vector<uint32_t> m_words;
        bool m_clear_pool{false};
    };
} // namespace rendering_engine
