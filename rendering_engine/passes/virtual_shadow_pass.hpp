// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/gpu/handle.hpp>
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
     * @brief Directional-light virtual shadow map pass, the alternative to the cascaded @ref shadow_pass.
     *
     * Registered under the cascaded pass's name (@ref builtin_passes::shadow) in its place while
     * @ref shadow_settings::virtual_shadow_maps is set. Each frame it fits the clipmap
     * (@ref fit_virtual_shadow_clipmap) to the view's camera and the first shadow-casting directional light,
     * asks for the pages each visible receiver needs (@ref virtual_shadow_requests: every mesh draw the
     * camera's frustum and culling mask keep), drops the cached pages a changed caster reaches (a draw whose
     * @ref mesh_draw::changed is set, or one that left the scene, at its bounds this frame and the frame
     * before) and gives the asked-for pages slots of the physical pool (@ref virtual_shadow_page_cache), up to
     * @ref shadow_settings::virtual_page_budget renders a frame, the coarsest level first. It then renders each
     * new or stale page into its slot of the pool — one @c depth32_float texture of 128-texel slots — as an
     * orthographic view of its square, through the depth-only caster pipelines the cascades use, drawing the
     * casters whose bounds overlap the square seen from the light.
     *
     * It publishes @ref frame_resources::directional_shadow with the pool as the map, @c active false (no
     * cascade) and the view's buffer of the clipmap and page tables (@ref directional_shadow_data::virtual_pages,
     * @ref pack_virtual_shadow_buffer), which the scene pass binds and the lit shaders read through
     * @c virtual_shadow_filtered in @c shaders/include/shadows.hlsli. The pool is shared by the views, each
     * keeping its own buffer; a view that renders after another view drew into the pool starts from an empty
     * cache, as the local-light atlas does.
     */
    struct virtual_shadow_pass : pass
    {
        /**
         * @brief Builds the pool and the caster pipelines; @p settings supplies the clipmap's levels, extent,
         *        depth range, pool size, page budget, biases and PCF kernel, fixed for the pass's lifetime.
         */
        virtual_shadow_pass(gpu::device& device, const rendering_engine::shadow_settings& settings);
        ~virtual_shadow_pass() override;

        virtual_shadow_pass(const virtual_shadow_pass&) = delete;
        virtual_shadow_pass& operator=(const virtual_shadow_pass&) = delete;

        /**
         * @brief Fits the clipmap, asks for and places the pages, collects the pages to render with their
         *        casters and publishes the pool and the view's buffer.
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

        // What the pass last saw of a shadow caster, by proxy handle index:
        // the frame it was seen, its bounds and whether it was drawable.
        struct caster_record
        {
            uint64_t frame{0};
            core::math::aabb bounds{};
            bool bounded{false};
            bool drawable{false};
        };

        // One page to render: its slot's corner in the pool, its light
        // block's offset and its casters (indices into m_items).
        struct page_render
        {
            uint32_t x{0};
            uint32_t y{0};
            uint32_t light_offset{0};
            std::size_t first{0};
            std::size_t count{0};
        };

        // Drops the pages a caster's change reaches, from the frame's draws.
        void invalidate_changed_casters(const frame_context& ctx);

        void publish(const frame_context& ctx, const view_state& state) const;

        gpu::device* m_device{nullptr};

        // Configuration, fixed at construction.
        uint32_t m_levels{1};
        float m_first_extent{1.0f};
        float m_depth_range{1.0f};
        uint32_t m_pool_size{0};
        uint32_t m_page_budget{1};
        float m_bias{1.0f};
        uint32_t m_pcf_kernel{1};

        // The pool (one layer of a depth array, sampled through the
        // comparison sampler at the cascades' binding), its depth target and
        // the comparison sampler.
        gpu::texture m_pool{};
        gpu::render_target m_target{};
        gpu::sampler m_compare_sampler{};

        gpu::shader_module m_vertex_shader{};
        gpu::pipeline m_pipeline{};
        instanced_shadow_pipeline m_instanced{};
        skinned_shadow_pipeline m_skinned{};
        alpha_tested_shadow_pipeline m_alpha_tested{};
        gpu::bind_group_layout m_light_layout{};
        gpu::bind_group_layout m_draw_layout{};
        gpu::bind_group m_light_bind_group{};

        // The page clear: a fullscreen triangle at the far depth, drawn in a
        // page's viewport while the pool keeps other pages.
        gpu::buffer m_clear_vertices{};
        gpu::shader_module m_clear_shader{};
        gpu::pipeline m_clear_pipeline{};

        // The pool's pages, shared by the views, and the view that last drew
        // into the pool.
        virtual_shadow_page_cache m_cache{};
        const view_state* m_pool_writer{nullptr};
        virtual_shadow_clipmap m_clipmap{};
        std::vector<caster_record> m_seen;
        // Counts this pass's frames from 1, so a record never seen reads as
        // frame 0, never the frame before.
        uint64_t m_frame{1};

        // Reused from frame to frame: the requests, the pages placed, the
        // casters (their draws and clipmap rectangles) and what each page draws.
        virtual_shadow_requests m_requests{};
        std::vector<virtual_shadow_page> m_placed;
        std::vector<draw_item> m_casters;
        std::vector<core::math::vec4> m_caster_rects;
        std::vector<uint8_t> m_caster_bounded;
        std::vector<draw_item> m_items;
        std::vector<page_render> m_pages;
        std::vector<uint32_t> m_words;
        bool m_clear_pool{false};
    };
} // namespace rendering_engine
