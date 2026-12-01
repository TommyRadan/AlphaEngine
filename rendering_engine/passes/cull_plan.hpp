// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file cull_plan.hpp
 * @brief How a pass's ordered draws become GPU-culled indirect batches: the
 *        per-draw records a culling dispatch tests, the batches its
 *        compaction writes indirect records for, and the order the pass
 *        issues batches and direct draws in. Device-free.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <core/math/aabb.hpp>
#include <core/math/vec4.hpp>

namespace rendering_engine
{
    /**
     * @brief What a run of draws must share to be issued as one indirect
     *        call: everything bound between draws (pipelines, material,
     *        vertex and index buffers, stride, per-draw group), as opaque
     *        words compared for equality.
     */
    using cull_batch_key = std::array<uint64_t, 6>;

    /**
     * @brief One draw a pass offers for GPU culling, in the pass's order.
     *
     * An @ref eligible draw is an indexed, non-instanced draw with world
     * bounds, whose record a culling dispatch can name by its draw index
     * (its first instance); every other draw is issued directly.
     */
    struct cull_candidate
    {
        cull_batch_key key{};
        bool eligible{false};
        core::math::aabb bounds{};
        uint32_t index_count{0};
        uint32_t first_index{0};
        int32_t base_vertex{0};
        uint32_t draw_index{0};
    };

    /**
     * @brief One draw's record in the culling input, in the std430 layout of
     *        @c CullMember in shaders/passes/gpu_cull.comp.glsl: its world
     *        box (the view it is tested against in the minimum's w, as the
     *        bits of a uint) and the indexed draw it becomes if kept.
     */
    struct gpu_cull_member
    {
        core::math::vec4 bounds_min{};
        core::math::vec4 bounds_max{};
        uint32_t index_count{0};
        uint32_t first_index{0};
        int32_t base_vertex{0};
        uint32_t draw_index{0};
    };

    static_assert(sizeof(gpu_cull_member) == 48, "a cull member is two vec4s and a uvec4");

    /**
     * @brief One batch, in the std430 layout of @c CullBatch: its members
     *        [first_member, first_member + member_count) and the first of
     *        its member_count indirect records, which the compaction fills
     *        with the kept members in order and zeroes past their count.
     */
    struct gpu_cull_batch
    {
        uint32_t first_member{0};
        uint32_t member_count{0};
        uint32_t first_record{0};
        uint32_t view{0};
    };

    static_assert(sizeof(gpu_cull_batch) == 16, "a cull batch is a uvec4");

    /**
     * @brief One step of a pass's walk: a direct draw of the candidate at
     *        @ref index, or the indirect call of batch @ref index.
     */
    struct cull_segment
    {
        bool batch{false};
        uint32_t index{0};

        friend bool operator==(const cull_segment&, const cull_segment&) = default;
    };

    /**
     * @brief A pass's draws for one frame cut into batches and direct draws.
     *
     * @ref add_view takes one view's candidates in the order the pass would
     * draw them and cuts every maximal run of eligible candidates with
     * equal keys into a batch; an ineligible candidate, or a key change,
     * ends the run. The view's walk (@ref segments) lists the direct draws
     * and the batches in that same order, so a pass that issues the walk
     * draws everything the culling keeps in the order it would have drawn
     * it, and only the culled draws go missing. Each batch's records follow
     * the previous batch's, so the batches of every view of a pass share one
     * record buffer, and the members of every view one member buffer.
     */
    class cull_plan
    {
    public:
        /** @brief Empties the plan for a new frame. */
        void clear();

        /**
         * @brief Adds view @p view's @p candidates and returns the index of
         *        its walk in @ref segments.
         */
        std::size_t add_view(std::span<const cull_candidate> candidates, uint32_t view);

        /** @brief Every member, of every view, in batch order. */
        std::span<const gpu_cull_member> members() const noexcept
        {
            return m_members;
        }

        /** @brief Every batch, of every view. */
        std::span<const gpu_cull_batch> batches() const noexcept
        {
            return m_batches;
        }

        /** @brief The walk of the view @ref add_view returned @p walk for. */
        std::span<const cull_segment> segments(std::size_t walk) const noexcept
        {
            return std::span<const cull_segment>(m_segments).subspan(m_walks[walk].first, m_walks[walk].count);
        }

        /** @brief Number of indirect records every batch together needs. */
        uint32_t record_count() const noexcept
        {
            return m_record_count;
        }

        /**
         * @brief The candidate, within the candidates of its view's
         *        @ref add_view, whose state batch @p batch binds: its first
         *        member's (every member shares its key).
         */
        std::size_t batch_candidate(uint32_t batch) const noexcept
        {
            return m_batch_candidates[batch];
        }

    private:
        struct walk
        {
            std::size_t first{0};
            std::size_t count{0};
        };

        std::vector<gpu_cull_member> m_members;
        std::vector<gpu_cull_batch> m_batches;
        // Per batch, the candidate (within its view's span) whose state
        // the batch binds: its first member's.
        std::vector<std::size_t> m_batch_candidates;
        std::vector<cull_segment> m_segments;
        std::vector<walk> m_walks;
        uint32_t m_record_count{0};
    };
} // namespace rendering_engine
