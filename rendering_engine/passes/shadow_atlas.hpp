// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shadow_atlas.hpp
 * @brief The tiles of the local-light shadow atlas: a buddy allocator of
 *        square power-of-two tiles and the per-view assignment of tiles to
 *        the shadowed point and spot lights, stable from frame to frame,
 *        and the record of what each tile holds, which says whether a
 *        tile must be rendered again. Device-free and unit-tested.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    /** @brief The most tiles one light takes: a point light's six cube faces. */
    inline constexpr uint32_t max_shadow_atlas_tiles_per_light = 6;

    /** @brief A square tile of the atlas, in texels from its top-left corner. */
    struct shadow_atlas_tile
    {
        uint32_t x{0};
        uint32_t y{0};
        uint32_t size{0};

        constexpr bool operator==(const shadow_atlas_tile& other) const noexcept = default;
    };

    /**
     * @brief A buddy allocator of the atlas's square tiles.
     *
     * The atlas is a square of a power-of-two edge, cut as a quadtree: a
     * tile of edge @c s is one quadrant of a free tile of edge @c 2s, split
     * on demand, and four free sibling quadrants merge back into their
     * parent when the last of them is released. Every tile is a power of
     * two between @ref min_tile_size and the atlas edge, aligned to its own
     * size, so tiles never overlap and freeing never fragments the atlas
     * for good. Among free tiles of a size the topmost, then leftmost, is
     * handed out first, so the same requests in the same order land on the
     * same tiles.
     */
    class shadow_atlas_allocator
    {
    public:
        /**
         * @brief Frees every tile and sets the atlas up again: @p atlas_size
         *        and @p min_tile_size are rounded down to powers of two,
         *        the minimum to at most the atlas edge.
         */
        void reset(uint32_t atlas_size, uint32_t min_tile_size);

        uint32_t atlas_size() const noexcept
        {
            return m_atlas_size;
        }

        uint32_t min_tile_size() const noexcept
        {
            return m_min_tile_size;
        }

        /**
         * @brief Takes a free tile of edge @p size (rounded up to a power of
         *        two, at least @ref min_tile_size) into @p out.
         * @return False, leaving @p out alone, when no tile of that size is
         *         free or it is larger than the atlas.
         */
        bool allocate(uint32_t size, shadow_atlas_tile& out);

        /** @brief Gives back a tile @ref allocate handed out. */
        void release(const shadow_atlas_tile& tile);

        /** @brief Texels not held by any tile. */
        uint64_t free_area() const noexcept;

    private:
        // The quadtree level of a tile of edge @p size: 0 is the atlas.
        uint32_t level_of(uint32_t size) const noexcept;

        // Inserts the free tile at (@p x, @p y) into @p level's list, in
        // top-to-bottom, left-to-right order.
        void insert_free(uint32_t level, uint32_t x, uint32_t y);

        // Removes the free tile at (@p x, @p y) from @p level's list; false
        // when it is not free.
        bool remove_free(uint32_t level, uint32_t x, uint32_t y);

        uint32_t m_atlas_size{0};
        uint32_t m_min_tile_size{0};

        // The free tiles of each level, as (y << 32 | x), sorted.
        std::vector<std::vector<uint64_t>> m_free;
    };

    /** @brief One light asking for tiles: its key, its tile count and the edge it would like. */
    struct shadow_atlas_request
    {
        // Identifies the light from frame to frame (see local_shadow_caster::key).
        uint64_t key{0};

        // 1 for a spot light, 6 for a point light.
        uint32_t tile_count{1};

        // The edge the light's priority earns it; it may get less.
        uint32_t tile_size{0};
    };

    /** @brief The tiles one request got: @ref tile_count of edge @ref tile_size, or none. */
    struct shadow_atlas_grant
    {
        uint32_t tile_size{0};
        uint32_t tile_count{0};
        std::array<shadow_atlas_tile, max_shadow_atlas_tiles_per_light> tiles{};

        /** @brief Whether the light got its tiles, and so casts a shadow. */
        bool valid() const noexcept
        {
            return tile_size != 0;
        }
    };

    /**
     * @brief The tiles of one view's shadowed lights, kept from one frame to
     *        the next.
     *
     * Each frame the view hands @ref assign its shadowed lights' requests,
     * the most important first. A light that keeps asking for the same
     * count and edge keeps its tiles, so a light's shadow does not jump
     * around the atlas; a light that no longer asks gives its tiles back.
     * A request that does not fit takes the tiles of the least important
     * lights after it that kept theirs (which then ask again, in their own
     * turn), and failing that tries half the edge, down to the atlas's
     * minimum tile; a light that fits nowhere gets no grant and casts no
     * shadow, so lights past what the atlas holds lose their shadows from
     * the least important up, after first losing resolution.
     */
    class shadow_atlas_assignment
    {
    public:
        /**
         * @brief Sets the atlas up, freeing every tile when @p atlas_size or
         *        @p min_tile_size differs from what it holds.
         */
        void configure(uint32_t atlas_size, uint32_t min_tile_size);

        /**
         * @brief Grants each of @p requests its tiles, in @p out (resized to
         *        match, one grant per request at its index).
         */
        void assign(std::span<const shadow_atlas_request> requests, std::vector<shadow_atlas_grant>& out);

        const shadow_atlas_allocator& allocator() const noexcept
        {
            return m_allocator;
        }

    private:
        // The tiles a light held at the end of the last assign.
        struct held
        {
            uint64_t key{0};
            shadow_atlas_grant grant{};
        };

        // Gives back every tile of @p grant.
        void release(const shadow_atlas_grant& grant);

        // Takes @p count tiles of edge @p size into @p out, all or none.
        bool allocate(uint32_t count, uint32_t size, shadow_atlas_grant& out);

        shadow_atlas_allocator m_allocator;
        std::vector<held> m_held;
    };

    /**
     * @brief What a tile of the atlas was last rendered with, which decides
     *        whether the depth it holds can be kept.
     *
     * A tile holds a light's view of its casters. When the tile is the same
     * rectangle of the atlas, its view-projection is the same and the
     * casters reaching it are the same draws, none of which changed since
     * the frame before (no new placement, description, pose or instances),
     * the depth it holds is what rendering it again would write, so the
     * pass keeps it instead. Each frame the pass asks @ref keep for every
     * tile it shows, with a signature of the casters reaching it
     * (@ref shadow_caster_signature), then @ref end_frame forgets every
     * tile it did not ask about; @ref invalidate forgets them all (another
     * view drew over the atlas, or the atlas was never drawn).
     */
    class shadow_tile_cache
    {
    public:
        /**
         * @brief Whether @p tile still holds the view @p view_projection of
         *        casters with signature @p casters, as it did at the end of
         *        the last frame, and none of them changed
         *        (@p casters_changed false). Records the tile's view and
         *        casters either way, for the next frame.
         */
        bool keep(const shadow_atlas_tile& tile,
                  const core::math::mat4& view_projection,
                  uint64_t casters,
                  bool casters_changed);

        /** @brief Forgets the tiles @ref keep was not asked about since the last call. */
        void end_frame();

        /** @brief Forgets every tile: none is kept next frame. */
        void invalidate() noexcept;

        /** @brief The tiles the cache remembers. */
        std::size_t size() const noexcept
        {
            return m_entries.size();
        }

    private:
        struct entry
        {
            shadow_atlas_tile tile{};
            core::math::mat4 view_projection{};
            uint64_t casters{0};
            bool seen{false};
        };

        std::vector<entry> m_entries;
    };

    /**
     * @brief Folds one caster into a tile's caster signature
     *        (@ref shadow_tile_cache::keep): @p signature for the casters
     *        before it, and what names the caster's draw, from its proxy to
     *        the geometry and material it draws with. Start from
     *        @ref shadow_signature_seed.
     */
    uint64_t shadow_caster_signature(uint64_t signature, std::span<const uint64_t> caster) noexcept;

    /** @brief The signature of a tile no caster reaches. */
    inline constexpr uint64_t shadow_signature_seed = 0xcbf29ce484222325ull;

    /**
     * @brief The tile edge the shadowed light of rank @p rank among the
     *        shadowed lights of its kind asks for: @p base_size for the
     *        first, half of it for the next two, a quarter for the four
     *        after them, and so on, never below @p min_size.
     */
    uint32_t shadow_atlas_tile_size(uint32_t base_size, uint32_t rank, uint32_t min_size) noexcept;

    /** @brief The look direction and up of one cube face a light's shadow renders. */
    struct shadow_cube_face
    {
        core::math::vec3 dir{1.0f, 0.0f, 0.0f};
        core::math::vec3 up{0.0f, 0.0f, 1.0f};
    };

    /**
     * @brief A point light's six cube faces, +X, -X, +Y, -Y, +Z, -Z, in the
     *        order its tiles hold them and the lit shaders pick a face in
     *        (point_shadow_face in shaders/include/shadows.hlsli).
     */
    std::array<shadow_cube_face, 6> point_shadow_faces() noexcept;

    /**
     * @brief An area light's six cube faces, in the order of
     *        @ref point_shadow_faces: a tube's are a point light's, on the
     *        world axes; a rect's and a disc's are in its own frame, its
     *        forward axis for X, its tangent for Y and their cross product
     *        for Z. A one-sided rect or disc renders all but the second
     *        (behind it), so its tiles hold faces 0, 2, 3, 4 and 5.
     */
    std::array<shadow_cube_face, 6> area_shadow_faces(const light_proxy& light) noexcept;

    /**
     * @brief Which of an area light's tiles holds the receiver at
     *        @p to_receiver from its centre, or -1 for one behind a one-sided
     *        rect or disc, which it lights nothing at: the CPU twin of the
     *        face pick in area_shadow (shaders/include/shadows.hlsli), the
     *        face of the major axis of @p to_receiver in the faces' frame.
     */
    int area_shadow_tile(const light_proxy& light, const core::math::vec3& to_receiver) noexcept;
} // namespace rendering_engine
