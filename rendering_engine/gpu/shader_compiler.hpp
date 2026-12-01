// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shader_compiler.hpp
 * @brief Shader compilation to SPIR-V: GLSL through glslang, HLSL through DXC.
 *
 * The engine ships SPIR-V byte blobs, which the Vulkan backend turns into
 * shader modules. A library shader's language follows its extension
 * (@ref shader_language_of): @c .hlsl and @c .hlsli are HLSL, compiled by
 * DXC (loaded at run time, see @c shader_compiler_dxc.hpp) from the entry
 * point its stage names (@ref default_entry_point), and anything else is
 * GLSL with Vulkan-style @c layout(set, binding) annotations, compiled by
 * glslang.
 *
 * Sources may @c #include other shaders by their @ref shader_library
 * path (@c #include "include/fog.glsl"); both compilers are handed an
 * include handler that resolves them from the library (glslang with
 * @c GL_GOOGLE_include_directive enabled on the shader's behalf). Preprocessor
 * definitions for variants are injected through
 * @ref shader_compile_options::defines.
 *
 * Compiled blobs are cached on disk keyed by a digest of the source,
 * every file it (transitively) includes, the defines, the stage, the entry
 * point and the compiler with its version, so a launch that compiles what
 * a previous launch compiled reads the SPIR-V back instead of running the
 * compiler. The cache
 * lives in the directory @ref set_default_shader_cache_directory names (the
 * engine passes the @c shader_cache directory of its per-user preference
 * directory) unless @c ALPHAENGINE_SHADER_CACHE names another directory or is
 * @c 0 / @c off / @c false, which disables it; @ref set_shader_cache_directory
 * overrides both. The Vulkan backend keeps its @c VkPipelineCache blob
 * in @ref shader_cache_directory as well, so the same switch covers it.
 *
 * The compiler is initialised lazily on first use and torn down at
 * process exit; callers may invoke it from any thread-confined context
 * the engine already runs on (today: the main thread).
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu
{
    /** @brief Preprocessor definitions, each a (name, value) pair; an empty value defines a flag. */
    using shader_defines = std::vector<std::pair<std::string, std::string>>;

    /** @brief The language a shader source is written in. */
    enum class shader_language
    {
        glsl,
        hlsl,
    };

    /** @brief The language of the library shader at @p path: HLSL for @c .hlsl and @c .hlsli, GLSL otherwise. */
    shader_language shader_language_of(std::string_view path);

    /**
     * @brief The entry point an HLSL shader's @p stage starts at: @c vs_main,
     *        @c ps_main, @c gs_main, @c hs_main, @c ds_main or @c cs_main.
     */
    std::string_view default_entry_point(shader_stage stage);

    /** @brief Options for @ref compile_glsl_to_spirv and @ref compile_hlsl_to_spirv. */
    struct shader_compile_options
    {
        /** @brief Definitions injected ahead of the source as @c #define name value. */
        shader_defines defines{};

        /**
         * @brief The HLSL entry point; empty reads as @ref default_entry_point
         *        for the stage. GLSL always starts at @c main.
         */
        std::string_view entry_point;

        /**
         * @brief Name used in diagnostics (and glslang's @c #line
         *        bookkeeping), normally the shader's library path.
         *        Empty reads as @c <inline>.
         */
        std::string_view name;
    };

    /**
     * @brief A shader-library path plus the definitions it is compiled
     *        with: the unit a material describes one of its stages in.
     */
    struct shader_variant
    {
        std::string path;
        shader_defines defines{};
    };

    /**
     * @brief Compile a GLSL source string to a SPIR-V binary blob.
     *
     * @param source GLSL source. Vulkan-style @c layout(set, binding)
     *        decorations are expected on every uniform / sampler /
     *        storage binding; @c #include directives resolve against
     *        @ref shader_library.
     * @param stage Pipeline stage the source belongs to.
     * @param options Definitions to inject and the diagnostic name.
     * @return SPIR-V words, ready to hand to a backend's
     *         shader-module create call.
     * @throws std::runtime_error if parse, link, or SPIR-V emission
     *         fails. The message carries the shader name, the stage and
     *         glslang's full info log; the failure is also logged via
     *         @c LOG_ERR.
     */
    std::vector<uint32_t>
    compile_glsl_to_spirv(std::string_view source, shader_stage stage, const shader_compile_options& options);

    /** @brief @ref compile_glsl_to_spirv with default options. */
    std::vector<uint32_t> compile_glsl_to_spirv(std::string_view source, shader_stage stage);

    /**
     * @brief Compile an HLSL source string to a SPIR-V binary blob with DXC.
     *
     * @param source HLSL source (shader model 6, HLSL 2021). Resources carry
     *        their Vulkan binding with @c [[vk::binding(binding, group)]];
     *        @c #include directives resolve against @ref shader_library.
     * @param stage Pipeline stage the source is compiled for, which picks
     *        the target profile and, unless the options name one, the
     *        entry point.
     * @param options Definitions to inject, the entry point and the
     *        diagnostic name.
     * @return SPIR-V words, ready to hand to a backend's shader-module
     *         create call.
     * @throws std::runtime_error if the compile fails, or the DXC library
     *         cannot be loaded. The message carries the shader name, the
     *         stage and DXC's diagnostics; the failure is also logged via
     *         @c LOG_ERR.
     */
    std::vector<uint32_t>
    compile_hlsl_to_spirv(std::string_view source, shader_stage stage, const shader_compile_options& options);

    /**
     * @brief Compile the library shader at @p path, which doubles as the
     *        diagnostic name, in the language its extension names
     *        (@ref shader_language_of), from the stage's
     *        @ref default_entry_point when it is HLSL; or, without runtime
     *        compilation (@ref set_runtime_shader_compilation), the variant
     *        the build compiled.
     *
     * With @c ALPHAENGINE_SHADER_VARIANTS_OUT naming a file, every variant
     * asked for is appended to it as a line of JSON (@c path, @c stage,
     * @c defines), the record @c scripts/record_shader_variants.py turns
     * into @c shaders/variants.json.
     * @throws std::runtime_error if the path is unknown, the compile fails, or,
     *         without runtime compilation, the build did not compile the
     *         variant.
     */
    std::vector<uint32_t>
    compile_library_shader(std::string_view path, shader_stage stage, const shader_defines& defines = {});

    /** @brief @ref compile_library_shader for a @ref shader_variant. */
    std::vector<uint32_t> compile_library_shader(const shader_variant& variant, shader_stage stage);

    /**
     * @brief Whether a library shader compiles at run time; otherwise it
     *        comes from the variants the build compiled
     *        (@c precompiled_shaders.hpp), and one the build did not
     *        compile fails.
     *
     * On by default in a tools build (Debug, Development), whose hot reload
     * recompiles edited shaders, and off otherwise, so a Release
     * executable never loads the shader compiler. The unit tests and the
     * build-time compiler turn it on.
     */
    void set_runtime_shader_compilation(bool enabled);

    /** @brief See @ref set_runtime_shader_compilation. */
    bool runtime_shader_compilation();

    /** @brief The name a variant record gives @p stage: "vertex", "fragment", "compute", ... */
    std::string_view shader_stage_name(shader_stage stage);

    /** @brief The stage @ref shader_stage_name gives @p name, or nothing when it names none. */
    std::optional<shader_stage> shader_stage_from_name(std::string_view name);

    /**
     * @brief The key a variant of the library shader @p path is precompiled
     *        under: a digest of the path, the stage, the definitions and the
     *        text of the source and of every file it (transitively)
     *        includes, so an edited shader or header never matches a stale
     *        build.
     */
    uint64_t precompiled_shader_key(std::string_view path, shader_stage stage, const shader_defines& defines);

    /**
     * @brief The library files a compile of @p path reads: @p path itself,
     *        then every file it (transitively) @c #includes, each once.
     *
     * Found by the same textual scan the cache key uses, so it may list a
     * file an @c #if leaves out but never misses one the preprocessor
     * would pull in: a conservative answer to "does an edit of this file
     * affect that shader", which is what the debug hot reload asks.
     */
    std::vector<std::string> shader_dependencies(std::string_view path);

    /**
     * @brief The directory the SPIR-V cache uses when
     *        @c ALPHAENGINE_SHADER_CACHE names none; empty (the default)
     *        leaves the cache off then. The location is resolved once, on
     *        first use, so call this before the first compile and before
     *        @ref shader_cache_directory.
     */
    void set_default_shader_cache_directory(const std::filesystem::path& directory);

    /**
     * @brief Point the SPIR-V cache at @p directory (created on demand),
     *        or disable it with an empty path. Takes precedence over the
     *        environment variable and the default location.
     */
    void set_shader_cache_directory(const std::filesystem::path& directory);

    /**
     * @brief The SPIR-V cache directory in effect, resolved on first use;
     *        empty when the cache is disabled.
     */
    const std::filesystem::path& shader_cache_directory();

    /** @brief Cache traffic since process start. */
    struct shader_cache_stats
    {
        /** @brief Compiles served from a cached blob. */
        uint32_t hits{0};
        /** @brief Compiles that ran a compiler (including every compile while the cache is disabled). */
        uint32_t misses{0};
    };

    shader_cache_stats shader_cache_statistics();
} // namespace rendering_engine::gpu
