// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file precompiled_shaders.hpp
 * @brief The table of shader variants compiled at build time, which a
 *        build without runtime shader compilation (Release) serves every
 *        library shader from.
 *
 * The build tool @c alpha_shaderc (@c shaderc_main.cpp) compiles every
 * variant @c shaders/variants.json lists and writes them, each under its
 * @ref precompiled_shader_key, as the table a Release executable links;
 * a tools build, a test or the tool itself links an empty table and
 * compiles at run time (@ref set_runtime_shader_compilation).
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace rendering_engine::gpu::detail
{
    /** @brief One precompiled variant: its key and its code (SPIR-V words, or a DXIL container). */
    struct precompiled_shader
    {
        uint64_t key;
        const uint32_t* words;
        std::size_t word_count;
    };

    /**
     * @brief The table linked into the executable, sorted by key, and its
     *        length through @p count. Defined by the generated table or by
     *        the empty one.
     */
    const precompiled_shader* precompiled_shaders(std::size_t& count);
} // namespace rendering_engine::gpu::detail
