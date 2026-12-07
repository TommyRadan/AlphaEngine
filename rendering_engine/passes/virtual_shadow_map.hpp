// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file virtual_shadow_map.hpp
 * @brief The directional virtual shadow map's clipmap, page requests, page cache and the buffer the lit shaders
 *        read it through; device-free.
 *
 * The sun's shadow is one virtual depth map per **clipmap level**, every level a window of
 * @ref virtual_shadow_level_pages x @ref virtual_shadow_level_pages pages of
 * @ref virtual_shadow_page_texels texels a side, centred on the camera in light space, level k twice the
 * extent of level k - 1. Only the pages that hold a receiver the camera sees are given depth: a page is a
 * slot of the **physical pool**, one depth texture of square slots, and keeps its depth from frame to frame
 * until a caster that reaches it changes or the light turns.
 *
 * Positions on a level's plane are its **clipmap coordinates**: light-space x and the negated light-space y,
 * so the second axis grows the way texture rows do. Page (qx, qy) of a level covers the clipmap coordinates
 * [q * size, (q + 1) * size) of that level's @ref virtual_shadow_clipmap::page_size. A fragment at distance
 * d from the camera reads the first level whose @ref virtual_shadow_clipmap::coverage_radius reaches d
 * (@ref virtual_shadow_clipmap::level_for_distance), so a texel spans about the same share of the screen at
 * every distance, and falls back to a coarser level where its page holds no depth yet.
 */

#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include <core/math/math.hpp>

namespace rendering_engine
{
    /** @brief Texels a side of one page. */
    inline constexpr uint32_t virtual_shadow_page_texels = 128;

    /** @brief Pages a side of one clipmap level's window. */
    inline constexpr uint32_t virtual_shadow_level_pages = 16;

    /** @brief Pages in one level's window. */
    inline constexpr uint32_t virtual_shadow_window_pages = virtual_shadow_level_pages * virtual_shadow_level_pages;

    /** @brief Upper bound of the clipmap's levels; the shaders' table holds this many windows. */
    inline constexpr uint32_t virtual_shadow_max_levels = 16;

    /**
     * @brief How many pages the window reaches past the camera in every direction, at least, in the
     *        distance a level covers: half the window, less the page the camera stands in and half a page
     *        for the filter's kernel.
     */
    inline constexpr float virtual_shadow_coverage_pages = 0.5f * static_cast<float>(virtual_shadow_level_pages) - 1.5f;

    /**
     * @brief One frame's clipmap: the light's frame, the camera it follows and each level's window.
     */
    struct virtual_shadow_clipmap
    {
        /** @brief Levels in use, 1 to @ref virtual_shadow_max_levels. */
        uint32_t level_count{0};

        /** @brief Edge of level 0's window, in world units. */
        float first_extent{1.0f};

        /** @brief World to light space: the light's rotation, looking down -z along its direction. */
        core::math::mat4 light_rotation{1.0f};

        /** @brief The camera's world position, which the levels are picked by distance from. */
        core::math::vec3 camera{0.0f, 0.0f, 0.0f};

        /**
         * @brief The light-space depth every page's box is centred on, snapped to a quarter of
         *        @ref depth_range so it changes only when the camera moves that far along the light.
         */
        float depth_center{0.0f};

        /** @brief Light-space depth every page's box spans, centred on @ref depth_center. */
        float depth_range{1.0f};

        /** @brief Each level's window: the clipmap page coordinates of its first page. */
        std::array<int32_t, virtual_shadow_max_levels> origin_x{};
        std::array<int32_t, virtual_shadow_max_levels> origin_y{};

        /**
         * @brief Each level's reach of the camera frustum, the frustum cut at the level's coverage radius,
         *        as a rectangle of clipmap coordinates: min in xy, max in zw.
         */
        std::array<core::math::vec4, virtual_shadow_max_levels> footprint{};

        /** @brief World edge of a page of @p level. */
        [[nodiscard]] float page_size(uint32_t level) const noexcept;

        /** @brief World edge of a texel of @p level. */
        [[nodiscard]] float texel_size(uint32_t level) const noexcept;

        /** @brief Distance from the camera every point of which @p level's window holds. */
        [[nodiscard]] float coverage_radius(uint32_t level) const noexcept;

        /**
         * @brief The finest level whose coverage radius reaches a receiver @p distance from the camera, or
         *        -1 past the last level's.
         */
        [[nodiscard]] int32_t level_for_distance(float distance) const noexcept;

        /** @brief The clipmap coordinates of world point @p world. */
        [[nodiscard]] core::math::vec2 clipmap_coordinates(const core::math::vec3& world) const noexcept;

        /**
         * @brief The depth, 0 nearest the light and 1 farthest, a page's box gives world point @p world.
         */
        [[nodiscard]] float depth(const core::math::vec3& world) const noexcept;

        /**
         * @brief The orthographic view-projection page (@p x, @p y) of @p level renders with: its square of
         *        clipmap coordinates over the clipmap's depth range.
         */
        [[nodiscard]] core::math::mat4 page_view_projection(uint32_t level, int32_t x, int32_t y) const noexcept;
    };

    /**
     * @brief Fits the clipmap of @p level_count levels, level 0 @p first_extent world units across, to the
     *        camera at @p camera_world with view @p view and projection @p projection, for a light shining
     *        along @p light_direction, over @p depth_range world units of light-space depth.
     *
     * Each level's window is centred on the camera's page and moves a whole page at a time, so a page keeps
     * its place, and its depth, as the camera moves.
     */
    [[nodiscard]] virtual_shadow_clipmap fit_virtual_shadow_clipmap(const core::math::vec3& light_direction,
                                                                    const core::math::vec3& camera_world,
                                                                    const core::math::mat4& view,
                                                                    const core::math::mat4& projection,
                                                                    uint32_t level_count,
                                                                    float first_extent,
                                                                    float depth_range);

    /**
     * @brief The pages one frame asks for: a bit per page of each level's window, by window position
     *        (y * @ref virtual_shadow_level_pages + x).
     */
    struct virtual_shadow_requests
    {
        std::array<std::bitset<virtual_shadow_window_pages>, virtual_shadow_max_levels> pages{};

        /** @brief Asks for nothing. */
        void clear() noexcept;

        /** @brief Pages asked for over every level. */
        [[nodiscard]] std::size_t count() const noexcept;

        /**
         * @brief Asks for every page of @p level's window that a receiver with world bounds @p receiver can
         *        put a visible point in: the receiver's rectangle of clipmap coordinates, cut to the level's
         *        frustum footprint and to the square its coverage radius spans around the camera. A receiver
         *        wholly past that radius asks nothing of the level, and a coarser level asks for every page a
         *        finer one does, so a fragment can fall back to it.
         */
        void request_receiver(const virtual_shadow_clipmap& clipmap, const core::math::aabb& receiver);

        /** @brief Asks, in every level, for the whole frustum footprint: a receiver without bounds. */
        void request_footprint(const virtual_shadow_clipmap& clipmap);

    private:
        void request_rect(
            const virtual_shadow_clipmap& clipmap, uint32_t level, float min_x, float min_y, float max_x, float max_y);
    };

    /** @brief A page that takes depth this frame: its slot of the pool, its level and its page coordinates. */
    struct virtual_shadow_page
    {
        uint32_t slot{0};
        uint32_t level{0};
        int32_t x{0};
        int32_t y{0};
    };

    /**
     * @brief The pages of the physical pool: which page each slot holds, whether its depth is current, and
     *        the frame each was last asked for, kept from frame to frame.
     *
     * Each frame: @ref begin_frame with the frame's clipmap (a light that turned, or a depth range that
     * moved, drops every page), then @ref invalidate for every caster that changed, then @ref allocate with
     * the frame's requests, which keeps every asked-for page that holds current depth, and gives the others
     * a slot, the coarsest level first, up to a budget of pages rendered per frame: a free slot, or the one
     * asked for least recently that this frame does not ask for. A page left without a slot reads no depth;
     * the lit shader falls back to a coarser level there.
     */
    class virtual_shadow_page_cache
    {
    public:
        /** @brief A cache of @p slot_count empty slots. */
        explicit virtual_shadow_page_cache(uint32_t slot_count = 0);

        /** @brief Empties every slot, of which there are @p slot_count. */
        void reset(uint32_t slot_count);

        /** @brief Slots of the pool. */
        [[nodiscard]] uint32_t slot_count() const noexcept;

        /**
         * @brief Starts a frame over @p clipmap: drops every page when its light rotation, depth range or
         *        level layout differ from the frame before.
         */
        void begin_frame(const virtual_shadow_clipmap& clipmap);

        /** @brief Drops every page. */
        void invalidate_all() noexcept;

        /**
         * @brief Marks stale the depth of every page whose square overlaps world bounds @p bounds seen from
         *        the light, in every level, so it is rendered again.
         */
        void invalidate(const core::math::aabb& bounds);

        /**
         * @brief Keeps or places every page @p requests asks for and appends the ones to render this frame to
         *        @p to_render (cleared first), at most @p render_budget of them, the coarsest level first.
         */
        void allocate(const virtual_shadow_requests& requests,
                      uint32_t render_budget,
                      std::vector<virtual_shadow_page>& to_render);

        /**
         * @brief The slot of page (@p x, @p y) of @p level if it holds current depth, otherwise -1.
         */
        [[nodiscard]] int32_t resident_slot(uint32_t level, int32_t x, int32_t y) const noexcept;

        /** @brief Pages holding current depth. */
        [[nodiscard]] uint32_t resident_count() const noexcept;

    private:
        struct slot_state
        {
            uint64_t key{0};
            uint64_t last_requested{0};
            bool used{false};
            bool current{false};
            uint32_t level{0};
            int32_t x{0};
            int32_t y{0};
        };

        [[nodiscard]] static uint64_t page_key(uint32_t level, int32_t x, int32_t y) noexcept;
        [[nodiscard]] int32_t take_slot();

        std::vector<slot_state> m_slots;
        std::unordered_map<uint64_t, uint32_t> m_pages;
        std::vector<uint32_t> m_free;
        uint64_t m_frame{0};
        virtual_shadow_clipmap m_clipmap{};
        bool m_has_clipmap{false};
    };

    /** @brief Header rows of the buffer the lit shaders read the virtual shadow map through. */
    inline constexpr uint32_t virtual_shadow_header_rows = 6 + virtual_shadow_max_levels;

    /** @brief uint4 rows of that buffer: the header, then four table entries a row. */
    inline constexpr uint32_t virtual_shadow_buffer_rows =
        virtual_shadow_header_rows + virtual_shadow_max_levels * virtual_shadow_window_pages / 4;

    /** @brief Bytes of that buffer. */
    inline constexpr std::size_t virtual_shadow_buffer_size = std::size_t{virtual_shadow_buffer_rows} * 16;

    /** @brief What the lit shaders filter the virtual shadow map with. */
    struct virtual_shadow_shading
    {
        /** @brief Index of the shadowed light among the packed directional lights. */
        int32_t light_index{-1};

        /** @brief Hardware-filtered PCF taps per side. */
        uint32_t pcf_kernel{1};

        /** @brief Receiver depth bias, in texels of the level read. */
        float bias_texels{1.0f};

        /** @brief Edge of the physical pool, in texels. */
        uint32_t pool_size{0};
    };

    /**
     * @brief Writes the buffer the lit shaders read the virtual shadow map through
     *        (@c shaders/include/shadows.hlsli's VirtualShadow) into @p out, @ref virtual_shadow_buffer_rows
     *        rows of four words: the header — the active flag, the level count, the light and the kernel; the
     *        page size of level 0, the depth range, the bias and the pool's edge; the camera and the pool's
     *        slots a side; the three rows of the world to clipmap-and-depth transform; each level's window
     *        origin — then, per level, a word per window page, its slot plus one, 0 for none.
     *        With @p clipmap null it writes an inactive header.
     */
    void pack_virtual_shadow_buffer(const virtual_shadow_clipmap* clipmap,
                                    const virtual_shadow_page_cache& cache,
                                    const virtual_shadow_shading& shading,
                                    std::span<uint32_t> out);
} // namespace rendering_engine
