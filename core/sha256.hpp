// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file sha256.hpp
 * @brief SHA-256 (FIPS 180-4), for keys that must not collide even when
 *        machines share them: the derived data cache's
 *        (assets/derived_data_cache.hpp).
 *
 * The 64-bit FNV-1a of core/hash.hpp is fast and fine for one machine's
 * caches, but too short to key what a team shares. Incremental: @ref update
 * any number of times, then @ref finish once.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include <core/export.hpp>

namespace core
{
    /** @brief A SHA-256 digest. */
    using sha256_digest = std::array<std::uint8_t, 32>;

    /** @brief An incremental SHA-256 hasher. */
    class ALPHA_API sha256
    {
    public:
        sha256() noexcept;

        /** @brief Hashes @p size more bytes from @p data. */
        void update(const void* data, std::size_t size) noexcept;

        /** @brief Hashes the bytes of @p text. */
        void update(std::string_view text) noexcept
        {
            update(text.data(), text.size());
        }

        /** @brief The digest of everything hashed; the hasher is spent afterwards. */
        sha256_digest finish() noexcept;

        /** @brief The digest of @p text in one call. */
        static sha256_digest of(std::string_view text) noexcept;

        /** @brief @p digest as 64 lowercase hex digits. */
        static std::string to_hex(const sha256_digest& digest);

    private:
        void block(const std::uint8_t* data) noexcept;

        std::array<std::uint32_t, 8> m_state;
        std::array<std::uint8_t, 64> m_buffer{};
        std::size_t m_buffered{0};
        std::uint64_t m_length{0};
    };
} // namespace core
