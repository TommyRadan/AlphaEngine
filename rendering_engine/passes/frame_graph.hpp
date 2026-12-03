// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file frame_graph.hpp
 * @brief Compiles a pass list's declarations into a frame graph: which
 *        passes run, and the transitions entering each one.
 *
 * The compilation reads only what the passes declare (@ref pass_io_builder)
 * and whether they are enabled, so it runs without a device and is
 * unit-tested. @ref pass_list compiles its passes whenever they change and
 * runs what the result keeps.
 *
 * @par Culling
 * A pass runs when it is enabled and its work reaches the frame's output.
 * The roots are the passes that write an imported resource (the swapchain),
 * that declare side effects (@ref pass_io_builder::side_effects), or that
 * declare nothing at all, whose effects the graph cannot see. Walking back
 * from the end of the list, a pass is kept when it is a root or writes a
 * resource a kept pass after it reads (required or optional), up to the
 * last pass that writes the resource without reading it; a pass that
 * writes what a kept pass reads unordered (a value prepared later, a
 * history) is kept too, unless that reader is the pass itself. Every other
 * enabled pass is culled: neither prepared nor recorded.
 *
 * @par Transients
 * A texture a running pass creates (@ref pass_io_builder::create) lives
 * from that pass to the last running pass that reads that version of its
 * name, the versions ending at a pass that writes the name without
 * reading it; a pass that reads the name unordered keeps it alive for the
 * whole frame. A culled or disabled creator allocates nothing.
 *
 * @par Async compute
 * A running pass that declares @ref pass_io_builder::async_compute goes to
 * the async compute queue when no running pass before it writes what it
 * reads and it reads nothing unordered: it then depends only on earlier
 * frames, which the device orders it after. The graphics passes overlap
 * it until its join, the first running pass after it that reads, or
 * writes, what it writes or writes what it reads; the graphics work from
 * the join on waits for it. Without a join the frame's end waits for it.
 * A pass that declares async compute but fails the condition records in
 * place, on the graphics queue.
 *
 * @par Barriers
 * A use declared with a GPU state (@ref resource_use::state) is the state
 * the pass needs the resource's textures in when it starts. Every kept pass
 * enters with one barrier: what the passes before it left out of their
 * resting state returns there, except what this pass declares, which moves
 * straight into its declared state. The plan is derived with the same
 * @ref gpu::resource_state_tracker the backend records with, over one key
 * per declared resource, so it is the barrier the backend issues for the
 * declared resources when the pass's first render pass or dispatch opens.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/gpu/resource_state.hpp>
#include <rendering_engine/passes/resource_store.hpp>

namespace rendering_engine
{
    /// One pass of the list as the graph compiles it.
    struct graph_pass
    {
        std::string_view name;
        bool enabled{true};
        const pass_io_builder* declared{nullptr};
    };

    /// One declared resource's state change in a planned barrier.
    struct planned_transition
    {
        std::string resource;
        gpu::resource_state before{gpu::resource_state::undefined};
        gpu::resource_state after{gpu::resource_state::undefined};

        bool operator==(const planned_transition&) const = default;
    };

    /// A transient texture of the compiled graph and its lifetime, in pass indices.
    struct graph_transient
    {
        std::string name;
        transient_texture_desc desc{};
        size_t first{0};
        size_t last{0};

        bool operator==(const graph_transient&) const = default;
    };

    /// A pass scheduled on the async compute queue, and where the graphics work waits for it.
    struct graph_async_pass
    {
        static constexpr size_t no_join = static_cast<size_t>(-1);

        size_t pass{0};
        /// The first running pass that waits for it, or @ref no_join.
        size_t join{no_join};

        bool operator==(const graph_async_pass&) const = default;
    };

    /// What @ref compile_frame_graph decided, index for index with its input.
    struct ALPHA_API compiled_graph
    {
        /// The transients the passes that run create, in the order they are created.
        std::vector<graph_transient> transients;
        /// The passes scheduled on the async compute queue, in list order.
        std::vector<graph_async_pass> async_passes;
        /// Whether each pass runs: enabled and not culled.
        std::vector<bool> runs;
        /// Whether each pass was culled: enabled, but nothing kept reads what it writes.
        std::vector<bool> culled;
        /// The transitions of the declared resources entering each pass; empty for a pass that does not run.
        std::vector<std::vector<planned_transition>> barriers;
        /// The transitions returning the declared resources to rest at the end of the frame.
        std::vector<planned_transition> final_barrier;

        /// Number of culled passes.
        size_t culled_count() const noexcept;
    };

    /**
     * @brief Compiles @p passes, in list order, with @p imported naming
     *        the resources valid at frame start that the frame outputs
     *        into. See the file comment for the rules.
     */
    ALPHA_API compiled_graph compile_frame_graph(std::span<const graph_pass> passes,
                                                 std::span<const std::string> imported);

    /// Where an allocated transient lives, for @ref format_frame_graph.
    struct transient_placement
    {
        std::string_view name;
        uint32_t width{0};
        uint32_t height{0};
        size_t heap{0};
        uint64_t offset{0};
        uint64_t size{0};
    };

    /**
     * @brief A readable dump of @p graph: every pass of @p pass_names (index
     *        for index with the graph) with whether it runs, is culled or
     *        is disabled and the transitions it enters with, the transitions
     *        that end the frame, then every transient with its lifetime and,
     *        when @p placements names it, its extent and place in a heap.
     */
    ALPHA_API std::string format_frame_graph(const compiled_graph& graph,
                                             std::span<const std::string> pass_names,
                                             std::span<const transient_placement> placements = {});
} // namespace rendering_engine
