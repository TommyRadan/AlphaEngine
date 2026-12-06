// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vertex_input.hpp
 * @brief The vertex input a graphics pipeline declares: the attributes of
 *        its vertex buffer layouts that its vertex stage reads.
 *
 * A pipeline's vertex buffer layouts follow a vertex format, which may
 * carry attributes its vertex stage never reads (a material that ignores
 * its format's UV). The compiler drops such an input from the stage, and
 * an attribute declared for no input is fetched for nothing, which the
 * Vulkan validation layer reports as an attribute the shader does not
 * consume. Each backend reads the locations its vertex stage takes from
 * the stage's code (@ref shader_reflection::input_locations from SPIR-V,
 * @ref dxil_input_locations from a DXIL container's input signature) and
 * declares the attributes at those locations alone (@ref select_vertex_input).
 * Every buffer keeps its slot, stride and step, so the interleaved records
 * a mesh binds are read as before. A location the stage reads that no
 * layout declares fails the pipeline, naming the location.
 *
 * Device-free: it reads the RHI's vertex buffer layouts and a list of
 * locations.
 */

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <rendering_engine/gpu/shader.hpp>

namespace rendering_engine::gpu
{
    /** @brief The vertex input a pipeline declares, and what its layouts lack. */
    struct vertex_input_selection
    {
        /**
         * @brief One layout per slot of the pipeline's, with its stride and
         *        step, holding the attributes at the locations the stage
         *        reads (none when it reads nothing from that slot).
         */
        std::vector<vertex_buffer_layout> buffers;
        /**
         * @brief Every location the stage reads that no layout declares, one
         *        per line; empty when the layouts declare all of them.
         */
        std::string problems;
    };

    /**
     * @brief The attributes of @p layouts a vertex stage that reads
     *        @p stage_locations takes.
     *
     * @param layouts The pipeline's vertex buffer layouts, by slot.
     * @param stage_locations Every location the vertex stage takes an
     *        attribute at, in any order.
     */
    vertex_input_selection select_vertex_input(std::span<const vertex_buffer_layout> layouts,
                                               std::span<const uint32_t> stage_locations);
} // namespace rendering_engine::gpu
