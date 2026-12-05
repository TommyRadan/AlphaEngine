// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/color.hpp>
#include <assets/cook.hpp>
#include <assets/image.hpp>
#include <assets/ktx2_writer.hpp>
#include <assets/reflection_capture.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A capture @p size texels across with its full chain, each half float
    // a pattern of its level, texel and channel, so a swapped or shifted
    // texel shows.
    assets::reflection_capture patterned_capture(std::uint32_t size)
    {
        assets::reflection_capture capture;
        for (std::uint32_t level = 0;; ++level)
        {
            assets::reflection_capture_level held;
            held.size = size;
            held.texels.resize(static_cast<std::size_t>(size) * size * 4);
            for (std::size_t i = 0; i < held.texels.size(); ++i)
            {
                held.texels[i] = static_cast<std::uint16_t>((level * 7919u + i * 31u) & 0xFFFFu);
            }
            capture.levels.push_back(std::move(held));
            if (size == 1)
            {
                break;
            }
            size /= 2;
        }
        return capture;
    }
} // namespace

TEST_CASE("reflection capture: a capture is written as a KTX2 file and read back as it was")
{
    const assets::reflection_capture capture = patterned_capture(16);
    REQUIRE(capture.levels.size() == 5);
    const std::vector<std::byte> bytes = assets::encode_reflection_capture(capture);
    REQUIRE_FALSE(bytes.empty());
    // A KTX2 identifier first.
    CHECK(bytes[1] == std::byte{'K'});

    std::string error;
    const std::optional<assets::reflection_capture> back = assets::decode_reflection_capture(bytes, error);
    REQUIRE(back.has_value());
    REQUIRE(back->levels.size() == capture.levels.size());
    for (std::size_t level = 0; level < capture.levels.size(); ++level)
    {
        CHECK(back->levels[level].size == capture.levels[level].size);
        CHECK(back->levels[level].texels == capture.levels[level].texels);
    }
    // The same capture writes the same bytes.
    CHECK(assets::encode_reflection_capture(*back) == bytes);
}

TEST_CASE("reflection capture: an atlas takes the level of its resolution with enough levels after it")
{
    const assets::reflection_capture capture = patterned_capture(64);
    CHECK(capture.resolution() == 64);
    CHECK(capture.base_level_for(64, 6) == std::size_t{0});
    CHECK(capture.base_level_for(32, 6) == std::size_t{1});
    // 4 texels across leaves three levels, not six.
    CHECK_FALSE(capture.base_level_for(4, 6).has_value());
    CHECK_FALSE(capture.base_level_for(128, 1).has_value());
    CHECK_FALSE(capture.base_level_for(48, 1).has_value());
}

TEST_CASE("reflection capture: what is not a whole capture is refused, with the reason")
{
    std::string error;

    assets::reflection_capture uneven = patterned_capture(8);
    uneven.levels[1].size = 3;
    CHECK_FALSE(assets::valid_reflection_capture(uneven, error));
    CHECK(error.find("level 1") != std::string::npos);
    CHECK(assets::encode_reflection_capture(uneven).empty());

    assets::reflection_capture short_level = patterned_capture(8);
    short_level.levels[2].texels.pop_back();
    CHECK_FALSE(assets::valid_reflection_capture(short_level, error));
    CHECK(assets::encode_reflection_capture(assets::reflection_capture{}).empty());

    // Not KTX2 at all, a cut file, and an RGBA8 texture.
    const std::vector<std::byte> text{std::byte{'n'}, std::byte{'o'}};
    CHECK_FALSE(assets::decode_reflection_capture(text, error).has_value());
    std::vector<std::byte> cut = assets::encode_reflection_capture(patterned_capture(8));
    cut.resize(cut.size() - 16);
    CHECK_FALSE(assets::decode_reflection_capture(cut, error).has_value());
    CHECK(error.find("inside the file") != std::string::npos);
    // The image takes ownership of its pixels.
    auto pixels = std::make_unique<assets::color[]>(4 * 4);
    const assets::image square{4, 4, pixels.release()};
    const std::vector<std::byte> rgba8 = assets::encode_ktx2_rgba8(square, assets::color_space::linear, true);
    CHECK_FALSE(assets::decode_reflection_capture(rgba8, error).has_value());
    CHECK(error.find("RGBA16F") != std::string::npos);
}

TEST_CASE("reflection capture: the asset database claims a .probe.ktx2 file apart from textures")
{
    CHECK(assets::importer_for("room.probe.ktx2") == "reflection_capture");
    CHECK(assets::importer_for("ROOM.PROBE.KTX2") == "reflection_capture");
    CHECK(assets::importer_for("room.ktx2") == "texture");
    CHECK(assets::is_reflection_capture_path("captures/room.probe.ktx2"));
    CHECK_FALSE(assets::is_reflection_capture_path("captures/room.ktx2"));
    CHECK_FALSE(assets::is_reflection_capture_path(".probe.ktx2"));
}

TEST_CASE("reflection capture: the cook ships a capture under its GUID as it is, and refuses a file that is not one")
{
    tests::temporary_directory source;
    const std::vector<std::byte> bytes = assets::encode_reflection_capture(patterned_capture(8));
    std::filesystem::create_directories(source.path() / "captures");
    REQUIRE(core::os::write_file(source.path() / "captures/room.probe.ktx2", bytes.data(), bytes.size()));
    source.write_file("captures/broken.probe.ktx2", "not a capture");
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.failed == std::vector<std::string>{"captures/broken.probe.ktx2"});
    CHECK(report.reflection_captures == 1);
    CHECK(report.textures == 0);

    assets::asset_database cooked{output.path()};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        cooked.scan();
    }
    const std::optional<std::string> file = cooked.cooked_path_of("captures/room.probe.ktx2");
    REQUIRE(file.has_value());
    CHECK(file->starts_with("cooked/"));
    CHECK(file->ends_with(".probe.ktx2"));
    std::vector<std::byte> shipped;
    REQUIRE(core::os::read_file(output.path() / core::os::utf8_path(*file), shipped));
    CHECK(shipped == bytes);
}
