// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <rendering_engine/passes/scene_color_copy.hpp>

using rendering_engine::scene_color_copy_levels;

TEST_CASE("scene colour copy: the chain runs down to a single texel along the longer side")
{
    CHECK(scene_color_copy_levels(1, 1) == 1);
    CHECK(scene_color_copy_levels(2, 1) == 2);
    CHECK(scene_color_copy_levels(1920, 1080) == 11);
    CHECK(scene_color_copy_levels(640, 360) == 10);
    CHECK(scene_color_copy_levels(1024, 1024) == 11);
    CHECK(scene_color_copy_levels(1023, 4) == 10);
}

TEST_CASE("scene colour copy: an empty view has no chain")
{
    CHECK(scene_color_copy_levels(0, 0) == 0);
    CHECK(scene_color_copy_levels(0, 720) == 0);
    CHECK(scene_color_copy_levels(1280, 0) == 0);
}
