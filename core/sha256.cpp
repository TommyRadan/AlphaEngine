// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/sha256.hpp>

#include <algorithm>
#include <cstring>

namespace core
{
    namespace
    {
        constexpr std::array<std::uint32_t, 64> k_rounds = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
        };

        constexpr std::uint32_t rotate_right(std::uint32_t value, int bits) noexcept
        {
            return (value >> bits) | (value << (32 - bits));
        }
    } // namespace

    sha256::sha256() noexcept
        : m_state{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}
    {
    }

    void sha256::block(const std::uint8_t* data) noexcept
    {
        std::array<std::uint32_t, 64> words{};
        for (std::size_t i = 0; i < 16; ++i)
        {
            words[i] = (static_cast<std::uint32_t>(data[4 * i]) << 24) |
                       (static_cast<std::uint32_t>(data[4 * i + 1]) << 16) |
                       (static_cast<std::uint32_t>(data[4 * i + 2]) << 8) | static_cast<std::uint32_t>(data[4 * i + 3]);
        }
        for (std::size_t i = 16; i < 64; ++i)
        {
            const std::uint32_t s0 =
                rotate_right(words[i - 15], 7) ^ rotate_right(words[i - 15], 18) ^ (words[i - 15] >> 3);
            const std::uint32_t s1 =
                rotate_right(words[i - 2], 17) ^ rotate_right(words[i - 2], 19) ^ (words[i - 2] >> 10);
            words[i] = words[i - 16] + s0 + words[i - 7] + s1;
        }
        std::uint32_t a = m_state[0];
        std::uint32_t b = m_state[1];
        std::uint32_t c = m_state[2];
        std::uint32_t d = m_state[3];
        std::uint32_t e = m_state[4];
        std::uint32_t f = m_state[5];
        std::uint32_t g = m_state[6];
        std::uint32_t h = m_state[7];
        for (std::size_t i = 0; i < 64; ++i)
        {
            const std::uint32_t s1 = rotate_right(e, 6) ^ rotate_right(e, 11) ^ rotate_right(e, 25);
            const std::uint32_t choose = (e & f) ^ (~e & g);
            const std::uint32_t first = h + s1 + choose + k_rounds[i] + words[i];
            const std::uint32_t s0 = rotate_right(a, 2) ^ rotate_right(a, 13) ^ rotate_right(a, 22);
            const std::uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t second = s0 + majority;
            h = g;
            g = f;
            f = e;
            e = d + first;
            d = c;
            c = b;
            b = a;
            a = first + second;
        }
        m_state[0] += a;
        m_state[1] += b;
        m_state[2] += c;
        m_state[3] += d;
        m_state[4] += e;
        m_state[5] += f;
        m_state[6] += g;
        m_state[7] += h;
    }

    void sha256::update(const void* data, std::size_t size) noexcept
    {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        m_length += size;
        while (size > 0)
        {
            if (m_buffered == 0 && size >= 64)
            {
                block(bytes);
                bytes += 64;
                size -= 64;
                continue;
            }
            const std::size_t take = std::min<std::size_t>(64 - m_buffered, size);
            std::memcpy(m_buffer.data() + m_buffered, bytes, take);
            m_buffered += take;
            bytes += take;
            size -= take;
            if (m_buffered == 64)
            {
                block(m_buffer.data());
                m_buffered = 0;
            }
        }
    }

    sha256_digest sha256::finish() noexcept
    {
        const std::uint64_t bits = m_length * 8;
        const std::uint8_t one = 0x80;
        const std::uint8_t zero = 0;
        update(&one, 1);
        while (m_buffered != 56)
        {
            update(&zero, 1);
        }
        std::array<std::uint8_t, 8> length{};
        for (std::size_t i = 0; i < 8; ++i)
        {
            length[i] = static_cast<std::uint8_t>(bits >> (56 - 8 * i));
        }
        update(length.data(), length.size());
        sha256_digest digest{};
        for (std::size_t i = 0; i < 8; ++i)
        {
            digest[4 * i] = static_cast<std::uint8_t>(m_state[i] >> 24);
            digest[4 * i + 1] = static_cast<std::uint8_t>(m_state[i] >> 16);
            digest[4 * i + 2] = static_cast<std::uint8_t>(m_state[i] >> 8);
            digest[4 * i + 3] = static_cast<std::uint8_t>(m_state[i]);
        }
        return digest;
    }

    sha256_digest sha256::of(std::string_view text) noexcept
    {
        sha256 hasher;
        hasher.update(text);
        return hasher.finish();
    }

    std::string sha256::to_hex(const sha256_digest& digest)
    {
        static constexpr char digits[] = "0123456789abcdef";
        std::string out(64, '0');
        for (std::size_t i = 0; i < digest.size(); ++i)
        {
            out[2 * i] = digits[digest[i] >> 4];
            out[2 * i + 1] = digits[digest[i] & 0xF];
        }
        return out;
    }
} // namespace core
