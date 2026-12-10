// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <vector>

#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/rasterization_rate.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    gpu::rasterization_rate_map make_map()
    {
        return gpu::rasterization_rate_map{1920, 1080, {1.0f, 0.5f, 0.25f}, {0.5f, 1.0f}};
    }
} // namespace

TEST_CASE("rasterization rate: a zone's quality is one over the side its fragments cover")
{
    CHECK(gpu::rasterization_rate_quality(1) == 1.0f);
    CHECK(gpu::rasterization_rate_quality(2) == 0.5f);
    CHECK(gpu::rasterization_rate_quality(4) == 0.25f);
    CHECK(gpu::rasterization_rate_quality(0) == 1.0f);
}

TEST_CASE("rasterization rate: a map is valid with a screen, zones on both axes and qualities in (0, 1]")
{
    CHECK(gpu::rasterization_rate_map_valid(make_map()));

    gpu::rasterization_rate_map no_screen = make_map();
    no_screen.screen_height = 0;
    CHECK_FALSE(gpu::rasterization_rate_map_valid(no_screen));

    gpu::rasterization_rate_map no_rows = make_map();
    no_rows.rows.clear();
    CHECK_FALSE(gpu::rasterization_rate_map_valid(no_rows));

    gpu::rasterization_rate_map zero = make_map();
    zero.columns[1] = 0.0f;
    CHECK_FALSE(gpu::rasterization_rate_map_valid(zero));

    gpu::rasterization_rate_map above = make_map();
    above.rows[0] = 1.5f;
    CHECK_FALSE(gpu::rasterization_rate_map_valid(above));
}

TEST_CASE("rasterization rate: merging zones keeps the finest quality of each group")
{
    const std::vector<float> zones{0.25f, 0.25f, 1.0f, 0.25f, 0.5f, 0.25f};
    CHECK(gpu::reduce_rasterization_rates(zones, 6) == zones);
    CHECK(gpu::reduce_rasterization_rates(zones, 10) == zones);
    CHECK(gpu::reduce_rasterization_rates(zones, 3) == std::vector<float>{0.25f, 1.0f, 0.5f});
    CHECK(gpu::reduce_rasterization_rates(zones, 2) == std::vector<float>{1.0f, 0.5f});
    CHECK(gpu::reduce_rasterization_rates(zones, 1) == std::vector<float>{1.0f});
    CHECK(gpu::reduce_rasterization_rates(zones, 0).empty());

    // Uneven groups still cover every zone once.
    const std::vector<float> seven{0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.5f};
    CHECK(gpu::reduce_rasterization_rates(seven, 3) == std::vector<float>{0.25f, 0.25f, 0.5f});
}

TEST_CASE("rasterization rate: the hash follows every field of the map")
{
    const gpu::rasterization_rate_map base = make_map();
    CHECK(gpu::rasterization_rate_map_hash(base) == gpu::rasterization_rate_map_hash(make_map()));

    gpu::rasterization_rate_map wider = base;
    wider.screen_width = 1921;
    CHECK(gpu::rasterization_rate_map_hash(wider) != gpu::rasterization_rate_map_hash(base));

    gpu::rasterization_rate_map finer = base;
    finer.columns[2] = 0.5f;
    CHECK(gpu::rasterization_rate_map_hash(finer) != gpu::rasterization_rate_map_hash(base));

    // A zone moved from the columns to the rows is another map.
    const gpu::rasterization_rate_map moved{1920, 1080, {1.0f, 0.5f}, {0.25f, 0.5f, 1.0f}};
    CHECK(gpu::rasterization_rate_map_hash(moved) != gpu::rasterization_rate_map_hash(base));
}

TEST_CASE("rasterization rate: a device without rate maps maps nothing")
{
    gpu::backend::null::null_device device;
    CHECK_FALSE(device.features().rasterization_rate_map);
    gpu::rasterization_rate_layout layout;
    layout.physical_width = 7;
    CHECK_FALSE(device.map_rasterization_rate(make_map(), layout));
    CHECK(layout.physical_width == 7);
}
