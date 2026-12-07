// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <vector>

#include <core/math/math.hpp>
#include <rendering_engine/passes/virtual_shadow_map.hpp>

using rendering_engine::fit_virtual_shadow_clipmap;
using rendering_engine::pack_virtual_shadow_buffer;
using rendering_engine::virtual_shadow_buffer_rows;
using rendering_engine::virtual_shadow_clipmap;
using rendering_engine::virtual_shadow_header_rows;
using rendering_engine::virtual_shadow_level_pages;
using rendering_engine::virtual_shadow_page;
using rendering_engine::virtual_shadow_page_cache;
using rendering_engine::virtual_shadow_requests;
using rendering_engine::virtual_shadow_shading;
using rendering_engine::virtual_shadow_window_pages;

namespace math = core::math;

namespace
{
    // A camera at @p eye looking along +X with the engine's Z up, a 60 degree
    // field of view and a far plane at 200.
    struct test_camera
    {
        math::vec3 eye{0.0f, 0.0f, 2.0f};
        math::mat4 view{};
        math::mat4 projection{};
    };

    test_camera make_camera(const math::vec3& eye)
    {
        test_camera camera{};
        camera.eye = eye;
        camera.view = math::look_at(eye, eye + math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f});
        camera.projection = math::perspective(1.0472f, 16.0f / 9.0f, 0.1f, 200.0f);
        return camera;
    }

    // The sun straight down, a little tilted so the light frame is generic.
    const math::vec3 sun_direction{0.3f, 0.2f, -1.0f};

    virtual_shadow_clipmap make_clipmap(const test_camera& camera, uint32_t levels = 8)
    {
        return fit_virtual_shadow_clipmap(
            sun_direction, camera.eye, camera.view, camera.projection, levels, 8.0f, 400.0f);
    }

    // The ground, 400 units across around the origin.
    const math::aabb ground{math::vec3{-200.0f, -200.0f, -0.1f}, math::vec3{200.0f, 200.0f, 0.0f}};
} // namespace

TEST_CASE("virtual shadow map: clipmap levels double their extent and pick levels by distance")
{
    const virtual_shadow_clipmap clipmap = make_clipmap(make_camera({0.0f, 0.0f, 2.0f}));
    REQUIRE(clipmap.level_count == 8);
    CHECK(clipmap.page_size(0) == doctest::Approx(0.5f));
    CHECK(clipmap.page_size(3) == doctest::Approx(4.0f));
    CHECK(clipmap.texel_size(0) == doctest::Approx(0.5f / 128.0f));
    CHECK(clipmap.coverage_radius(1) == doctest::Approx(2.0f * clipmap.coverage_radius(0)));

    CHECK(clipmap.level_for_distance(0.0f) == 0);
    CHECK(clipmap.level_for_distance(clipmap.coverage_radius(0)) == 0);
    CHECK(clipmap.level_for_distance(clipmap.coverage_radius(0) * 1.01f) == 1);
    CHECK(clipmap.level_for_distance(clipmap.coverage_radius(4) * 0.99f) == 4);
    CHECK(clipmap.level_for_distance(clipmap.coverage_radius(7)) == 7);
    CHECK(clipmap.level_for_distance(clipmap.coverage_radius(7) * 1.01f) == -1);
}

TEST_CASE("virtual shadow map: clipmap windows hold every point within each level's radius")
{
    const test_camera camera = make_camera({13.7f, -4.2f, 2.0f});
    const virtual_shadow_clipmap clipmap = make_clipmap(camera);
    for (uint32_t level = 0; level < clipmap.level_count; ++level)
    {
        const float radius = clipmap.coverage_radius(level);
        const float size = clipmap.page_size(level);
        for (const math::vec3 offset : {math::vec3{radius, 0.0f, 0.0f},
                                        math::vec3{-radius, 0.0f, 0.0f},
                                        math::vec3{0.0f, radius, 0.0f},
                                        math::vec3{0.0f, -radius, 0.0f},
                                        math::vec3{0.0f, 0.0f, radius}})
        {
            const math::vec2 c = clipmap.clipmap_coordinates(camera.eye + offset);
            const auto x = static_cast<int32_t>(std::floor(c.x / size)) - clipmap.origin_x[level];
            const auto y = static_cast<int32_t>(std::floor(c.y / size)) - clipmap.origin_y[level];
            CHECK(x >= 0);
            CHECK(y >= 0);
            CHECK(x < static_cast<int32_t>(virtual_shadow_level_pages));
            CHECK(y < static_cast<int32_t>(virtual_shadow_level_pages));
        }
    }
}

TEST_CASE("virtual shadow map: a page's projection maps its square onto the unit square, top row first")
{
    const virtual_shadow_clipmap clipmap = make_clipmap(make_camera({0.0f, 0.0f, 2.0f}));
    const uint32_t level = 2;
    const int32_t px = clipmap.origin_x[level] + 5;
    const int32_t py = clipmap.origin_y[level] + 9;
    const float size = clipmap.page_size(level);
    const math::mat4 view_projection = clipmap.page_view_projection(level, px, py);

    // A world point at clipmap coordinates a quarter into the page in x and
    // three quarters in y, on the camera's light depth.
    const math::mat4 inverse_rotation = math::inverse(clipmap.light_rotation);
    const float cx = (static_cast<float>(px) + 0.25f) * size;
    const float cy = (static_cast<float>(py) + 0.75f) * size;
    const math::vec4 light = clipmap.light_rotation * math::vec4{0.0f, 0.0f, 2.0f, 1.0f};
    const math::vec4 world4 = inverse_rotation * math::vec4{cx, -cy, light.z, 1.0f};
    const math::vec3 world{world4.x, world4.y, world4.z};

    const math::vec4 clip = view_projection * math::vec4{world, 1.0f};
    // NDC to texture coordinates, y flipped.
    CHECK((clip.x * 0.5f + 0.5f) == doctest::Approx(0.25f).epsilon(1e-3));
    CHECK((0.5f - clip.y * 0.5f) == doctest::Approx(0.75f).epsilon(1e-3));
    CHECK(clip.z == doctest::Approx(clipmap.depth(world)).epsilon(1e-4));
    CHECK(clipmap.depth(world) > 0.0f);
    CHECK(clipmap.depth(world) < 1.0f);
}

TEST_CASE("virtual shadow map: a page keeps its place as the camera moves within it")
{
    const virtual_shadow_clipmap a = make_clipmap(make_camera({0.1f, 0.1f, 2.0f}));
    const virtual_shadow_clipmap b = make_clipmap(make_camera({0.11f, 0.12f, 2.0f}));
    CHECK(a.light_rotation == b.light_rotation);
    CHECK(a.depth_center == b.depth_center);
    for (uint32_t level = 0; level < a.level_count; ++level)
    {
        CHECK(a.origin_x[level] == b.origin_x[level]);
        CHECK(a.origin_y[level] == b.origin_y[level]);
    }
}

TEST_CASE("virtual shadow map: receivers ask for the pages of their footprint in each level that reaches them")
{
    const test_camera camera = make_camera({0.0f, 0.0f, 2.0f});
    const virtual_shadow_clipmap clipmap = make_clipmap(camera);

    SUBCASE("a small box near the camera asks for few pages in every level")
    {
        virtual_shadow_requests requests;
        requests.request_receiver(clipmap, math::aabb{math::vec3{2.0f, -0.2f, 0.0f}, math::vec3{2.4f, 0.2f, 0.4f}});
        for (uint32_t level = 0; level < clipmap.level_count; ++level)
        {
            CHECK(requests.pages[level].count() >= 1);
            CHECK(requests.pages[level].count() <= 9);
        }
    }

    SUBCASE("a box behind the camera asks for nothing")
    {
        virtual_shadow_requests requests;
        requests.request_receiver(clipmap, math::aabb{math::vec3{-30.0f, -1.0f, 0.0f}, math::vec3{-29.0f, 1.0f, 1.0f}});
        CHECK(requests.count() == 0);
    }

    SUBCASE("a box past the first level's radius asks nothing of it")
    {
        virtual_shadow_requests requests;
        const float far = clipmap.coverage_radius(2) * 1.5f;
        requests.request_receiver(clipmap,
                                  math::aabb{math::vec3{far, -0.5f, 0.0f}, math::vec3{far + 1.0f, 0.5f, 1.0f}});
        CHECK(requests.pages[0].none());
        CHECK(requests.pages[1].none());
        CHECK(requests.pages[2].none());
        CHECK(requests.pages[3].any());
    }

    SUBCASE("the ground asks for the frustum's footprint, well under the whole windows")
    {
        virtual_shadow_requests requests;
        requests.request_receiver(clipmap, ground);
        CHECK(requests.count() > 0);
        CHECK(requests.count() < clipmap.level_count * virtual_shadow_window_pages / 2);
    }
}

TEST_CASE("virtual shadow map: the page cache keeps current pages and renders new ones coarsest first")
{
    const test_camera camera = make_camera({0.0f, 0.0f, 2.0f});
    const virtual_shadow_clipmap clipmap = make_clipmap(camera);
    virtual_shadow_requests requests;
    requests.request_receiver(clipmap, ground);
    const std::size_t asked = requests.count();

    virtual_shadow_page_cache cache(1024);
    std::vector<virtual_shadow_page> render;

    cache.begin_frame(clipmap);
    cache.allocate(requests, 100000, render);
    CHECK(render.size() == asked);
    CHECK(cache.resident_count() == asked);
    for (std::size_t i = 1; i < render.size(); ++i)
    {
        CHECK(render[i - 1].level >= render[i].level);
    }

    SUBCASE("a frame that asks for the same pages renders none")
    {
        cache.begin_frame(clipmap);
        cache.allocate(requests, 100000, render);
        CHECK(render.empty());
    }

    SUBCASE("a changed caster renders the pages under it again")
    {
        cache.begin_frame(clipmap);
        cache.invalidate(math::aabb{math::vec3{3.0f, -0.25f, 0.0f}, math::vec3{3.5f, 0.25f, 1.0f}});
        cache.allocate(requests, 100000, render);
        CHECK(!render.empty());
        CHECK(render.size() < asked / 4);
    }

    SUBCASE("a light that turns renders every page again")
    {
        virtual_shadow_clipmap turned = fit_virtual_shadow_clipmap(
            {0.5f, 0.2f, -1.0f}, camera.eye, camera.view, camera.projection, 8, 8.0f, 400.0f);
        virtual_shadow_requests again;
        again.request_receiver(turned, ground);
        cache.begin_frame(turned);
        cache.allocate(again, 100000, render);
        CHECK(render.size() == again.count());
    }
}

TEST_CASE("virtual shadow map: the page cache holds to its budget and its pool")
{
    const test_camera camera = make_camera({0.0f, 0.0f, 2.0f});
    const virtual_shadow_clipmap clipmap = make_clipmap(camera);
    virtual_shadow_requests requests;
    requests.request_receiver(clipmap, ground);
    std::vector<virtual_shadow_page> render;

    SUBCASE("the budget renders the coarsest pages and the rest the frames after")
    {
        virtual_shadow_page_cache cache(1024);
        cache.begin_frame(clipmap);
        cache.allocate(requests, 16, render);
        REQUIRE(render.size() == 16);
        CHECK(render.front().level == clipmap.level_count - 1);
        std::size_t total = render.size();
        for (int frame = 0; frame < 200 && !render.empty(); ++frame)
        {
            cache.begin_frame(clipmap);
            cache.allocate(requests, 16, render);
            total += render.size();
        }
        CHECK(total == requests.count());
    }

    SUBCASE("a pool too small keeps the coarse levels")
    {
        virtual_shadow_page_cache cache(32);
        cache.begin_frame(clipmap);
        cache.allocate(requests, 100000, render);
        CHECK(render.size() == 32);
        CHECK(cache.resident_count() == 32);
        const uint32_t last = clipmap.level_count - 1;
        const std::size_t coarse = requests.pages[last].count();
        std::size_t resident_coarse = 0;
        for (std::size_t i = 0; i < virtual_shadow_window_pages; ++i)
        {
            const int32_t x = clipmap.origin_x[last] + static_cast<int32_t>(i % virtual_shadow_level_pages);
            const int32_t y = clipmap.origin_y[last] + static_cast<int32_t>(i / virtual_shadow_level_pages);
            resident_coarse += cache.resident_slot(last, x, y) >= 0 ? 1 : 0;
        }
        CHECK(resident_coarse == std::min<std::size_t>(coarse, 32));
    }

    SUBCASE("pages no longer asked for give their slots to new ones")
    {
        virtual_shadow_page_cache cache(static_cast<uint32_t>(requests.count()));
        cache.begin_frame(clipmap);
        cache.allocate(requests, 100000, render);
        CHECK(render.size() == requests.count());

        const test_camera moved = make_camera({60.0f, 30.0f, 2.0f});
        const virtual_shadow_clipmap next = make_clipmap(moved);
        virtual_shadow_requests again;
        again.request_receiver(next, ground);
        cache.begin_frame(next);
        cache.allocate(again, 100000, render);
        CHECK(!render.empty());
        CHECK(cache.resident_count() <= cache.slot_count());
    }
}

TEST_CASE("virtual shadow map: the buffer carries the header and each window's slots")
{
    const virtual_shadow_clipmap clipmap = make_clipmap(make_camera({0.0f, 0.0f, 2.0f}), 4);
    virtual_shadow_requests requests;
    requests.request_receiver(clipmap, ground);
    virtual_shadow_page_cache cache(1024);
    std::vector<virtual_shadow_page> render;
    cache.begin_frame(clipmap);
    cache.allocate(requests, 100000, render);

    std::vector<uint32_t> words(static_cast<std::size_t>(virtual_shadow_buffer_rows) * 4, 0xffffffffu);
    virtual_shadow_shading shading{};
    shading.light_index = 1;
    shading.pcf_kernel = 3;
    shading.bias_texels = 1.5f;
    shading.pool_size = 4096;
    pack_virtual_shadow_buffer(&clipmap, cache, shading, words);

    CHECK(words[0] == 1);
    CHECK(words[1] == 4);
    CHECK(words[2] == 1);
    CHECK(words[3] == 3);
    CHECK(std::bit_cast<float>(words[4]) == doctest::Approx(clipmap.page_size(0)));
    CHECK(words[11] == 32);

    // The transform rows give a world point's clipmap coordinates and depth.
    const math::vec3 p{3.0f, -1.0f, 0.5f};
    const auto row = [&words, &p](uint32_t r)
    {
        return std::bit_cast<float>(words[r * 4 + 0]) * p.x + std::bit_cast<float>(words[r * 4 + 1]) * p.y +
               std::bit_cast<float>(words[r * 4 + 2]) * p.z + std::bit_cast<float>(words[r * 4 + 3]);
    };
    const math::vec2 c = clipmap.clipmap_coordinates(p);
    CHECK(row(3) == doctest::Approx(c.x).epsilon(1e-4));
    CHECK(row(4) == doctest::Approx(c.y).epsilon(1e-4));
    CHECK(row(5) == doctest::Approx(clipmap.depth(p)).epsilon(1e-4));

    for (const virtual_shadow_page& page : render)
    {
        const auto wx = static_cast<std::size_t>(page.x - clipmap.origin_x[page.level]);
        const auto wy = static_cast<std::size_t>(page.y - clipmap.origin_y[page.level]);
        const std::size_t entry = std::size_t{virtual_shadow_header_rows} * 4 +
                                  page.level * virtual_shadow_window_pages + wy * virtual_shadow_level_pages + wx;
        CHECK(words[entry] == page.slot + 1);
    }

    SUBCASE("without a clipmap the header is inactive")
    {
        pack_virtual_shadow_buffer(nullptr, cache, shading, words);
        CHECK(words[0] == 0);
    }
}
