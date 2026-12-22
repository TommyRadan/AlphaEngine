// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shader_compiler.hpp
 * @brief Shader compilation: HLSL through DXC, to SPIR-V or DXIL.
 *
 * A compile produces the code a backend makes its shader modules from
 * (@ref shader_target): SPIR-V for the Vulkan backend, a DXIL container
 * for the Direct3D 12 one, which a DXIL compile gets the shader's Vulkan
 * attributes rewritten for first (@c shader_dxil_rewrite.hpp). A library shader is an HLSL file (@c .hlsl; its headers
 * are @c .hlsli), compiled by DXC (loaded at run time, see
 * @c shader_compiler_dxc.hpp) from the entry point its stage names
 * (@ref default_entry_point).
 *
 * Sources may @c #include other shaders by their @ref shader_library
 * path (@c #include "include/fog.hlsli"); the compiler is handed an
 * include handler that resolves them from the library. Preprocessor
 * definitions for variants are injected through
 * @ref shader_compile_options::defines.
 *
 * Compiled blobs are cached on disk keyed by a digest of the source,
 * every file it (transitively) includes, the defines, the stage, the entry
 * point and the compiler with its version and arguments, so a launch that compiles what
 * a previous launch compiled reads the SPIR-V back instead of running the
 * compiler. The cache
 * lives in the directory @ref set_default_shader_cache_directory names (the
 * engine passes the @c shader_cache directory of its per-user preference
 * directory) unless @c ALPHAENGINE_SHADER_CACHE names another directory or is
 * @c 0 / @c off / @c false, which disables it; @ref set_shader_cache_directory
 * overrides both. The Vulkan backend keeps its @c VkPipelineCache blob
 * in @ref shader_cache_directory as well, so the same switch covers it.
 *
 * Past that per-machine cache a compile asks the @ref shader_binary_store
 * the engine installs (@ref set_shader_binary_store: a tools build's
 * derived data cache, its local store and then the layer it shares with
 * other machines, runtime/engine.hpp) before it runs the compiler, under a
 * SHA-256 of the same inputs and the target (@ref shader_binary_key), and a
 * compile that runs the compiler writes its binary there as well, so a team
 * compiles each variant once. The shader module never knows what is behind
 * the store: it depends on @c core alone.
 *
 * The compiler is initialised lazily on first use and torn down at
 * process exit. Compiles may run on several threads at once (a build
 * tool's, @c alpha_shaderc @c --jobs): each thread keeps a DXC compiler of
 * its own, the disk cache's state and statistics, the shader library's
 * lookups and the variant recording are guarded, and the binary store is
 * called from each. The setters (@ref set_shader_cache_directory,
 * @ref set_shader_binary_store, ...) are for before the compiles start.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu
{
    /**
     * @brief Whether the build holds the shader compiler. The web build holds none: it runs on the variants its host
     *        tools precompiled, and a compile there throws.
     */
#if defined(__EMSCRIPTEN__)
    inline constexpr bool has_shader_compiler = false;
#else
    inline constexpr bool has_shader_compiler = true;
#endif

    /** @brief Preprocessor definitions, each a (name, value) pair; an empty value defines a flag. */
    using shader_defines = std::vector<std::pair<std::string, std::string>>;

    /** @brief The lowercase name of @p target (`spirv`, `dxil`, `none`). */
    ALPHA_API std::string_view shader_target_name(shader_target target);

    /**
     * @brief The entry point an HLSL shader's @p stage starts at: @c vs_main,
     *        @c ps_main, @c gs_main, @c hs_main, @c ds_main or @c cs_main.
     */
    ALPHA_API std::string_view default_entry_point(shader_stage stage);

    /** @brief Options for @ref compile_hlsl_to_spirv. */
    struct shader_compile_options
    {
        /** @brief Definitions injected ahead of the source as @c #define name value. */
        shader_defines defines{};

        /** @brief The entry point; empty reads as @ref default_entry_point for the stage. */
        std::string_view entry_point;

        /**
         * @brief Name used in diagnostics, normally the shader's library
         *        path. Empty reads as @c <inline>.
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
    ALPHA_API std::vector<uint32_t>
    compile_hlsl_to_spirv(std::string_view source, shader_stage stage, const shader_compile_options& options);

    /** @brief @ref compile_hlsl_to_spirv for @p target: SPIR-V, or a DXIL container in whole words. */
    ALPHA_API std::vector<uint32_t> compile_hlsl(std::string_view source,
                                                 shader_stage stage,
                                                 const shader_compile_options& options,
                                                 shader_target target);

    /**
     * @brief Compile the HLSL library shader at @p path, which doubles as
     *        the diagnostic name, from the stage's @ref default_entry_point;
     *        or, without runtime compilation
     *        (@ref set_runtime_shader_compilation), the variant the build
     *        compiled.
     *
     * With @c ALPHAENGINE_SHADER_VARIANTS_OUT naming a file, every variant
     * asked for is appended to it as a line of JSON (@c path, @c stage,
     * @c defines), the record @c scripts/record_shader_variants.py turns
     * into the shader variant manifests (the engine's
     * @c shaders/variants.json and a game's @c variants.json).
     * @throws std::runtime_error if the path is unknown or not an @c .hlsl
     *         file, the compile fails, or,
     *         without runtime compilation, the build did not compile the
     *         variant.
     */
    ALPHA_API std::vector<uint32_t> compile_library_shader(std::string_view path,
                                                           shader_stage stage,
                                                           const shader_defines& defines = {},
                                                           shader_target target = shader_target::spirv);

    /** @brief @ref compile_library_shader for a @ref shader_variant. */
    ALPHA_API std::vector<uint32_t> compile_library_shader(const shader_variant& variant,
                                                           shader_stage stage,
                                                           shader_target target = shader_target::spirv);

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
    ALPHA_API void set_runtime_shader_compilation(bool enabled);

    /** @brief See @ref set_runtime_shader_compilation. */
    ALPHA_API bool runtime_shader_compilation();

    /** @brief The name a variant record gives @p stage: "vertex", "fragment", "compute", ... */
    ALPHA_API std::string_view shader_stage_name(shader_stage stage);

    /** @brief The stage @ref shader_stage_name gives @p name, or nothing when it names none. */
    ALPHA_API std::optional<shader_stage> shader_stage_from_name(std::string_view name);

    /**
     * @brief The key a variant of the library shader @p path is precompiled
     *        under: a digest of the path, the stage, the definitions and the
     *        text of the source and of every file it (transitively)
     *        includes, so an edited shader or header never matches a stale
     *        build; and, for DXIL and WGSL, the target.
     */
    ALPHA_API uint64_t precompiled_shader_key(std::string_view path,
                                              shader_stage stage,
                                              const shader_defines& defines,
                                              shader_target target = shader_target::spirv);

    /**
     * @brief The library files a compile of @p path reads: @p path itself,
     *        then every file it (transitively) @c #includes, each once.
     *
     * Found by the same textual scan the cache key uses, so it may list a
     * file an @c #if leaves out but never misses one the preprocessor
     * would pull in: a conservative answer to "does an edit of this file
     * affect that shader", which is what the debug hot reload asks. Never
     * throws: when a file's source cannot be read (a generated source whose
     * generator fails, such as a broken material graph), the answer is
     * @p path alone, and the compile of @p path reports why.
     */
    ALPHA_API std::vector<std::string> shader_dependencies(std::string_view path);

    /**
     * @brief The library directories an @c #include is looked up under
     *        after the including file's directory and the library's root:
     *        the roots of vendored shader trees whose headers include one
     *        another by paths from their own root (FidelityFX SDK 1.1.4's,
     *        @c "spd/ffx_spd.h" from @c frameinterpolation/). DXC is handed
     *        each as an include directory.
     */
    inline constexpr std::array<std::string_view, 1> shader_include_roots{"vendor/fsr3"};

    /**
     * @brief The library path @c #include "<name>" in the library file
     *        @p includer reads, looked up as DXC looks it up: @p name next to
     *        @p includer, then from the library's root, then under each of
     *        @ref shader_include_roots; empty when the library holds none of
     *        them.
     */
    ALPHA_API std::string resolve_shader_include(std::string_view includer, std::string_view name);

    /**
     * @brief The directory the SPIR-V cache uses when
     *        @c ALPHAENGINE_SHADER_CACHE names none; empty (the default)
     *        leaves the cache off then. The location is resolved once, on
     *        first use, so call this before the first compile and before
     *        @ref shader_cache_directory.
     */
    ALPHA_API void set_default_shader_cache_directory(const std::filesystem::path& directory);

    /**
     * @brief Point the SPIR-V cache at @p directory (created on demand),
     *        or disable it with an empty path. Takes precedence over the
     *        environment variable and the default location.
     */
    ALPHA_API void set_shader_cache_directory(const std::filesystem::path& directory);

    /**
     * @brief The SPIR-V cache directory in effect, resolved on first use;
     *        empty when the cache is disabled.
     */
    ALPHA_API const std::filesystem::path& shader_cache_directory();

    /** @brief Cache traffic since process start. */
    struct shader_cache_stats
    {
        /** @brief Compiles served from a cached blob, the disk cache's or the binary store's. */
        uint32_t hits{0};
        /** @brief Compiles that ran a compiler (including every compile while the cache is disabled). */
        uint32_t misses{0};
        /** @brief Of the hits, those the binary store served (@ref set_shader_binary_store). */
        uint32_t store_hits{0};
        /** @brief Of the store's hits, those its shared layer served, which another machine compiled. */
        uint32_t shared_hits{0};
    };

    /**
     * @brief A store of compiled shader binaries beyond the per-machine disk
     *        cache, which the engine installs (a tools build's derived data
     *        cache, assets/derived_data_cache.hpp). Called on the thread that
     *        compiles, from several at once where several compile, so it is
     *        thread-safe; a failure to read or write is a miss, not an error.
     */
    class ALPHA_API shader_binary_store
    {
    public:
        /** @brief A binary found, and whether the store's shared layer served it. */
        struct found
        {
            std::vector<std::byte> bytes;
            bool shared{false};
        };

        virtual ~shader_binary_store() = default;

        /** @brief The binary stored under @p key, or nothing. */
        virtual std::optional<found> get(std::string_view key) = 0;

        /** @brief Stores @p bytes under @p key. */
        virtual void put(std::string_view key, std::span<const std::byte> bytes) = 0;
    };

    /**
     * @brief Installs @p store (null for none), which compiles ask after the
     *        disk cache and write to after running the compiler; it must
     *        outlive every compile until it is replaced.
     */
    ALPHA_API void set_shader_binary_store(shader_binary_store* store);

    /**
     * @brief The store @ref set_shader_binary_store installed, or null; the
     *        backends share their pipeline caches through it too
     *        (gpu/pipeline_cache_sharing.hpp).
     */
    ALPHA_API shader_binary_store* shader_binary_store_in_use() noexcept;

    /**
     * @brief The key a compile is stored under in the binary store: the
     *        hex SHA-256 of the compiler with its version and arguments,
     *        @p stage, @p configuration (the entry point and the
     *        definitions), the @p source with every library file it
     *        (transitively) includes, and @p target, as 64 lowercase hex
     *        digits, the form of a derived data cache's key.
     */
    ALPHA_API std::string shader_binary_key(std::string_view source,
                                            shader_stage stage,
                                            std::string_view configuration,
                                            shader_target target);

    ALPHA_API shader_cache_stats shader_cache_statistics();
} // namespace rendering_engine::gpu
