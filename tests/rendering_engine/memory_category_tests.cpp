// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <rendering_engine/gpu/device.hpp>

TEST_CASE("gpu memory: a buffer a draw reads vertices or indices from counts as mesh memory")
{
    using namespace rendering_engine::gpu;
    CHECK(categorize_buffer(buffer_usage_vertex) == buffer_memory_category::mesh);
    CHECK(categorize_buffer(buffer_usage_index | buffer_usage_copy_dst) == buffer_memory_category::mesh);
    CHECK(categorize_buffer(buffer_usage_vertex | buffer_usage_storage) == buffer_memory_category::mesh);
    CHECK(categorize_buffer(buffer_usage_uniform) == buffer_memory_category::other);
    CHECK(categorize_buffer(buffer_usage_storage | buffer_usage_indirect) == buffer_memory_category::other);
    CHECK(categorize_buffer(buffer_usage_copy_src) == buffer_memory_category::other);
}
