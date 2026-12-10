// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/volume_grid.hpp>
#include <core/math/vec3.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // tests/fixtures/volumes/ball.nvdb, written by NanoVDB's own file writer
    // (see tests/CLAUDE.md): a grid "density" over voxels (i, j, k) of
    // [0, 24)^3 holding 1 - r / 10 where r, the distance from voxel
    // (12, 12, 12), is under 10, and a grid "temperature" holding
    // 1500 - 100 r where r is under 5, both with voxels of 0.25 m.
    std::vector<std::byte> ball_bytes()
    {
        const std::string text = tests::read_file(std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" /
                                                  "volumes" / "ball.nvdb");
        std::vector<std::byte> bytes(text.size());
        std::memcpy(bytes.data(), text.data(), text.size());
        return bytes;
    }

    float distance_from_centre(int i, int j, int k)
    {
        return std::sqrt(static_cast<float>((i - 12) * (i - 12) + (j - 12) * (j - 12) + (k - 12) * (k - 12)));
    }

    float expected_density(int i, int j, int k)
    {
        const float r = distance_from_centre(i, j, k);
        return r < 10.0f ? 1.0f - r / 10.0f : 0.0f;
    }

    float expected_temperature(int i, int j, int k)
    {
        const float r = distance_from_centre(i, j, k);
        return r < 5.0f ? 1500.0f - 100.0f * r : 0.0f;
    }

    assets::volume_asset read_ball()
    {
        std::string error;
        std::optional<assets::volume_asset> asset = assets::read_volume(ball_bytes(), "ball.nvdb", error);
        REQUIRE_MESSAGE(asset.has_value(), error);
        return std::move(*asset);
    }

    std::string refusal(std::vector<std::byte> bytes)
    {
        std::string error;
        CHECK_FALSE(assets::read_volume(bytes, "broken.nvdb", error).has_value());
        CHECK(error.rfind("broken.nvdb: ", 0) == 0);
        return error;
    }
} // namespace

TEST_CASE("volume grid: a NanoVDB file's grids are read with their names, bounds and voxel size")
{
    const assets::volume_asset asset = read_ball();
    REQUIRE(asset.grids.size() == 2);
    const assets::volume_grid* density = asset.find("density");
    const assets::volume_grid* temperature = asset.find("temperature");
    REQUIRE(density != nullptr);
    REQUIRE(temperature != nullptr);
    CHECK(asset.find("velocity") == nullptr);

    // r < 10 around voxel 12 reaches voxels 3 to 21 on each axis.
    CHECK(density->index_min == std::array<std::int32_t, 3>{3, 3, 3});
    CHECK(density->index_max == std::array<std::int32_t, 3>{21, 21, 21});
    CHECK(density->voxel_size.x == doctest::Approx(0.25f));
    CHECK(density->voxel_size.z == doctest::Approx(0.25f));

    std::uint64_t inside_density = 0;
    std::uint64_t inside_temperature = 0;
    for (int i = 0; i < 24; ++i)
    {
        for (int j = 0; j < 24; ++j)
        {
            for (int k = 0; k < 24; ++k)
            {
                inside_density += distance_from_centre(i, j, k) < 10.0f ? 1 : 0;
                inside_temperature += distance_from_centre(i, j, k) < 5.0f ? 1 : 0;
            }
        }
    }
    CHECK(density->active_voxels == inside_density);
    CHECK(temperature->active_voxels == inside_temperature);
    CHECK_FALSE(density->words.empty());
}

TEST_CASE("volume grid: every voxel reads the value the grid was written with")
{
    const assets::volume_asset asset = read_ball();
    const assets::volume_grid& density = *asset.find("density");
    const assets::volume_grid& temperature = *asset.find("temperature");
    int mismatches = 0;
    // One voxel past the written block on each side reads the background.
    for (int i = -1; i < 25; ++i)
    {
        for (int j = -1; j < 25; ++j)
        {
            for (int k = -1; k < 25; ++k)
            {
                const float want_density = expected_density(i, j, k);
                const float want_temperature = expected_temperature(i, j, k);
                const float got_density = assets::volume_value(density, {i, j, k});
                const float got_temperature = assets::volume_value(temperature, {i, j, k});
                if (std::abs(got_density - want_density) > 1e-6f ||
                    std::abs(got_temperature - want_temperature) > 1e-3f)
                {
                    ++mismatches;
                }
            }
        }
    }
    CHECK(mismatches == 0);
    // Far outside every node of the tree as well.
    CHECK(assets::volume_value(density, {-5000, 70000, 12}) == 0.0f);
}

TEST_CASE("volume grid: sampling blends the eight voxels around a point trilinearly")
{
    const assets::volume_asset asset = read_ball();
    const assets::volume_grid& density = *asset.find("density");

    // At a voxel's centre, its own value.
    CHECK(assets::sample_volume_index(density, {12.0f, 12.0f, 12.0f}) == doctest::Approx(1.0f));
    CHECK(assets::sample_volume_index(density, {14.0f, 12.0f, 9.0f}) == doctest::Approx(expected_density(14, 12, 9)));

    // Halfway between two voxels along one axis, their mean.
    CHECK(assets::sample_volume_index(density, {12.5f, 12.0f, 12.0f}) ==
          doctest::Approx(0.5f * (expected_density(12, 12, 12) + expected_density(13, 12, 12))));

    // At the centre of a cell, the mean of its eight corners.
    float sum = 0.0f;
    for (int c = 0; c < 8; ++c)
    {
        sum += expected_density(15 + (c & 1), 10 + ((c >> 1) & 1), 11 + ((c >> 2) & 1));
    }
    CHECK(assets::sample_volume_index(density, {15.5f, 10.5f, 11.5f}) == doctest::Approx(sum / 8.0f));

    // Across the edge of the active voxels the blend falls to the background.
    CHECK(assets::sample_volume_index(density, {-3.0f, -3.0f, -3.0f}) == 0.0f);
}

TEST_CASE("volume grid: a point of world space samples the voxel its grid's transform maps it to")
{
    const assets::volume_asset asset = read_ball();
    const assets::volume_grid& density = *asset.find("density");

    const core::math::vec3 index = assets::volume_world_to_index(density, {3.0f, 2.5f, 3.125f});
    CHECK(index.x == doctest::Approx(12.0f));
    CHECK(index.y == doctest::Approx(10.0f));
    CHECK(index.z == doctest::Approx(12.5f));
    CHECK(assets::sample_volume_world(density, {3.0f, 2.5f, 3.125f}) ==
          doctest::Approx(0.5f * (expected_density(12, 10, 12) + expected_density(12, 10, 13))));

    // The world bounds are the active voxels' bounds scaled by the voxel size.
    CHECK(density.world_min.x == doctest::Approx(3.0f * 0.25f));
    CHECK(density.world_max.x == doctest::Approx(22.0f * 0.25f));
}

TEST_CASE("volume grid: a file the engine cannot read is refused with the reason")
{
    const std::vector<std::byte> good = ball_bytes();

    SUBCASE("empty")
    {
        CHECK(refusal({}).find("no grid") != std::string::npos);
    }
    SUBCASE("not NanoVDB")
    {
        std::vector<std::byte> bytes = good;
        bytes[0] = std::byte{'X'};
        CHECK(refusal(bytes).find("not a NanoVDB file") != std::string::npos);
    }
    SUBCASE("cut short")
    {
        for (const std::size_t size : {std::size_t{8}, std::size_t{100}, std::size_t{200}, good.size() - 1})
        {
            CAPTURE(size);
            std::vector<std::byte> bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size));
            CHECK(refusal(bytes).find("ends inside") != std::string::npos);
        }
    }
    SUBCASE("compressed")
    {
        std::vector<std::byte> bytes = good;
        bytes[14] = std::byte{1};
        CHECK(refusal(bytes).find("compressed") != std::string::npos);
    }
    SUBCASE("another version")
    {
        std::vector<std::byte> bytes = good;
        bytes[11] = std::byte{0x02};
        CHECK(refusal(bytes).find("version") != std::string::npos);
    }
    SUBCASE("a grid of half floats")
    {
        std::vector<std::byte> bytes = good;
        // The first grid's metadata follows the 16-byte header; its type is at byte 32 of it.
        bytes[16 + 32] = std::byte{9};
        CHECK(refusal(bytes).find("half") != std::string::npos);
    }
    SUBCASE("a raw grid buffer")
    {
        std::vector<std::byte> bytes = good;
        bytes[7] = std::byte{'1'};
        CHECK(refusal(bytes).find("raw grid buffer") != std::string::npos);
    }
    SUBCASE("a grid buffer that is not a grid")
    {
        std::vector<std::byte> bytes = good;
        const std::uint32_t name_size = [&]
        {
            std::uint32_t size = 0;
            std::memcpy(&size, bytes.data() + 16 + 136, sizeof(size));
            return size;
        }();
        // NanoVDB writes each grid as a segment of its own: the header, the
        // grid's metadata and name, then its buffer.
        const std::size_t first_buffer = 16 + 176 + name_size;
        bytes[first_buffer] = std::byte{0};
        CHECK(refusal(bytes).find("does not start with a grid") != std::string::npos);
    }
}

TEST_CASE("volume grid: the asset database claims NanoVDB files for the volume importer")
{
    CHECK(assets::importer_for("smoke/plume.nvdb") == "volume");
    CHECK(assets::importer_for("smoke/plume.vdb").empty());
}
