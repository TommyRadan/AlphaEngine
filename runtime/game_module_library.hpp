// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file game_module_library.hpp
 * @brief What a game module library (a shared library of game modules)
 *        tells the engine about itself: the descriptor its C entry point
 *        returns, and the build ID both sides compare.
 *
 * A module library exports one C function, @c alpha_module_entry
 * (@ref runtime::game_module_library_entry_name), that returns a
 * @ref alpha_game_module_library: the engine version and build ID the
 * library was compiled against, its name, and the function that offers its
 * game modules to a @ref runtime::game_module_registry. Game code defines
 * the entry point with @c ALPHA_GAME_MODULE_LIBRARY (alpha/module.hpp); the
 * application loads the libraries a project names, refuses one whose
 * descriptor does not match the engine, and calls the registration function
 * of the rest (app/module_libraries.hpp).
 *
 * C++ crosses the boundary, so a library must be built with the engine's
 * toolset and configuration. The build ID is what both sides compute from
 * their compiler's own macros, so a library built with another compiler,
 * standard library, configuration or engine form says so:
 * @ref ALPHA_GAME_MODULE_BUILD_ID.
 */

#pragma once

#include <cstdint>

namespace runtime
{
    struct game_module_registry;
} // namespace runtime

/// @cond ALPHA_BUILD_ID_PARTS
#define ALPHA_BUILD_ID_STRINGIFY2(x) #x
#define ALPHA_BUILD_ID_STRINGIFY(x) ALPHA_BUILD_ID_STRINGIFY2(x)

#if defined(__clang__)
#define ALPHA_BUILD_ID_COMPILER "clang-" ALPHA_BUILD_ID_STRINGIFY(__clang_major__)
#elif defined(__GNUC__)
#define ALPHA_BUILD_ID_COMPILER "gcc-" ALPHA_BUILD_ID_STRINGIFY(__GNUC__)
#elif defined(_MSC_VER)
#define ALPHA_BUILD_ID_COMPILER "msvc-" ALPHA_BUILD_ID_STRINGIFY(_MSC_VER)
#else
#define ALPHA_BUILD_ID_COMPILER "unknown-compiler"
#endif

// The standard library is told by a macro its headers define; <cstdint>
// above has brought them in.
#if defined(_LIBCPP_VERSION)
#define ALPHA_BUILD_ID_STDLIB "libc++"
#elif defined(__GLIBCXX__)
#define ALPHA_BUILD_ID_STDLIB "libstdc++"
#elif defined(_MSC_VER)
#define ALPHA_BUILD_ID_STDLIB "msvc-stl-" ALPHA_BUILD_ID_STRINGIFY(_ITERATOR_DEBUG_LEVEL)
#else
#define ALPHA_BUILD_ID_STDLIB "unknown-stdlib"
#endif

// The C runtime's heap differs between MSVC's debug and release runtimes.
#if defined(_MSC_VER) && defined(_DEBUG)
#define ALPHA_BUILD_ID_RUNTIME "debug-crt"
#else
#define ALPHA_BUILD_ID_RUNTIME "crt"
#endif

// A tools build carries members and code a build without the tools does not.
#if defined(ALPHAENGINE_TOOLS)
#define ALPHA_BUILD_ID_CONFIGURATION "tools"
#else
#define ALPHA_BUILD_ID_CONFIGURATION "no-tools"
#endif

#if defined(ALPHAENGINE_STATIC)
#define ALPHA_BUILD_ID_FORM "static"
#else
#define ALPHA_BUILD_ID_FORM "shared"
#endif

#if UINTPTR_MAX > 0xFFFFFFFFu
#define ALPHA_BUILD_ID_POINTER "64"
#else
#define ALPHA_BUILD_ID_POINTER "32"
#endif
/// @endcond

/**
 * @brief The build ID of the code being compiled: its compiler and that
 *        compiler's major version, its standard library, its C runtime, the
 *        engine configuration (with or without the tools), the engine's form
 *        (static or shared) and the size of a pointer, as text. A module
 *        library and the engine that loads it must agree on it.
 */
#define ALPHA_GAME_MODULE_BUILD_ID                                                                                     \
    ALPHA_BUILD_ID_COMPILER ";" ALPHA_BUILD_ID_STDLIB ";" ALPHA_BUILD_ID_RUNTIME ";" ALPHA_BUILD_ID_CONFIGURATION      \
                            ";" ALPHA_BUILD_ID_FORM ";" ALPHA_BUILD_ID_POINTER "-bit"

extern "C"
{
    /**
     * @brief The descriptor a game module library's entry point returns. Plain
     *        data in a fixed layout, so the engine reads the version fields of
     *        a library built against any engine before it trusts the rest.
     */
    struct alpha_game_module_library
    {
        /** @brief The layout of this descriptor, @ref runtime::game_module_library_layout. */
        std::uint32_t layout;
        /** @brief The engine version the library was compiled against. */
        std::uint32_t engine_version_major;
        /** @copydoc engine_version_major */
        std::uint32_t engine_version_minor;
        /** @copydoc engine_version_major */
        std::uint32_t engine_version_patch;
        /** @brief The library's @ref ALPHA_GAME_MODULE_BUILD_ID. */
        const char* build_id;
        /** @brief The library's name, for the log. */
        const char* name;
        /** @brief Offers the library's game modules to @p registry. */
        void (*register_modules)(runtime::game_module_registry& registry);
    };

    /** @brief The type of a game module library's entry point. */
    using alpha_game_module_library_entry = const alpha_game_module_library* (*)();
}

namespace runtime
{
    /** @brief The name of the C function a game module library exports. */
    inline constexpr const char* game_module_library_entry_name = "alpha_module_entry";

    /**
     * @brief The layout of @ref alpha_game_module_library this engine reads.
     *        A change to the descriptor's fields changes it; the fields
     *        before @c build_id keep their place in every layout.
     */
    inline constexpr std::uint32_t game_module_library_layout = 1;
} // namespace runtime
