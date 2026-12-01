// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <optional>

#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <tests/support/test_support.hpp>

TEST_CASE("asset cache: a GUID resolves to its asset's path through the installed database, and follows a move")
{
    tests::temporary_directory directory;
    directory.write_file("textures/brick.png", "brick pixels");
    assets::asset_database database{directory.path()};
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        database.scan();
    }
    const core::guid brick = database.guid_of("textures/brick.png").value();

    // The lookup needs no device: only the loads it feeds do.
    rendering_engine::asset_cache cache;
    CHECK(cache.database() == nullptr);
    CHECK_FALSE(cache.path_of(brick).has_value());

    cache.set_database(&database);
    CHECK(cache.database() == &database);
    CHECK(cache.path_of(brick) == std::filesystem::path{"textures"} / "brick.png");
    CHECK_FALSE(cache.path_of(core::guid::generate()).has_value());

    // Renamed without its meta: after a rescan the same GUID reaches the new path.
    std::filesystem::rename(directory.path() / "textures/brick.png", directory.path() / "textures/wall.png");
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::error};
        database.scan();
    }
    CHECK(cache.path_of(brick) == std::filesystem::path{"textures"} / "wall.png");

    cache.set_database(nullptr);
    CHECK_FALSE(cache.path_of(brick).has_value());
}
