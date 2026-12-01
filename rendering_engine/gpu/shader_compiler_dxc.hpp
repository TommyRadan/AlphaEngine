// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shader_compiler_dxc.hpp
 * @brief The HLSL half of the shader compiler: DXC, loaded at run time.
 *
 * Internal to @c alpha_rhi; @ref compile_hlsl_to_spirv is the public entry
 * point. The DXC library (@c dxcompiler.dll, @c libdxcompiler.so or
 * @c libdxcompiler.dylib) is loaded on the first compile, from the
 * executable's directory first (where the build and the install put it,
 * see @c cmake/dxc.cmake), then from where the build found it; it is never
 * linked, so an executable that compiles nothing at run time starts
 * without it.
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::detail
{
    /** @brief What one DXC compile hands back. */
    struct dxc_output
    {
        /** @brief The SPIR-V words; empty when the compile failed. */
        std::vector<uint32_t> spirv;
        /** @brief DXC's diagnostics: the errors of a failed compile, or the warnings of one that succeeded. */
        std::string diagnostics;
    };

    /**
     * @brief Compiles HLSL to SPIR-V with DXC.
     *
     * @c #include directives resolve against @ref shader_library by
     * library path. @p name is the source's name in diagnostics and the
     * base an include is first looked up next to.
     *
     * @throws std::runtime_error when the DXC library cannot be loaded.
     */
    dxc_output compile_with_dxc(std::string_view source,
                                shader_stage stage,
                                const shader_defines& defines,
                                const std::string& name,
                                const std::string& entry_point);

    /**
     * @brief DXC's version and commit and the arguments every compile passes, e.g.
     *        @c "dxc 1.8 (2505 commits, abc123) -spirv ...": part of the disk cache's key, so
     *        a different compiler, or the same one driven differently, never reads another's
     *        blobs.
     * @throws std::runtime_error when the DXC library cannot be loaded.
     */
    const std::string& dxc_version();
} // namespace rendering_engine::gpu::detail
