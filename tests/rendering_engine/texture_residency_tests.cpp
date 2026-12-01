// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include <rendering_engine/resources/texture_residency.hpp>

namespace
{
    // A 1024x1024 texture with its 11 levels and its floor at 64 texels (level 4).
    rendering_engine::residency_input panel(float demand)
    {
        return {.width = 1024, .height = 1024, .level_count = 11, .floor_level = 4, .demand_pixels = demand};
    }
} // namespace

TEST_CASE("texture residency: a texture wants the first level no larger than the pixels it covers")
{
    CHECK(rendering_engine::wanted_level(panel(0.0f)) == 4);
    CHECK(rendering_engine::wanted_level(panel(2000.0f)) == 0);
    CHECK(rendering_engine::wanted_level(panel(1024.0f)) == 0);
    CHECK(rendering_engine::wanted_level(panel(1000.0f)) == 1);
    CHECK(rendering_engine::wanted_level(panel(300.0f)) == 2);
    // Never past the floor, however small it is drawn.
    CHECK(rendering_engine::wanted_level(panel(3.0f)) == 4);
}

TEST_CASE("texture residency: the resident bytes of a texture are its levels from the first resident one down")
{
    const rendering_engine::residency_input texture = panel(0.0f);
    std::uint64_t floor = 0;
    for (std::uint32_t level = 4; level < 11; ++level)
    {
        const std::uint64_t side = 1024u >> level;
        floor += side * side * 4;
    }
    CHECK(rendering_engine::resident_bytes(texture, 4) == floor);
    CHECK(rendering_engine::resident_bytes(texture, 3) == floor + 128u * 128u * 4u);
}

TEST_CASE("texture residency: within budget every texture gets the level it wants")
{
    const std::vector<rendering_engine::residency_input> textures{panel(600.0f), panel(100.0f), panel(0.0f)};
    const std::vector<std::uint32_t> plan = rendering_engine::plan_residency(textures, 64ull << 20);
    CHECK(plan == std::vector<std::uint32_t>{1, 4, 4});
}

TEST_CASE("texture residency: over budget the least demanded texture gives up levels first, never past its floor")
{
    const std::vector<rendering_engine::residency_input> textures{panel(1100.0f), panel(500.0f), panel(250.0f)};
    // Wanted: levels 0, 2 and 3. A budget that holds the first at level 1 and
    // the others at their floors makes the 250 and 500 pixel textures give up
    // their extra levels before the largest drops one.
    std::uint64_t budget = rendering_engine::resident_bytes(textures[0], 1) +
                           rendering_engine::resident_bytes(textures[1], 4) +
                           rendering_engine::resident_bytes(textures[2], 4);
    std::vector<std::uint32_t> plan = rendering_engine::plan_residency(textures, budget);
    CHECK(plan == std::vector<std::uint32_t>{1, 4, 4});

    std::uint64_t total = 0;
    for (std::size_t i = 0; i < textures.size(); ++i)
    {
        total += rendering_engine::resident_bytes(textures[i], plan[i]);
    }
    CHECK(total <= budget);

    // A budget below the floors leaves every texture at its floor.
    plan = rendering_engine::plan_residency(textures, 1024);
    CHECK(plan == std::vector<std::uint32_t>{4, 4, 4});
}
