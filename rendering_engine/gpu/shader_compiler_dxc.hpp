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

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_dxil_reflection.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::detail
{
    /** @brief What one DXC compile hands back. */
    struct dxc_output
    {
        /** @brief The SPIR-V words or the DXIL container; empty when the compile failed. */
        std::vector<uint32_t> code;
        /** @brief DXC's diagnostics: the errors of a failed compile, or the warnings of one that succeeded. */
        std::string diagnostics;
    };

    /**
     * @brief Compiles HLSL to @p target with DXC.
     *
     * @c #include directives resolve against @ref shader_library by
     * library path. @p name is the source's name in diagnostics and the
     * base an include is first looked up next to. A DXIL compile
     * preprocesses the source first and compiles it as
     * @ref rewrite_for_dxil leaves it.
     *
     * @throws std::runtime_error when the DXC library cannot be loaded.
     */
    dxc_output compile_with_dxc(std::string_view source,
                                shader_stage stage,
                                const shader_defines& defines,
                                const std::string& name,
                                const std::string& entry_point,
                                shader_target target = shader_target::spirv);

#if defined(_WIN32)
    /**
     * @brief DXC's reflection of the DXIL container @p container into
     *        @p out: what the Direct3D 12 backend reads a module's resources
     *        and inputs from (@c shader_dxil_reflection.hpp). A tools build
     *        reflects a module compiled at run time with it, and
     *        @c alpha_shaderc each precompiled one.
     * @return false when DXC cannot reflect it.
     * @throws std::runtime_error when the DXC library cannot be loaded.
     */
    bool reflect_dxil(std::span<const uint32_t> container, dxil_reflection& out);
#endif

    /**
     * @brief DXC's version and commit and the arguments every compile passes, e.g.
     *        @c "dxc 1.8 (2505 commits, abc123) -spirv ...": part of the disk cache's key, so
     *        a different compiler, or the same one driven differently, never reads another's
     *        blobs.
     * @throws std::runtime_error when the DXC library cannot be loaded.
     */
    const std::string& dxc_version();
} // namespace rendering_engine::gpu::detail
