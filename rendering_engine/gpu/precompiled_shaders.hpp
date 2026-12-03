// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file precompiled_shaders.hpp
 * @brief The table of shader variants compiled at build time, which a
 *        build without runtime shader compilation (Release) serves every
 *        library shader from.
 *
 * The build tool @c alpha_shaderc (@c shaderc_main.cpp) compiles every
 * variant the engine's @c shaders/variants.json and the game's
 * @c variants.json list into a C++ source holding them, each under its
 * @ref precompiled_shader_key, which @c alpha_add_game() compiles into the
 * game's executable: as the executable starts, before @c main, the
 * source hands its table to the engine through
 * @ref set_precompiled_shaders, so the engine serves it whether it is
 * linked statically or as a shared library. A tools build, a test or the
 * tool itself registers none and compiles at run time
 * (@ref set_runtime_shader_compilation).
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include <core/export.hpp>

namespace rendering_engine::gpu::detail
{
    /**
     * @brief One precompiled variant: its key and its code (SPIR-V words, or
     *        a DXIL container followed by its reflection, see
     *        @c shader_dxil_reflection.hpp).
     */
    struct precompiled_shader
    {
        uint64_t key;
        const uint32_t* words;
        std::size_t word_count;
    };

    /**
     * @brief Hands the engine the game's table, sorted by key, of @p count
     *        variants, which must outlive every lookup (the generated
     *        table is static data); the generated source calls it as the
     *        executable starts. A later call replaces the table.
     */
    ALPHA_API void set_precompiled_shaders(const precompiled_shader* table, std::size_t count) noexcept;

    /** @brief The registered table and its length through @p count; none (nullptr, 0) by default. */
    const precompiled_shader* precompiled_shaders(std::size_t& count) noexcept;
} // namespace rendering_engine::gpu::detail
