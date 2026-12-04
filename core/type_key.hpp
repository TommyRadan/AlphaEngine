// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file type_key.hpp
 * @brief The identity of a C++ type that every binary of the process agrees on.
 *
 * With the engine in a shared library and game code in an executable or a
 * module library, the same type is compiled into more than one binary.
 * What a binary keeps per type, the address of a template's static or of
 * its @c std::type_info, then differs between them: with hidden visibility
 * each binary holds its own copy, and some standard libraries (libc++)
 * compare @c std::type_index by that address. A registry that more than
 * one binary reaches (the component type ids, the event bus's channels,
 * the reflection registry, the render passes' resource slots) keys its
 * types by a @ref core::type_key instead: a hash of the type's name, the
 * same in every binary built with the same compiler.
 *
 * A type with internal linkage (in an anonymous namespace) has a name that
 * another translation unit's type may share; its key also takes the
 * address of its name, which each translation unit holds its own copy of,
 * so two such types stay apart. Such a
 * type never crosses a binary, so its key need not agree between binaries.
 * MSVC already names each anonymous namespace apart (its decorated names),
 * and its @c std::type_index hash is one of those names.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <typeindex>
#include <typeinfo>

#include <core/export.hpp>

namespace core
{
    /** @brief A type's identity across binaries; see the file notes. Zero is no type. */
    struct type_key
    {
        std::uint64_t value{0};

        friend bool operator==(type_key a, type_key b) noexcept
        {
            return a.value == b.value;
        }
    };

    /**
     * @brief The key of @p type. Defined in the engine, so every binary
     *        computes it the same way.
     */
    ALPHA_API type_key type_key_of(std::type_index type) noexcept;

    /** @brief The key of type @c T. */
    template<typename T>
    type_key type_key_of() noexcept
    {
        return type_key_of(std::type_index{typeid(T)});
    }
} // namespace core

template<>
struct std::hash<core::type_key>
{
    std::size_t operator()(core::type_key key) const noexcept
    {
        return static_cast<std::size_t>(key.value);
    }
};
