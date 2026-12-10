// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file surface_cache.hpp
 * @brief The surface cache of dynamic global illumination on the GPU: the
 *        atlas the placed meshes' surface cards are captured into.
 *
 * Owned by the renderer while @c graphics_settings::global_illumination is
 * @c dynamic, on a device with compute. The atlas is a square of
 * @c graphics_settings::surface_cache_resolution texels a side, three
 * colour targets over one depth:
 *
 * - albedo (@c rgba8_unorm): the surface's albedo, 1 in alpha where a
 *   surface was captured;
 * - normal and depth (@c rgba16_float): the surface's shading normal in its
 *   mesh's object space, and its depth along the card, 0 at the face the
 *   card looks from and 1 at the opposite one;
 * - emission (@c rgba16_float): the light the surface emits.
 *
 * Each frame, before any view records, @ref surface_cache::update gathers
 * the world's placed, rigid mesh proxies whose meshes have surface cards
 * (assets/surface_cards.hpp) and whose materials capture
 * (@c material::surface_capture_pipeline), and the plan
 * (lighting/surface_cache_plan.hpp) gives each card a tile and lists the
 * cards to capture this frame, nearest first, within the budget. The
 * capture pass (passes/surface_cache_capture_pass.hpp), in the frame's
 * primary view, then draws each listed card through its material's capture
 * twin: a viewport over the card's tile, cleared first
 * (@c shaders/passes/surface_cache_clear.hlsl), the mesh's full level drawn
 * through the card's orthographic projection (@ref surface_card_projection)
 * from its object space, with the scene pass's per-frame group but a view
 * block of the capture's own. A capture depends on the mesh and its
 * material alone, so a proxy that moves keeps its tiles; one whose mesh or
 * material changes is captured again.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/lighting/surface_cache_plan.hpp>
#include <rendering_engine/renderables/draw_item.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct command_encoder;
    } // namespace gpu

    struct render_world;
    struct material;
    struct frame_context;

    /** @brief See the file comment. */
    struct ALPHA_API surface_cache
    {
        /**
         * @brief A cache on @p device of an atlas @p resolution texels a side
         *        (rounded down to a power of two), capturing at most
         *        @p capture_budget cards a frame.
         */
        surface_cache(gpu::device& device, uint32_t resolution, uint32_t capture_budget);
        ~surface_cache();

        surface_cache(const surface_cache&) = delete;
        surface_cache& operator=(const surface_cache&) = delete;

        /** @brief Whether the device runs it and the atlas and the clear pipeline were made. */
        bool supported() const noexcept
        {
            return m_supported;
        }

        /**
         * @brief Places this frame's instances from @p world's mesh proxies
         *        around @p camera (in render space) and lists the cards to
         *        capture. Call once a frame, before any view records.
         */
        void update(const render_world& world, const core::math::vec3& camera);

        /**
         * @brief Whether the view @p ctx describes captures this frame's
         *        cards: the first primary view of the frame with the scene
         *        pass's view and cards to capture, which then records
         *        @ref record_capture. Uploads each capture's view block.
         */
        bool prepare_capture(const frame_context& ctx);

        /** @brief Records the captures @ref prepare_capture prepared into the atlas. */
        void record_capture(gpu::command_encoder& encoder);

        /** @brief The atlas's targets: 0 the albedo, 1 the normal and depth, 2 the emission. */
        gpu::texture atlas_texture(uint32_t index) const noexcept;

        const surface_cache_plan& plan() const noexcept
        {
            return m_plan;
        }

        /** @brief The cards captured this frame, by @ref record_capture. */
        uint32_t captured() const noexcept
        {
            return m_captured;
        }

        /** @brief The bytes of the atlas's targets. */
        std::size_t memory_bytes() const noexcept;

    private:
        // What a listed capture draws, gathered by update.
        struct pending_capture
        {
            uint32_t proxy_index{0};
            surface_cache_capture capture{};
            assets::surface_card card{};
            core::math::mat4 world{};
            material* mat{nullptr};
            uint32_t first_index{0};
            uint32_t index_count{0};
        };

        // What prepare_capture prepared for one capture.
        struct prepared_capture
        {
            std::size_t pending{0};
            std::array<uint32_t, 3> offsets{};
            gpu::pipeline pipeline{};
        };

        gpu::device* m_device{nullptr};
        bool m_supported{false};
        uint32_t m_resolution{0};
        surface_cache_plan m_plan;
        std::array<gpu::texture, 3> m_textures{};
        gpu::render_target m_target{};
        bool m_cleared{false};
        gpu::shader_module m_clear_vertex{};
        gpu::shader_module m_clear_fragment{};
        gpu::pipeline m_clear_pipeline{};

        std::vector<surface_cache_instance> m_instances;
        std::vector<pending_capture> m_pending;
        uint64_t m_prepared_frame{~uint64_t{0}};
        gpu::bind_group m_frame_group{};
        std::vector<prepared_capture> m_prepared;
        // The draw of each prepared capture, from the view's scene draws.
        std::vector<draw_item> m_items;
        uint32_t m_captured{0};
    };
} // namespace rendering_engine
