// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shader_library.hpp
 * @brief The engine's HLSL sources and the game's shader assets, looked
 *        up by path.
 *
 * A shader is named by its path relative to a @c shaders/ directory,
 * forward slashes, e.g. @c "materials/standard.hlsl" or
 * @c "include/fog.hlsli". The same names are what a shader's @c #include
 * directive resolves against, so a shader includes @c "include/fog.hlsli"
 * no matter where it lives. A name resolves, in this order, to:
 *
 * 1. an **asset shader**: the file @c shaders/<path> in a mount of the
 *    process's virtual filesystem (@c core::default_vfs(), on which the
 *    engine mounts the content root), in every build type. That is how a
 *    game ships shaders of its own, or replaces a built-in one, without
 *    rebuilding the engine: its material templates name them like any
 *    other shader, and they include the engine's headers
 *    (@c include/per_frame.hlsli, @c include/per_draw.hlsli, ...) the way
 *    the built-in shaders do. Only a mount counts: a @c shaders/ directory
 *    that merely sits in the working directory is never read. The asset
 *    database gives such a file a GUID like any other asset (the
 *    @c shader importer) and the cook step copies it, so a cooked build
 *    serves it the same way;
 * 2. in tools builds, an **override**: @c <root>/<path> under the
 *    override root (the @c ALPHAENGINE_SHADER_DIR environment variable,
 *    else the source tree's @c shaders/ directory baked in at build
 *    time), which lets an engine shader be edited without a C++ rebuild;
 * 3. the **embedded** copy: every file @c shaders/CMakeLists.txt lists
 *    is embedded into the binary at build time
 *    (cmake/embed_shaders.cmake generates the registry), the fallback
 *    for every built-in shader.
 *
 * The generated @c include/bindings.hlsli, which mirrors the C++ binding
 * table, always comes from the embedded registry.
 *
 * A **generated** asset shader is one whose text the engine writes from
 * another asset, as it writes a material graph's
 * (assets/material_graph.hpp): served at its own path from the asset it is
 * generated from, its origin is @c asset, and an edit of that asset
 * reloads it as an edit of the shader would. A source that does not
 * generate makes @ref source throw, naming it and the reason;
 * @ref contains and @ref origin only look for the source, and generate
 * nothing. The engine registers the generators itself
 * (shader_library_generators.hpp).
 *
 * A file read from the VFS or the override root is kept until
 * @ref refresh drops it, which the tools-build hot reload
 * (shader_hot_reload.hpp) does for every file it sees change, so the next
 * compile picks the edit up; @ref changed_asset_paths is how it finds the
 * asset shaders that changed. Release builds have no override root.
 *
 * Main-thread only, like the rest of the renderer.
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace rendering_engine::gpu::shader_library
{
    /** @brief The VFS directory asset shaders live in, with its trailing slash. */
    inline constexpr std::string_view asset_directory = "shaders/";

    /** @brief Where @ref source finds a shader. */
    enum class shader_origin
    {
        none,          /**< No shader has the path. */
        asset,         /**< The VFS file @c shaders/<path>. */
        override_file, /**< A file under the tools-build override root. */
        embedded,      /**< The registry embedded at build time. */
    };

    /**
     * @brief The text of the shader at @p path.
     *
     * @param path Path relative to @c shaders/, forward slashes.
     * @return A view into the embedded registry (valid for the rest of
     *         the process) or into the text read from the VFS or the
     *         override root, which stays valid after @ref refresh drops it
     *         and until @ref set_override_root clears the files read.
     * @throws std::runtime_error when no asset, override or embedded
     *         shader has that path.
     */
    ALPHA_API std::string_view source(std::string_view path);

    /** @brief Whether @ref source would succeed for @p path. */
    ALPHA_API bool contains(std::string_view path);

    /** @brief Where @ref source would find @p path, by the order in the file comment. */
    ALPHA_API shader_origin origin(std::string_view path);

    /** @brief Every embedded path, sorted; assets and the override root add none. */
    ALPHA_API std::vector<std::string_view> embedded_paths();

    /**
     * @brief Set (or, with an empty path, clear) the on-disk override
     *        root for this process, and forget every file read so far.
     *        Tools builds only; a no-op in release builds.
     */
    ALPHA_API void set_override_root(const std::filesystem::path& root);

    /**
     * @brief The on-disk override root in effect, empty when overrides
     *        are off (always empty in release builds).
     */
    ALPHA_API const std::filesystem::path& override_root();

    /**
     * @brief Forget the text read for @p path from the VFS or the
     *        override root, so the next lookup resolves it again (which
     *        may now find another origin: an asset added, or removed). A
     *        no-op for a path whose text was never read. Views returned
     *        earlier stay valid: the old text is retired, not freed.
     */
    ALPHA_API void refresh(std::string_view path);

    /**
     * @brief The paths looked up so far whose asset shader changed since
     *        the previous call (or since the lookup, for the first call
     *        after it): edited (a new modification time), removed, or
     *        added where the lookup found none; for a generated shader,
     *        its source. Each is reported once per change; the caller
     *        @ref refresh es the ones it acts on.
     *
     * Polls the VFS for every path the library has been asked about, so
     * call it at a modest rate (the hot reload does, about once a second).
     */
    ALPHA_API std::vector<std::string> changed_asset_paths();

    namespace detail
    {
        /** @brief One embedded shader: its registry key and its text. */
        struct shader_registry_entry
        {
            const char* path;
            const char* source;
            std::size_t size;
        };

        /**
         * @brief The embedded registry, implemented by the generated
         *        shader_registry.cpp. @p count receives the entry count.
         */
        const shader_registry_entry* embedded_shaders(std::size_t& count);
    } // namespace detail
} // namespace rendering_engine::gpu::shader_library
