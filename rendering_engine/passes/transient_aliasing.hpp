// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file transient_aliasing.hpp
 * @brief Places a frame's transient resources in shared memory heaps, so
 *        resources whose lifetimes do not overlap share memory.
 *
 * Device-free: the sizes, alignments and memory types come from the
 * device (@ref gpu::device::texture_memory), the lifetimes from the frame
 * graph, and the placement is plain arithmetic, unit-tested without a GPU.
 *
 * Each resource lives from the pass that creates it to the last pass that
 * reads it, inclusive, by pass index. Resources go into heaps by memory
 * type: a resource joins the first heap whose memory types it accepts,
 * at the lowest offset, aligned for it, where it overlaps in memory no
 * resource of that heap whose lifetime overlaps its own; the heap grows
 * to fit. Larger resources are placed first, which keeps the heaps
 * compact. The placement is deterministic: equal inputs give equal
 * plans.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace rendering_engine
{
    /// One transient resource to place.
    struct alias_request
    {
        /// Index of the pass that creates it.
        size_t first{0};
        /// Index of the last pass that uses it (at least @ref first).
        size_t last{0};
        uint64_t size{0};
        /// A power of two.
        uint64_t alignment{1};
        /// The memory types that can back it, one bit each; zero for none.
        uint32_t memory_type_bits{0};
    };

    /// Where one resource goes.
    struct alias_placement
    {
        size_t heap{0};
        uint64_t offset{0};
    };

    /// One heap of the plan.
    struct alias_heap
    {
        uint64_t size{0};
        /// The memory types every resource placed in it accepts.
        uint32_t memory_type_bits{0};
        /// The largest alignment of a resource placed in it.
        uint64_t alignment{1};
    };

    /// The placement of every request, index for index, and the heaps they share.
    struct alias_plan
    {
        std::vector<alias_heap> heaps;
        std::vector<alias_placement> placements;

        /// Bytes of every heap together.
        uint64_t total_size() const noexcept;
    };

    /// Places @p requests; see the file comment. A request with no memory type gets a heap of its own.
    alias_plan plan_aliasing(std::span<const alias_request> requests);
} // namespace rendering_engine
