// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_deferred_releases.hpp>

namespace
{
    namespace d3d12 = rendering_engine::gpu::backend::d3d12;

    // Defers a release that appends @p name to @p released when it runs.
    void defer_named(d3d12::deferred_releases& releases,
                     std::vector<std::string>& released,
                     const std::string& name,
                     uint64_t next_fence_value)
    {
        releases.defer([&released, name] { released.push_back(name); }, next_fence_value);
    }
} // namespace

TEST_CASE("d3d12 deferred releases: with no list recording, a release waits for the next signal")
{
    d3d12::deferred_releases releases;
    std::vector<std::string> released;
    defer_named(releases, released, "buffer", 4);
    CHECK(releases.waiting() == 1);
    CHECK(releases.held() == 0);

    releases.release_completed(3);
    CHECK(released.empty());
    releases.release_completed(4);
    CHECK(released == std::vector<std::string>{"buffer"});
    CHECK(releases.waiting() == 0);
}

TEST_CASE("d3d12 deferred releases: a release made while a list records waits for that list's execution")
{
    // The frame's list records a dispatch that writes a buffer, then the
    // buffer is replaced and released; the uploads recorded beside it
    // are executed first, and their signal must not free the buffer.
    d3d12::deferred_releases releases;
    std::vector<std::string> released;
    const uint64_t frame_list = releases.list_opened();
    const uint64_t uploads = releases.list_opened();
    defer_named(releases, released, "normals", 7);
    CHECK(releases.held() == 1);
    CHECK(releases.waiting() == 0);

    releases.list_left(uploads, 7);
    CHECK(releases.held() == 1);
    releases.release_completed(7);
    CHECK(released.empty());

    releases.list_left(frame_list, 8);
    CHECK(releases.held() == 0);
    CHECK(releases.waiting() == 1);
    releases.release_completed(7);
    CHECK(released.empty());
    releases.release_completed(8);
    CHECK(released == std::vector<std::string>{"normals"});
}

TEST_CASE("d3d12 deferred releases: lists opened after a release do not hold it")
{
    d3d12::deferred_releases releases;
    std::vector<std::string> released;
    const uint64_t first = releases.list_opened();
    defer_named(releases, released, "group", 3);
    const uint64_t later = releases.list_opened();

    releases.list_left(first, 3);
    CHECK(releases.held() == 0);
    releases.release_completed(3);
    CHECK(released == std::vector<std::string>{"group"});

    // A release made while only the later list records waits for it.
    defer_named(releases, released, "texture", 4);
    CHECK(releases.held() == 1);
    releases.list_left(later, 4);
    releases.release_completed(4);
    CHECK(released == std::vector<std::string>{"group", "texture"});
}

TEST_CASE("d3d12 deferred releases: a list dropped unexecuted lets its releases wait for the next signal")
{
    d3d12::deferred_releases releases;
    std::vector<std::string> released;
    const uint64_t dropped = releases.list_opened();
    defer_named(releases, released, "buffer", 5);
    releases.list_left(dropped, 5);
    CHECK(releases.held() == 0);
    releases.release_completed(4);
    CHECK(released.empty());
    releases.release_completed(5);
    CHECK(released == std::vector<std::string>{"buffer"});
}

TEST_CASE("d3d12 deferred releases: releases run once, in the order of their fence values")
{
    d3d12::deferred_releases releases;
    std::vector<std::string> released;
    const uint64_t recording = releases.list_opened();
    defer_named(releases, released, "held", 2);
    releases.list_left(recording, 6);
    defer_named(releases, released, "first", 3);
    defer_named(releases, released, "second", 3);
    defer_named(releases, released, "last", 9);

    releases.release_completed(6);
    CHECK(released == std::vector<std::string>{"first", "second", "held"});
    releases.release_completed(6);
    CHECK(released.size() == 3);
    releases.release_completed(9);
    CHECK(released == std::vector<std::string>{"first", "second", "held", "last"});
}

TEST_CASE("d3d12 deferred releases: release_all runs the held releases as well as the waiting ones")
{
    d3d12::deferred_releases releases;
    std::vector<std::string> released;
    defer_named(releases, released, "waiting", 2);
    releases.list_opened();
    defer_named(releases, released, "held", 2);
    CHECK(releases.waiting() == 1);
    CHECK(releases.held() == 1);

    releases.release_all();
    CHECK(released == std::vector<std::string>{"waiting", "held"});
    CHECK(releases.waiting() == 0);
    CHECK(releases.held() == 0);
}

TEST_CASE("d3d12 deferred releases: a release may defer another as it runs")
{
    d3d12::deferred_releases releases;
    std::vector<std::string> released;
    releases.defer(
        [&]
        {
            released.emplace_back("outer");
            defer_named(releases, released, "inner", 2);
        },
        1);
    releases.release_completed(2);
    CHECK(released == std::vector<std::string>{"outer", "inner"});
}
