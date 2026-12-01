// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/guid.hpp>

#include <mutex>
#include <random>

namespace core
{
    namespace
    {
        // The value of the hex digit @p c, or -1.
        int hex_value(char c) noexcept
        {
            if (c >= '0' && c <= '9')
            {
                return c - '0';
            }
            if (c >= 'a' && c <= 'f')
            {
                return c - 'a' + 10;
            }
            if (c >= 'A' && c <= 'F')
            {
                return c - 'A' + 10;
            }
            return -1;
        }
    } // namespace

    guid guid::generate()
    {
        // One engine seeded from the OS entropy source, shared under a lock:
        // std::random_device may be slow, so it seeds once rather than per guid.
        static std::mutex mutex;
        static std::mt19937_64 engine = []
        {
            std::random_device device;
            std::seed_seq seed{device(), device(), device(), device(), device(), device(), device(), device()};
            return std::mt19937_64{seed};
        }();

        const std::scoped_lock lock{mutex};
        guid result;
        while (result.is_nil())
        {
            result.high = engine();
            result.low = engine();
        }
        return result;
    }

    std::optional<guid> guid::parse(std::string_view text) noexcept
    {
        if (text.size() != 32)
        {
            return std::nullopt;
        }
        guid result;
        for (std::size_t i = 0; i < 32; ++i)
        {
            const int digit = hex_value(text[i]);
            if (digit < 0)
            {
                return std::nullopt;
            }
            uint64_t& half = i < 16 ? result.high : result.low;
            half = (half << 4) | static_cast<uint64_t>(digit);
        }
        return result;
    }

    std::string guid::to_string() const
    {
        static constexpr char digits[] = "0123456789abcdef";
        std::string text(32, '0');
        for (std::size_t i = 0; i < 16; ++i)
        {
            text[15 - i] = digits[(high >> (4 * i)) & 0xF];
            text[31 - i] = digits[(low >> (4 * i)) & 0xF];
        }
        return text;
    }
} // namespace core
