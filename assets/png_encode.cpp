// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/png_encode.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>

namespace
{
    // CRC-32 (ISO 3309, reflected polynomial 0xEDB88320), as PNG chunks carry it.
    const std::array<std::uint32_t, 256>& crc_table()
    {
        static const std::array<std::uint32_t, 256> table = []
        {
            std::array<std::uint32_t, 256> t{};
            for (std::uint32_t n = 0; n < 256; ++n)
            {
                std::uint32_t c = n;
                for (int k = 0; k < 8; ++k)
                {
                    c = (c & 1u) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                }
                t[n] = c;
            }
            return t;
        }();
        return table;
    }

    std::uint32_t crc32(std::uint32_t crc, const std::uint8_t* data, std::size_t size)
    {
        const auto& table = crc_table();
        crc = ~crc;
        for (std::size_t i = 0; i < size; ++i)
        {
            crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
        }
        return ~crc;
    }

    void put_u32_be(std::vector<std::uint8_t>& out, std::uint32_t value)
    {
        out.push_back(static_cast<std::uint8_t>(value >> 24));
        out.push_back(static_cast<std::uint8_t>(value >> 16));
        out.push_back(static_cast<std::uint8_t>(value >> 8));
        out.push_back(static_cast<std::uint8_t>(value));
    }

    // Appends one chunk: its length, type, data and the CRC of type and data.
    void put_chunk(std::vector<std::uint8_t>& out, std::string_view type, const std::uint8_t* data, std::size_t size)
    {
        put_u32_be(out, static_cast<std::uint32_t>(size));
        const std::size_t type_offset = out.size();
        out.insert(out.end(), type.begin(), type.end());
        if (size > 0)
        {
            out.insert(out.end(), data, data + size);
        }
        put_u32_be(out, crc32(0, out.data() + type_offset, type.size() + size));
    }
} // namespace

std::vector<std::uint8_t> assets::encode_png_rgba8(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height)
{
    if (rgba == nullptr || width == 0 || height == 0)
    {
        return {};
    }

    // The raw scanlines: each row is a filter-type byte (0, none) followed by
    // the row's pixels.
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 4u;
    std::vector<std::uint8_t> raw;
    raw.reserve((row_bytes + 1u) * height);
    for (std::uint32_t y = 0; y < height; ++y)
    {
        raw.push_back(0);
        const std::uint8_t* row = rgba + static_cast<std::size_t>(y) * row_bytes;
        raw.insert(raw.end(), row, row + row_bytes);
    }

    // A zlib stream of stored (uncompressed) deflate blocks of at most 65535
    // bytes each, followed by the Adler-32 of the raw data.
    std::vector<std::uint8_t> zlib;
    zlib.reserve(raw.size() + raw.size() / 65535u * 5u + 16u);
    zlib.push_back(0x78); // deflate, 32 KiB window
    zlib.push_back(0x01); // no preset dictionary; (0x78 << 8 | 0x01) is a multiple of 31
    std::uint32_t adler_a = 1;
    std::uint32_t adler_b = 0;
    std::size_t offset = 0;
    do
    {
        const std::size_t block = std::min<std::size_t>(raw.size() - offset, 65535u);
        const bool last = offset + block == raw.size();
        zlib.push_back(last ? 1 : 0);
        zlib.push_back(static_cast<std::uint8_t>(block));
        zlib.push_back(static_cast<std::uint8_t>(block >> 8));
        zlib.push_back(static_cast<std::uint8_t>(~block));
        zlib.push_back(static_cast<std::uint8_t>(~block >> 8));
        zlib.insert(zlib.end(),
                    raw.begin() + static_cast<std::ptrdiff_t>(offset),
                    raw.begin() + static_cast<std::ptrdiff_t>(offset + block));
        for (std::size_t i = offset; i < offset + block; ++i)
        {
            adler_a = (adler_a + raw[i]) % 65521u;
            adler_b = (adler_b + adler_a) % 65521u;
        }
        offset += block;
    } while (offset < raw.size());
    put_u32_be(zlib, (adler_b << 16) | adler_a);

    std::vector<std::uint8_t> png;
    png.reserve(zlib.size() + 64u);
    constexpr std::array<std::uint8_t, 8> signature{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    png.insert(png.end(), signature.begin(), signature.end());

    std::array<std::uint8_t, 13> header{};
    header[0] = static_cast<std::uint8_t>(width >> 24);
    header[1] = static_cast<std::uint8_t>(width >> 16);
    header[2] = static_cast<std::uint8_t>(width >> 8);
    header[3] = static_cast<std::uint8_t>(width);
    header[4] = static_cast<std::uint8_t>(height >> 24);
    header[5] = static_cast<std::uint8_t>(height >> 16);
    header[6] = static_cast<std::uint8_t>(height >> 8);
    header[7] = static_cast<std::uint8_t>(height);
    header[8] = 8;  // bits per channel
    header[9] = 6;  // colour type: RGBA
    header[10] = 0; // compression: deflate
    header[11] = 0; // filter method 0
    header[12] = 0; // no interlace
    put_chunk(png, "IHDR", header.data(), header.size());
    put_chunk(png, "IDAT", zlib.data(), zlib.size());
    put_chunk(png, "IEND", nullptr, 0);
    return png;
}
