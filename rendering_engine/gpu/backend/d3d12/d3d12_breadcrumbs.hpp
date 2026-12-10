// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_breadcrumbs.hpp
 * @brief What the Direct3D 12 backend reports of a command list's
 *        device-removal breadcrumbs: where the GPU stopped in it, and in
 *        which debug group (a pass).
 *
 * Internal to the backend. Device Removed Extended Data records, for every
 * command list the device had not retired, the operations it recorded
 * (@c D3D12_AUTO_BREADCRUMB_OP), how many of them the GPU finished, and the
 * strings of its @c BeginEvent and @c SetMarker calls at the index of their
 * operation. @c report_device_removal (d3d12_debug.hpp) copies each list into a
 * @ref breadcrumb_trail and logs what @ref describe_unfinished says of it.
 * The rules run without a device and are unit-tested on every platform.
 */

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace rendering_engine::gpu::backend::d3d12
{
    /** @brief A string a list recorded with an operation: a debug group's name or a marker. */
    struct breadcrumb_context
    {
        /** @brief The index of the operation that recorded it. */
        uint32_t operation = 0;
        std::string text;
    };

    /** @brief One command list's breadcrumbs, in plain types. */
    struct breadcrumb_trail
    {
        std::string list_name;
        std::string queue_name;
        /** @brief The operations the list recorded, in order, as @c D3D12_AUTO_BREADCRUMB_OP values. */
        std::vector<int32_t> operations;
        /** @brief How many of them the GPU finished. */
        uint32_t finished = 0;
        /** @brief The strings its debug groups and markers recorded, by operation index. */
        std::vector<breadcrumb_context> contexts;
    };

    /** @brief The name of breadcrumb operation @p op, or "operation <op>" for one this build does not know. */
    std::string breadcrumb_operation_name(int32_t op);

    /**
     * @brief The debug groups open at operation @p index of @p trail, outermost
     *        first and joined by " / ": each @c BeginEvent before it that no
     *        @c EndEvent before it closed, named by its context. Empty when none
     *        is open, and "?" stands for a group that recorded no string.
     */
    std::string breadcrumb_groups_at(const breadcrumb_trail& trail, uint32_t index);

    /** @brief Whether the GPU started @p trail's operations but did not finish them all. */
    bool breadcrumb_trail_stopped(const breadcrumb_trail& trail) noexcept;

    /**
     * @brief One line saying where the GPU stopped in @p trail: the operations
     *        it finished of all it recorded, the debug groups the next one ran
     *        in, the last finished operation and the next.
     */
    std::string describe_unfinished(const breadcrumb_trail& trail);

    /**
     * @brief One line summing up @p trails when none of them stopped part way:
     *        how many finished and how many the GPU had not started, or that
     *        none was in flight.
     */
    std::string describe_breadcrumb_summary(std::span<const breadcrumb_trail> trails);
} // namespace rendering_engine::gpu::backend::d3d12
