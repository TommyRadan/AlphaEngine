// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/cook.hpp>
#include <assets/lightmap.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A lightmap @p size texels across with its full chain, each half float a
    // pattern of its level and position.
    assets::lightmap patterned_lightmap(std::uint32_t size)
    {
        assets::lightmap lightmap;
        for (std::uint32_t level = 0;; ++level)
        {
            assets::half_float_level held;
            held.size = size;
            held.texels.resize(static_cast<std::size_t>(size) * size * 4);
            for (std::size_t i = 0; i < held.texels.size(); ++i)
            {
                held.texels[i] = static_cast<std::uint16_t>((level * 104729u + i * 17u) & 0xFFFFu);
            }
            lightmap.levels.push_back(std::move(held));
            if (size == 1)
            {
                break;
            }
            size /= 2;
        }
        return lightmap;
    }
} // namespace

TEST_CASE("lightmap: a lightmap is written as a KTX2 file and read back as it was")
{
    const assets::lightmap lightmap = patterned_lightmap(16);
    const std::vector<std::byte> bytes = assets::encode_half_float_texture(lightmap);
    REQUIRE_FALSE(bytes.empty());
    CHECK(assets::encode_half_float_texture(lightmap) == bytes);
    std::string error;
    const std::optional<assets::lightmap> read = assets::decode_half_float_texture(bytes, error);
    REQUIRE(read.has_value());
    REQUIRE(read->levels.size() == lightmap.levels.size());
    for (std::size_t level = 0; level < lightmap.levels.size(); ++level)
    {
        CHECK(read->levels[level].size == lightmap.levels[level].size);
        CHECK(read->levels[level].texels == lightmap.levels[level].texels);
    }
}

TEST_CASE("lightmap: the asset database claims a .lightmap.ktx2 file apart from textures and captures")
{
    CHECK(assets::importer_for("room.lightmap.ktx2") == "lightmap");
    CHECK(assets::importer_for("ROOM.LIGHTMAP.KTX2") == "lightmap");
    CHECK(assets::importer_for("room.probe.ktx2") == "reflection_capture");
    CHECK(assets::importer_for("room.ktx2") == "texture");
    CHECK(assets::is_lightmap_path("lightmaps/room.lightmap.ktx2"));
    CHECK_FALSE(assets::is_lightmap_path("lightmaps/room.ktx2"));
    CHECK_FALSE(assets::is_lightmap_path(".lightmap.ktx2"));
}

TEST_CASE("lightmap: the cook ships a lightmap under its GUID as it is, and refuses a file that is not one")
{
    tests::temporary_directory source;
    const std::vector<std::byte> bytes = assets::encode_half_float_texture(patterned_lightmap(8));
    std::filesystem::create_directories(source.path() / "lightmaps");
    REQUIRE(core::os::write_file(source.path() / "lightmaps/room.lightmap.ktx2", bytes.data(), bytes.size()));
    source.write_file("lightmaps/broken.lightmap.ktx2", "not a lightmap");
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.failed == std::vector<std::string>{"lightmaps/broken.lightmap.ktx2"});
    CHECK(report.lightmaps == 1);
    CHECK(report.textures == 0);

    assets::asset_database cooked{output.path()};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        cooked.scan();
    }
    const std::optional<std::string> file = cooked.cooked_path_of("lightmaps/room.lightmap.ktx2");
    REQUIRE(file.has_value());
    CHECK(file->starts_with("cooked/"));
    CHECK(file->ends_with(".lightmap.ktx2"));
    std::vector<std::byte> shipped;
    REQUIRE(core::os::read_file(output.path() / core::os::utf8_path(*file), shipped));
    CHECK(shipped == bytes);
}
