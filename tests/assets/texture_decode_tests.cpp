// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <assets/png_encode.hpp>
#include <assets/texture_decode.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <tests/support/test_support.hpp>

TEST_CASE("texture decode: a texture file read into memory decodes as it does from its file")
{
    const std::vector<std::uint8_t> rgba{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 128};
    const std::vector<std::uint8_t> png = assets::encode_png_rgba8(rgba.data(), 2, 2);
    const tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "tile.png";
    REQUIRE(core::os::write_file(path, png.data(), png.size()));

    const auto* bytes = reinterpret_cast<const std::byte*>(png.data());
    const assets::decoded_texture from_bytes =
        assets::decode_texture_bytes(bytes, png.size(), path, assets::color_space::srgb, {});
    const assets::decoded_texture from_file = assets::decode_texture_file(path, assets::color_space::srgb, {});
    CHECK(from_bytes.width == 2);
    CHECK(from_bytes.height == 2);
    CHECK(from_bytes.format == assets::texel_format::rgba8);
    REQUIRE(from_bytes.image.get_width() == from_file.image.get_width());
    for (std::uint32_t y = 0; y < 2; ++y)
    {
        for (std::uint32_t x = 0; x < 2; ++x)
        {
            const assets::color a = from_bytes.image.get_pixel(x, y);
            const assets::color b = from_file.image.get_pixel(x, y);
            CHECK(a.r == b.r);
            CHECK(a.g == b.g);
            CHECK(a.b == b.b);
            CHECK(a.a == b.a);
        }
    }

    const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
    CHECK_THROWS_AS(assets::decode_texture_bytes(bytes, 8, path, assets::color_space::srgb, {}), std::runtime_error);
}
