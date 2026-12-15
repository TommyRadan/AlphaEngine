// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file wireframe_edges.hpp
 * @brief The edges of indexed triangles as a line list, for a wireframe draw
 *        on a device that rasterizes no polygon as lines (WebGPU).
 *
 * A device without @c gpu::device_features::fill_mode_non_solid draws a
 * wireframe as a line list (@ref draws_wireframe_as_lines) over the edges of
 * the triangles the draw would have filled: each triangle (a, b, c) becomes
 * the lines (a, b), (b, c) and (c, a), an edge two triangles share drawn
 * twice, over the same pixels. A line has no face to cull, so the edges of
 * faces turned away show as well, where a line polygon mode drops them with
 * their faces. @ref wireframe_edges writes a run of a mesh's triangles'
 * edges into a buffer of its own on the GPU
 * (@c shaders/passes/wireframe_edges.hlsl), the first frame a draw asks for
 * it, and hands them out from the next frame on, while draws ask for them.
 * A draw without edges (instanced, not indexed, its run still being
 * written or past the device's limits) keeps its triangles and draws the
 * material's triangle pipeline, which such a device fills.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/gpu/handle.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct device_features;
        struct device_limits;
        struct command_encoder;
    } // namespace gpu

    struct mesh_asset;

    /** @brief Whether a device draws a wireframe as line lists over its edges. */
    ALPHA_API bool draws_wireframe_as_lines(const gpu::device_features& features) noexcept;

    /**
     * @brief Writes into @p edges the line list of @p triangles' edges: each
     *        whole triangle's three, in its winding. The CPU twin of
     *        @c shaders/passes/wireframe_edges.hlsl.
     */
    ALPHA_API void triangle_edges(std::span<const uint32_t> triangles, std::vector<uint32_t>& edges);

    /** @brief One wireframe edge dispatch's parameters, as @c Params (wireframe_edges.hlsl) reads them. */
    struct gpu_wireframe_edge_params
    {
        // The run's first index within the bound range of the index buffer,
        // and its whole triangles.
        uint32_t first_index{0};
        uint32_t triangle_count{0};
        uint32_t padding0{0};
        uint32_t padding1{0};
    };
    static_assert(sizeof(gpu_wireframe_edge_params) == 16, "the parameters are one uvec4");

    /** @brief How the edge kernel writes one run, within a device's limits (@ref plan_wireframe_edges). */
    struct wireframe_edge_plan
    {
        // Whether the run fits the device: its workgroups, the index range
        // it binds and the edge buffer within their limits.
        bool fits{false};
        // The byte range of the index buffer the dispatch binds, from an
        // offset at the device's storage alignment.
        std::size_t index_offset{0};
        std::size_t index_size{0};
        // The dispatch's parameters, its first index counted from that offset.
        gpu_wireframe_edge_params params{};
        // Workgroups of the dispatch, and the edge buffer's bytes.
        uint32_t workgroups{0};
        std::size_t edge_size{0};
    };

    /** @brief Invocations per workgroup of the edge kernel (numthreads in wireframe_edges.hlsl). */
    inline constexpr uint32_t wireframe_edge_workgroup_size = 64;

    /**
     * @brief How the edge kernel writes the edges of @p index_count indices
     *        from @p first_index on a device of @p limits; a limit of 0
     *        reads as none.
     */
    ALPHA_API wireframe_edge_plan plan_wireframe_edges(uint32_t first_index,
                                                       uint32_t index_count,
                                                       const gpu::device_limits& limits) noexcept;

    /** @brief The line lists of the triangle runs the frame's wireframe draws ask for. */
    class ALPHA_API wireframe_edges
    {
    public:
        /** @brief A run of triangles' edges, as a draw reads them: from index 0 of @ref buffer. */
        struct edges
        {
            gpu::buffer buffer{};
            uint32_t index_count{0};
        };

        /** @brief Frames a run's edges are kept after the last draw that asked for them. */
        static constexpr uint64_t idle_frames = 120;

        wireframe_edges() = default;
        wireframe_edges(const wireframe_edges&) = delete;
        wireframe_edges& operator=(const wireframe_edges&) = delete;
        ~wireframe_edges() = default;

        /**
         * @brief The edges of @p index_count indices of @p indices from
         *        @p first_index, which @p geometry draws: none the first
         *        frame a run is asked for, which the next @ref record writes,
         *        and none for a run past the device's limits, or where the
         *        device runs no compute or the kernel could not be built.
         *        A run is @p geometry's while it lives, so a range of a
         *        shared buffer another mesh takes after it is a new run.
         */
        edges prepare(gpu::device& device,
                      const std::shared_ptr<const mesh_asset>& geometry,
                      gpu::buffer indices,
                      uint32_t first_index,
                      uint32_t index_count);

        /**
         * @brief Records the dispatches of the runs not yet written into
         *        @p encoder, ahead of any draw; a run whose dispatch could
         *        not be set up stays unwritten and is tried again.
         */
        void record(gpu::device& device, gpu::command_encoder& encoder);

        /** @brief Frees the runs whose mesh went or no draw asked for in @ref idle_frames frames; once a frame. */
        void end_frame(gpu::device& device);

        /** @brief Destroys every buffer, group and pipeline. */
        void quit(gpu::device& device);

        /** @brief Runs kept, written or not. */
        std::size_t size() const noexcept
        {
            return m_runs.size();
        }

    private:
        struct run_key
        {
            const mesh_asset* geometry{nullptr};
            uint32_t first_index{0};
            uint32_t index_count{0};

            friend bool operator==(const run_key&, const run_key&) = default;
        };

        struct run_key_hash
        {
            std::size_t operator()(const run_key& key) const noexcept;
        };

        struct run
        {
            std::weak_ptr<const mesh_asset> owner;
            gpu::buffer indices{};
            wireframe_edge_plan plan{};
            gpu::buffer edges{};
            uint64_t last_used{0};
            bool written{false};
        };

        bool ensure_pipeline(gpu::device& device);

        std::unordered_map<run_key, run, run_key_hash> m_runs;
        // Runs past the device's limits, each warned about once.
        std::vector<run_key> m_oversized;
        uint64_t m_frame{0};
        bool m_pipeline_tried{false};
        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};
    };
} // namespace rendering_engine
