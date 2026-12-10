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
#include <span>
#include <unordered_map>
#include <vector>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/lighting/screen_probes.hpp>
#include <rendering_engine/lighting/surface_cache_lighting.hpp>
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

    /**
     * @brief The block one card is lit with (the CardLight block of
     *        @c shaders/passes/surface_cache_lighting.hlsl, std140): the
     *        inverse of its projection, its proxy's world matrix and its
     *        tile's first texel and size.
     */
    struct gpu_surface_card_light
    {
        core::math::mat4 card_to_object{};
        core::math::mat4 world{};
        std::array<float, 4> tile{};
    };
    static_assert(sizeof(gpu_surface_card_light) == 144);

    /** @brief See the file comment. */
    struct ALPHA_API surface_cache
    {
        /**
         * @brief A cache on @p device of an atlas @p resolution texels a side
         *        (rounded down to a power of two), capturing at most
         *        @p capture_budget and lighting at most @p lighting_budget
         *        cards a frame, lit with the scene pass's per-frame layout
         *        @p frame_layout at slot 0.
         */
        surface_cache(gpu::device& device,
                      gpu::bind_group_layout frame_layout,
                      uint32_t resolution,
                      uint32_t capture_budget,
                      uint32_t lighting_budget);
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

        /**
         * @brief Whether the view @p ctx describes lights this frame's cards
         *        (lighting/surface_cache_lighting.hpp's schedule): the view
         *        that captured them, or the first primary view of a frame
         *        with nothing to capture, which then records
         *        @ref record_lighting. Uploads each card's block.
         */
        bool prepare_lighting(const frame_context& ctx);

        /** @brief Records the lighting @ref prepare_lighting prepared into the radiance atlas. */
        void record_lighting(gpu::command_encoder& encoder);

        /** @brief The atlas's targets: 0 the albedo, 1 the normal and depth, 2 the emission. */
        gpu::texture atlas_texture(uint32_t index) const noexcept;

        /**
         * @brief The radiance atlas (@c rgba16_float, the atlas's layout):
         *        the light leaving each captured texel, as last lit; black
         *        where no surface is.
         */
        gpu::texture radiance_texture() const noexcept
        {
            return m_radiance;
        }

        const surface_cache_lighting_schedule& lighting() const noexcept
        {
            return m_lighting;
        }

        /** @brief The cards lit this frame, by @ref record_lighting. */
        uint32_t lit() const noexcept
        {
            return m_lit;
        }

        const surface_cache_plan& plan() const noexcept
        {
            return m_plan;
        }

        /** @brief The cards captured this frame, by @ref record_capture. */
        uint32_t captured() const noexcept
        {
            return m_captured;
        }

        /**
         * @brief Writes the records a ray reads the cache through
         *        (lighting/screen_probes.hpp's @ref gpu_surface_instance_record
         *        and @ref gpu_surface_card_record): one instance record per
         *        key of @p instance_keys, in that order (the ray-tracing
         *        scene's instance order), naming the cards of the instance
         *        this frame's @ref update found captured (the first ones, in
         *        the order they are captured), and none for any other. Call
         *        after @ref update, before any view records.
         */
        void update_trace_records(std::span<const uint64_t> instance_keys);

        /**
         * @brief @ref update_trace_records with an instance record per proxy
         *        handle index, the order the global distance field's
         *        instance textures name them in: record @c i the instance
         *        whose proxy's handle index is @c i, none where no cached
         *        instance has it.
         */
        void update_trace_records_by_proxy();

        /** @brief The instance records of @ref update_trace_records; invalid before it. */
        gpu::buffer instance_records() const noexcept
        {
            return m_instance_buffer;
        }

        /** @brief How many instance records @ref update_trace_records wrote. */
        uint32_t instance_record_count() const noexcept
        {
            return static_cast<uint32_t>(m_instance_records.size());
        }

        /** @brief The card records of @ref update_trace_records; invalid before it. */
        gpu::buffer card_records() const noexcept
        {
            return m_card_buffer;
        }

        /** @brief The bytes of the atlas's targets and the radiance atlas. */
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

        // What a card lit this frame is lit with, gathered by update.
        struct pending_light
        {
            gpu_surface_card_light block{};
            shadow_atlas_tile tile{};
            uint32_t width{0};
            uint32_t height{0};
        };

        // What each instance was last seen with: whether its revision or
        // its placement moved tells the schedule it changed.
        struct last_seen
        {
            uint64_t revision{0};
            core::math::mat4 world{};
        };

        // What a ray reads of an instance: its placement and its cards.
        struct trace_source
        {
            core::math::mat4 world{};
            const std::vector<assets::surface_card>* cards{nullptr};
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

        // The lighting: the radiance atlas and its target, the schedule, the
        // pipeline over the scene's per-frame layout and the cache's group,
        // and the frame's cards.
        gpu::bind_group_layout m_frame_layout{};
        surface_cache_lighting_schedule m_lighting;
        gpu::texture m_radiance{};
        gpu::render_target m_radiance_target{};
        bool m_radiance_cleared{false};
        gpu::shader_module m_lighting_vertex{};
        gpu::shader_module m_lighting_fragment{};
        gpu::bind_group_layout m_card_layout{};
        gpu::bind_group m_card_group{};
        gpu::pipeline m_lighting_pipeline{};
        std::unordered_map<uint64_t, last_seen> m_last_seen;
        std::vector<pending_light> m_pending_lights;
        std::vector<uint32_t> m_light_offsets;
        std::array<uint32_t, 3> m_scene_offsets{};
        uint64_t m_lit_frame{~uint64_t{0}};
        uint32_t m_lit{0};

        // The trace records: this frame's sources by key, the records and
        // the buffers they are written to, grown as they need.
        std::unordered_map<uint64_t, trace_source> m_trace_sources;
        std::vector<gpu_surface_instance_record> m_instance_records;
        std::vector<gpu_surface_card_record> m_card_records;
        gpu::buffer m_instance_buffer{};
        gpu::buffer m_card_buffer{};
        std::size_t m_instance_capacity{0};
        std::size_t m_card_capacity{0};
    };
} // namespace rendering_engine
