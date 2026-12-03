// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file guid.hpp
 * @brief A 128-bit globally unique identifier: the stable identity of an
 *        asset, whatever its file is called or wherever it sits.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <core/export.hpp>

namespace core
{
    /**
     * @brief 128 random bits naming one thing for good.
     *
     * A default-constructed guid is the nil value (all zero bits), which
     * names nothing (@ref is_nil). @ref generate draws a fresh one from the
     * operating system's entropy source, so two guids made anywhere collide
     * with negligible probability. Its text form is 32 lowercase hex digits
     * (@ref to_string), which @ref parse reads back; that is how files store
     * it.
     */
    struct ALPHA_API guid
    {
        uint64_t high{0};
        uint64_t low{0};

        /** @brief A new random guid; never the nil value. Thread-safe. */
        static guid generate();

        /**
         * @brief The guid @p text spells as 32 hex digits (either case), or
         *        @c std::nullopt for anything else.
         */
        static std::optional<guid> parse(std::string_view text) noexcept;

        /** @brief The 32 lowercase hex digits @ref parse reads, high bits first. */
        std::string to_string() const;

        /** @brief True for the nil value, which names nothing. */
        constexpr bool is_nil() const noexcept
        {
            return high == 0 && low == 0;
        }

        friend constexpr bool operator==(const guid&, const guid&) noexcept = default;
        friend constexpr std::strong_ordering operator<=>(const guid&, const guid&) noexcept = default;
    };
} // namespace core

namespace std
{
    /** @brief Hashes a @ref core::guid by mixing its two halves, so it keys unordered containers. */
    template<>
    struct hash<core::guid>
    {
        std::size_t operator()(const core::guid& id) const noexcept
        {
            return static_cast<std::size_t>(id.high ^ (id.low * 0x9e3779b97f4a7c15ULL));
        }
    };
} // namespace std
