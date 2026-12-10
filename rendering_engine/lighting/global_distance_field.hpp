// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file global_distance_field.hpp
 * @brief The global distance field's device-free half: the clipmap's
 *        levels around the camera, the chunks a move or a change leaves to
 *        compose again, and the instances each chunk is composed from.
 *
 * **The clipmap.** @ref global_distance_field_levels levels, each a cube of
 * @ref global_distance_field_resolution cells a side, level @c l's cells
 * @ref global_distance_field_voxel times @c 2^l across, so each level spans
 * twice the extent of the one before. A level is cut into chunks of
 * @ref global_distance_field_chunk cells a side, and its window is the
 * @ref global_distance_field_chunks chunks a side whose middle holds the
 * camera (@ref level_window): a move of the camera by less than a chunk
 * moves no window. Each cell lives in its level's texture at its world
 * cell index wrapped by the resolution (@ref cell_texel), so a window that
 * moves by a chunk keeps every chunk it still covers where it was and
 * only the chunks it newly covers are composed (@ref exposed_chunks).
 *
 * **A cell's distance** is the least of the distances of the instances
 * whose meshes' fields reach it, each in world units, clamped to the
 * level's reach (@ref level_reach): an instance further from a chunk than
 * that adds nothing to it (@ref instance_reaches).
 *
 * **The plan.** @ref global_distance_field_plan keeps, per level, the
 * window and which of its chunks hold their current distances. Each frame
 * it is handed the camera and the frame's instances, each with a key and a
 * revision that changes whenever the instance moves or its mesh changes;
 * a new, changed or removed instance leaves the chunks its old and new
 * bounds reach to compose again (stale: they hold the distances from
 * before the change), and a window that moves leaves the chunks it newly
 * covers to compose (missing: their slots hold another chunk's). It then
 * picks at most a budget of those chunks: each level an equal share first,
 * so what changes near the camera cannot keep the coarser levels from
 * finishing, then what is left the finest level first; within a level the
 * missing chunks before the stale ones and the nearest the camera first,
 * each with the instances that reach it, listed level by level. A level is
 * ready once none of its chunks is missing.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/vec3.hpp>

namespace rendering_engine
{
    /** @brief The clipmap's levels. */
    inline constexpr uint32_t global_distance_field_levels = 4;

    /** @brief The cells along each axis of a level. */
    inline constexpr uint32_t global_distance_field_resolution = 64;

    /** @brief The cells along each axis of a chunk. */
    inline constexpr uint32_t global_distance_field_chunk = 8;

    /** @brief The chunks along each axis of a level's window. */
    inline constexpr uint32_t global_distance_field_chunks =
        global_distance_field_resolution / global_distance_field_chunk;

    /** @brief The chunks of a level's window. */
    inline constexpr uint32_t global_distance_field_chunks_per_level =
        global_distance_field_chunks * global_distance_field_chunks * global_distance_field_chunks;

    /** @brief The edge of the finest level's cells, in world units. */
    inline constexpr float global_distance_field_voxel = 0.25f;

    /** @brief The distance a level holds, in its own cells: what lies further reads as this far. */
    inline constexpr float global_distance_field_reach_cells = 4.0f;

    /** @brief The chunks the plan composes in a frame by default. */
    inline constexpr uint32_t global_distance_field_chunk_budget = 64;

    /** @brief A chunk of a level, by its index in world chunks of that level. */
    struct distance_field_chunk
    {
        int32_t x{0};
        int32_t y{0};
        int32_t z{0};

        bool operator==(const distance_field_chunk&) const = default;
    };

    /** @brief The edge of level @p level's cells. */
    ALPHA_API float level_voxel(uint32_t level) noexcept;

    /** @brief The distance level @p level holds: @ref global_distance_field_reach_cells of its cells. */
    ALPHA_API float level_reach(uint32_t level) noexcept;

    /** @brief The edge of level @p level's chunks. */
    ALPHA_API float level_chunk_size(uint32_t level) noexcept;

    /**
     * @brief The first chunk of level @p level's window around @p camera:
     *        the chunk holding the camera, less half the window, so the
     *        camera's chunk is one of the window's middle two.
     */
    ALPHA_API distance_field_chunk level_window(const core::math::vec3& camera, uint32_t level) noexcept;

    /** @brief The world box chunk @p chunk of level @p level covers. */
    ALPHA_API core::math::aabb chunk_bounds(const distance_field_chunk& chunk, uint32_t level) noexcept;

    /** @brief Whether @p chunk lies in the window from @p window. */
    ALPHA_API bool in_window(const distance_field_chunk& chunk, const distance_field_chunk& window) noexcept;

    /**
     * @brief The slot of @p chunk in its level's texture, in [0,
     *        @ref global_distance_field_chunks_per_level): its coordinates
     *        wrapped by the window's chunks, x fastest. The chunks of one
     *        window take every slot once.
     */
    ALPHA_API uint32_t chunk_slot(const distance_field_chunk& chunk) noexcept;

    /** @brief The texel of world cell @p cell in its level's texture: each coordinate wrapped by the resolution. */
    ALPHA_API std::array<uint32_t, 3> cell_texel(const std::array<int32_t, 3>& cell) noexcept;

    /** @brief The chunks of the window from @p to that the window from @p from does not cover. */
    ALPHA_API std::vector<distance_field_chunk> exposed_chunks(const distance_field_chunk& from,
                                                               const distance_field_chunk& to);

    /**
     * @brief The chunks of the window from @p window that @p box, grown by
     *        level @p level's reach, overlaps.
     */
    ALPHA_API std::vector<distance_field_chunk>
    chunks_reached(const core::math::aabb& box, uint32_t level, const distance_field_chunk& window);

    /** @brief Whether an instance of world bounds @p bounds adds to chunk @p chunk of level @p level. */
    ALPHA_API bool
    instance_reaches(const core::math::aabb& bounds, const distance_field_chunk& chunk, uint32_t level) noexcept;

    /** @brief An instance the global field is composed from, as the plan sees it. */
    struct distance_field_instance
    {
        /** @brief Which instance this is, the same from frame to frame. */
        uint64_t key{0};
        /** @brief Changes whenever the instance moves or its mesh or field changes. */
        uint64_t revision{0};
        /** @brief The world box its mesh's field covers. */
        core::math::aabb bounds{};
    };

    /** @brief A chunk to compose this frame, and the instances it is composed from. */
    struct distance_field_chunk_update
    {
        uint32_t level{0};
        distance_field_chunk chunk{};
        /** @brief Its instances' indices into the frame's instances, a run of @ref
         * global_distance_field_plan::instance_list. */
        uint32_t first_instance{0};
        uint32_t instance_count{0};
    };

    /** @brief The global distance field's plan; see the file comment. */
    class ALPHA_API global_distance_field_plan
    {
    public:
        /**
         * @brief Takes this frame's camera and instances and picks at most
         *        @p budget chunks to compose, into @ref updates and
         *        @ref instance_list.
         */
        void update(const core::math::vec3& camera,
                    std::span<const distance_field_instance> instances,
                    uint32_t budget = global_distance_field_chunk_budget);

        /** @brief Forgets every window and chunk, so the next update composes everything again. */
        void reset() noexcept;

        /** @brief The chunks the last update picked. */
        const std::vector<distance_field_chunk_update>& updates() const noexcept
        {
            return m_updates;
        }

        /** @brief The instance indices the picked chunks' runs name. */
        const std::vector<uint32_t>& instance_list() const noexcept
        {
            return m_instance_list;
        }

        /** @brief Level @p level's window. */
        distance_field_chunk window(uint32_t level) const noexcept
        {
            return m_levels[level].window;
        }

        /** @brief Whether level @p level has no chunk missing: each holds its chunk's distances, stale or not. */
        bool ready(uint32_t level) const noexcept;

        /** @brief The chunks left to compose, missing or stale, over every level. */
        uint32_t pending_chunks() const noexcept;

        /** @brief The chunks missing, over every level. */
        uint32_t missing_chunks() const noexcept;

    private:
        // What a slot holds: nothing of its chunk yet (a window that moved
        // or the first frame gave it the chunk), its chunk's distances
        // before an instance near it changed, or its current distances.
        enum class chunk_state : uint8_t
        {
            missing,
            stale,
            current,
        };

        struct level_state
        {
            distance_field_chunk window{};
            bool placed{false};
            // Whether each slot holds its chunk's current distances.
            std::array<chunk_state, global_distance_field_chunks_per_level> chunks{};
        };

        struct seen_instance
        {
            uint64_t revision{0};
            core::math::aabb bounds{};
            bool present{false};
        };

        void invalidate(const core::math::aabb& bounds);

        std::array<level_state, global_distance_field_levels> m_levels{};
        std::unordered_map<uint64_t, seen_instance> m_seen;
        std::vector<distance_field_chunk_update> m_updates;
        std::vector<uint32_t> m_instance_list;
    };
} // namespace rendering_engine
