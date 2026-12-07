// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_shader_translate.hpp
 * @brief SPIR-V to the Metal Shading Language, through SPIRV-Cross, laid
 *        out by the binding model of mtl_argument_layout.hpp. Runs
 *        without a device.
 */

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <rendering_engine/gpu/backend/metal/mtl_argument_layout.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::backend::metal
{
    /// @brief An entry point in MSL.
    struct msl_shader
    {
        std::string source;
        /// The function's name in @ref source.
        std::string entry_point;
        /// A compute, object or mesh function's threadgroup size.
        std::array<uint32_t, 3> workgroup_size{1, 1, 1};
        /// An object function's payload, in bytes, which the mesh functions it launches read.
        uint32_t payload_size{0};
        /// The function reads the sizes of runtime-sized buffers at @ref buffer_size_buffer_index.
        bool needs_buffer_sizes{false};
        /// Bit @c n is set when the function takes the buffer at index @c n (below 32): its
        /// groups' argument buffers, the push constants, the offset table, the buffer sizes.
        uint32_t buffer_indices{0};
    };

    /**
     * @brief The buffer indices below 32 that the entry point @p entry_point
     *        of the MSL @p source takes as @c [[buffer(n)]] parameters, bit
     *        @c n for index @c n.
     *
     * An encoder binds only these for the function, since Metal's API
     * validation reports a binding no function of a draw reads.
     */
    uint32_t msl_entry_buffer_indices(std::string_view source, std::string_view entry_point);

    /**
     * @brief @p spirv, a module whose entry point is a @p stage shader, as
     *        MSL laid out by the binding model above.
     *
     * @p groups holds the argument layout of each bind group the pipeline
     * names, null for an index it leaves out. Returns nothing, with
     * SPIRV-Cross's reason in @p error, when the module cannot be
     * translated or reads a set the pipeline does not name.
     */
    std::optional<msl_shader> translate_to_msl(std::span<const uint32_t> spirv,
                                               shader_stage stage,
                                               std::span<const argument_layout* const> groups,
                                               std::string& error);
} // namespace rendering_engine::gpu::backend::metal
