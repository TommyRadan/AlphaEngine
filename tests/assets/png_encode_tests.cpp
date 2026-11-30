// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <assets/png_encode.hpp>

namespace
{
    std::uint32_t read_u32_be(const std::vector<std::uint8_t>& bytes, std::size_t offset)
    {
        return (static_cast<std::uint32_t>(bytes.at(offset)) << 24) |
               (static_cast<std::uint32_t>(bytes.at(offset + 1)) << 16) |
               (static_cast<std::uint32_t>(bytes.at(offset + 2)) << 8) |
               static_cast<std::uint32_t>(bytes.at(offset + 3));
    }

    // A bitwise CRC-32 (ISO 3309), independent of the encoder's table-driven one.
    std::uint32_t crc32(const std::uint8_t* data, std::size_t size)
    {
        std::uint32_t crc = 0xFFFFFFFFu;
        for (std::size_t i = 0; i < size; ++i)
        {
            crc ^= data[i];
            for (int bit = 0; bit < 8; ++bit)
            {
                crc = (crc & 1u) != 0 ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
            }
        }
        return ~crc;
    }

    std::uint32_t adler32(const std::vector<std::uint8_t>& data)
    {
        std::uint32_t a = 1;
        std::uint32_t b = 0;
        for (const std::uint8_t byte : data)
        {
            a = (a + byte) % 65521u;
            b = (b + a) % 65521u;
        }
        return (b << 16) | a;
    }

    struct chunk
    {
        std::string type;
        std::vector<std::uint8_t> data;
        std::uint32_t crc{0};
        std::uint32_t computed_crc{0};
    };

    // Splits a PNG file after its signature into its chunks.
    std::vector<chunk> read_chunks(const std::vector<std::uint8_t>& png)
    {
        std::vector<chunk> chunks;
        std::size_t offset = 8;
        while (offset + 12 <= png.size())
        {
            const std::uint32_t length = read_u32_be(png, offset);
            REQUIRE(offset + 12 + length <= png.size());
            chunk c;
            c.type.assign(png.begin() + static_cast<std::ptrdiff_t>(offset + 4),
                          png.begin() + static_cast<std::ptrdiff_t>(offset + 8));
            c.data.assign(png.begin() + static_cast<std::ptrdiff_t>(offset + 8),
                          png.begin() + static_cast<std::ptrdiff_t>(offset + 8 + length));
            c.crc = read_u32_be(png, offset + 8 + length);
            c.computed_crc = crc32(png.data() + offset + 4, 4 + length);
            chunks.push_back(std::move(c));
            offset += 12 + length;
        }
        CHECK(offset == png.size());
        return chunks;
    }

    // Reads a zlib stream of stored deflate blocks back into its raw bytes, checking the block lengths and the
    // trailing Adler-32. Returns the number of blocks through @p blocks.
    std::vector<std::uint8_t> read_stored_zlib(const std::vector<std::uint8_t>& zlib, int& blocks)
    {
        REQUIRE(zlib.size() >= 2 + 5 + 4);
        CHECK(zlib[0] == 0x78);
        CHECK(((static_cast<unsigned>(zlib[0]) << 8) | zlib[1]) % 31u == 0);
        std::vector<std::uint8_t> raw;
        std::size_t offset = 2;
        blocks = 0;
        bool last = false;
        while (!last)
        {
            REQUIRE(offset + 5 <= zlib.size());
            last = (zlib[offset] & 1u) != 0;
            CHECK((zlib[offset] & 0x06u) == 0); // BTYPE 00: stored
            const std::uint16_t length = static_cast<std::uint16_t>(zlib[offset + 1] | (zlib[offset + 2] << 8));
            const std::uint16_t inverted = static_cast<std::uint16_t>(zlib[offset + 3] | (zlib[offset + 4] << 8));
            CHECK(static_cast<std::uint16_t>(~length) == inverted);
            REQUIRE(offset + 5 + length <= zlib.size());
            raw.insert(raw.end(),
                       zlib.begin() + static_cast<std::ptrdiff_t>(offset + 5),
                       zlib.begin() + static_cast<std::ptrdiff_t>(offset + 5 + length));
            offset += 5 + length;
            ++blocks;
        }
        REQUIRE(offset + 4 == zlib.size());
        CHECK(read_u32_be(zlib, offset) == adler32(raw));
        return raw;
    }

    std::vector<std::uint8_t> make_pixels(std::uint32_t width, std::uint32_t height)
    {
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4u);
        for (std::size_t i = 0; i < pixels.size(); ++i)
        {
            pixels[i] = static_cast<std::uint8_t>((i * 37u + 11u) & 0xFFu);
        }
        return pixels;
    }

    // The scanlines a PNG of @p pixels holds: each row behind a filter-type byte of 0.
    std::vector<std::uint8_t> expected_scanlines(const std::vector<std::uint8_t>& pixels, std::uint32_t width)
    {
        const std::size_t row_bytes = static_cast<std::size_t>(width) * 4u;
        std::vector<std::uint8_t> raw;
        for (std::size_t row = 0; row * row_bytes < pixels.size(); ++row)
        {
            raw.push_back(0);
            raw.insert(raw.end(),
                       pixels.begin() + static_cast<std::ptrdiff_t>(row * row_bytes),
                       pixels.begin() + static_cast<std::ptrdiff_t>((row + 1) * row_bytes));
        }
        return raw;
    }
} // namespace

TEST_CASE("png_encode: an empty or missing image encodes to nothing")
{
    const std::vector<std::uint8_t> pixels = make_pixels(2, 2);
    CHECK(assets::encode_png_rgba8(nullptr, 2, 2).empty());
    CHECK(assets::encode_png_rgba8(pixels.data(), 0, 2).empty());
    CHECK(assets::encode_png_rgba8(pixels.data(), 2, 0).empty());
}

TEST_CASE("png_encode: the file is a signature, an RGBA8 header for the size, the pixel data and an end chunk")
{
    const std::vector<std::uint8_t> pixels = make_pixels(2, 3);
    const std::vector<std::uint8_t> png = assets::encode_png_rgba8(pixels.data(), 2, 3);

    const std::vector<std::uint8_t> signature{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    REQUIRE(png.size() > signature.size());
    CHECK(std::vector<std::uint8_t>(png.begin(), png.begin() + 8) == signature);

    const std::vector<chunk> chunks = read_chunks(png);
    REQUIRE(chunks.size() == 3);
    CHECK(chunks[0].type == "IHDR");
    CHECK(chunks[1].type == "IDAT");
    CHECK(chunks[2].type == "IEND");
    CHECK(chunks[2].data.empty());
    for (const chunk& c : chunks)
    {
        INFO("chunk ", c.type);
        CHECK(c.crc == c.computed_crc);
    }

    const std::vector<std::uint8_t>& header = chunks[0].data;
    REQUIRE(header.size() == 13);
    CHECK(read_u32_be(header, 0) == 2);
    CHECK(read_u32_be(header, 4) == 3);
    CHECK(header[8] == 8);  // bits per channel
    CHECK(header[9] == 6);  // colour type: RGBA
    CHECK(header[10] == 0); // deflate
    CHECK(header[11] == 0); // filter method 0
    CHECK(header[12] == 0); // not interlaced
}

TEST_CASE("png_encode: the pixel data holds every row behind a filter byte, in one or more stored blocks")
{
    SUBCASE("a small image fits one block")
    {
        const std::vector<std::uint8_t> pixels = make_pixels(3, 2);
        const std::vector<chunk> chunks = read_chunks(assets::encode_png_rgba8(pixels.data(), 3, 2));
        REQUIRE(chunks.size() == 3);
        int blocks = 0;
        CHECK(read_stored_zlib(chunks[1].data, blocks) == expected_scanlines(pixels, 3));
        CHECK(blocks == 1);
    }

    SUBCASE("an image of more than 65535 raw bytes spans several blocks")
    {
        // 200 x 100 RGBA8 is 80,000 bytes of pixels plus 100 filter bytes.
        const std::vector<std::uint8_t> pixels = make_pixels(200, 100);
        const std::vector<chunk> chunks = read_chunks(assets::encode_png_rgba8(pixels.data(), 200, 100));
        REQUIRE(chunks.size() == 3);
        int blocks = 0;
        CHECK(read_stored_zlib(chunks[1].data, blocks) == expected_scanlines(pixels, 200));
        CHECK(blocks == 2);
    }
}

TEST_CASE("png_encode: identical pixels give identical files")
{
    const std::vector<std::uint8_t> pixels = make_pixels(16, 9);
    CHECK(assets::encode_png_rgba8(pixels.data(), 16, 9) == assets::encode_png_rgba8(pixels.data(), 16, 9));
}
