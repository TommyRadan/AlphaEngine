// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/passes/post/taa_resolve_math.hpp>
#include <rendering_engine/passes/projection_jitter.hpp>

namespace
{
    namespace math = core::math;
    namespace re = rendering_engine;

    bool near(const math::vec3& a, const math::vec3& b, float epsilon = 1e-5f)
    {
        return a.x == doctest::Approx(b.x).epsilon(epsilon) && a.y == doctest::Approx(b.y).epsilon(epsilon) &&
               a.z == doctest::Approx(b.z).epsilon(epsilon);
    }

    bool inside(const math::vec3& c, const re::colour_box& box)
    {
        constexpr float slack = 1e-4f;
        return c.x >= box.min.x - slack && c.x <= box.max.x + slack && c.y >= box.min.y - slack &&
               c.y <= box.max.y + slack && c.z >= box.min.z - slack && c.z <= box.max.z + slack;
    }
} // namespace

TEST_CASE("taa resolve: the jitter sequence stays within half a pixel and repeats with its period")
{
    constexpr uint32_t width = 640;
    constexpr uint32_t height = 360;
    for (uint64_t frame = 0; frame < 2 * re::taa_jitter_period; ++frame)
    {
        const math::vec2 jitter = re::taa_jitter_ndc(frame, width, height);
        CHECK(std::abs(jitter.x) < 1.0f / width);
        CHECK(std::abs(jitter.y) < 1.0f / height);
        const math::vec2 again = re::taa_jitter_ndc(frame + re::taa_jitter_period, width, height);
        CHECK(again.x == jitter.x);
        CHECK(again.y == jitter.y);
    }
    // Consecutive frames sample different positions.
    const math::vec2 a = re::taa_jitter_ndc(1, width, height);
    const math::vec2 b = re::taa_jitter_ndc(2, width, height);
    CHECK((a.x != b.x || a.y != b.y));
}

TEST_CASE("taa resolve: fsr 2's jitter phase count grows with the square of the upscale ratio")
{
    // 8 * (display / render)^2, truncated as FSR 2's reference does: its
    // counts at its ratios 1, 1.5, 1.7, 2 and 3.
    CHECK(re::upscaler_jitter_phase_count(1920, 1920) == 8u);
    CHECK(re::upscaler_jitter_phase_count(1280, 1920) == 18u);
    CHECK(re::upscaler_jitter_phase_count(1000, 1700) == 23u);
    CHECK(re::upscaler_jitter_phase_count(960, 1920) == 32u);
    CHECK(re::upscaler_jitter_phase_count(640, 1920) == 72u);

    SUBCASE("the render sizes of scales 0.67, 0.59, 0.5 and 0.33 at 1920 across")
    {
        CHECK(re::upscaler_jitter_phase_count(1286, 1920) == 17u);
        CHECK(re::upscaler_jitter_phase_count(1133, 1920) == 22u);
        CHECK(re::upscaler_jitter_phase_count(960, 1920) == 32u);
        CHECK(re::upscaler_jitter_phase_count(634, 1920) == 73u);
    }

    SUBCASE("a degenerate size gives one phase")
    {
        CHECK(re::upscaler_jitter_phase_count(0, 1920) == 1u);
        CHECK(re::upscaler_jitter_phase_count(1920, 0) == 1u);
        CHECK(re::upscaler_jitter_phase_count(5760, 1920) == 1u);
    }
}

TEST_CASE("taa resolve: YCoCg round-trips and puts the luma in Y")
{
    for (const math::vec3 rgb : {math::vec3{0.0f, 0.0f, 0.0f},
                                 math::vec3{1.0f, 1.0f, 1.0f},
                                 math::vec3{0.8f, 0.2f, 0.05f},
                                 math::vec3{12.0f, 3.0f, 0.5f}})
    {
        CHECK(near(re::ycocg_to_rgb(re::rgb_to_ycocg(rgb)), rgb));
    }
    // A grey has no chroma.
    const math::vec3 grey = re::rgb_to_ycocg({0.5f, 0.5f, 0.5f});
    CHECK(grey.x == doctest::Approx(0.5f));
    CHECK(grey.y == doctest::Approx(0.0f));
    CHECK(grey.z == doctest::Approx(0.0f));
}

TEST_CASE("taa resolve: the Catmull-Rom weights sum to one and interpolate the taps")
{
    for (const float t : {0.0f, 0.25f, 0.5f, 0.75f, 0.999f})
    {
        const std::array<float, 4> w = re::catmull_rom_weights(t);
        CHECK(w[0] + w[1] + w[2] + w[3] == doctest::Approx(1.0f));
    }
    // At t = 0 the filter returns tap 1 exactly: the kernel interpolates.
    const std::array<float, 4> at_tap = re::catmull_rom_weights(0.0f);
    CHECK(at_tap[1] == doctest::Approx(1.0f));
    CHECK(at_tap[0] == doctest::Approx(0.0f));
    CHECK(at_tap[2] == doctest::Approx(0.0f));
    // Halfway it is symmetric, with the negative lobes that keep it sharp.
    const std::array<float, 4> half = re::catmull_rom_weights(0.5f);
    CHECK(half[0] == doctest::Approx(half[3]));
    CHECK(half[1] == doctest::Approx(half[2]));
    CHECK(half[0] < 0.0f);
}

TEST_CASE("taa resolve: the motion vector comes from the neighbour closest to the camera")
{
    std::array<float, 9> depths{};
    depths.fill(0.3f);
    CHECK(re::closest_depth_texel(depths) == 4);

    // An object's edge one texel up and to the left: its velocity is used.
    depths[0] = 0.9f;
    CHECK(re::closest_depth_texel(depths) == 0);

    // The centre wins a tie.
    depths[4] = 0.9f;
    CHECK(re::closest_depth_texel(depths) == 4);
}

TEST_CASE("taa resolve: the variance box sits inside the neighbourhood's min/max box")
{
    const std::vector<math::vec3> flat(9, math::vec3{0.4f, 0.1f, -0.05f});
    const re::colour_box flat_box = re::variance_box(flat, re::taa_variance_gamma);
    CHECK(near(flat_box.min, flat[0]));
    CHECK(near(flat_box.max, flat[0]));

    // One bright outlier among eight dark samples: the variance box stays
    // tighter than the min/max box, which reaches the outlier.
    std::vector<math::vec3> samples(8, math::vec3{0.1f, 0.0f, 0.0f});
    samples.push_back({4.0f, 0.5f, 0.2f});
    const re::colour_box box = re::variance_box(samples, re::taa_variance_gamma);
    CHECK(box.max.x < 4.0f);
    CHECK(box.min.x >= 0.1f);
    CHECK(box.max.x > 0.1f);
}

TEST_CASE("taa resolve: history outside the box is clipped toward its centre, inside it is kept")
{
    const re::colour_box box{{0.0f, -0.1f, -0.1f}, {1.0f, 0.1f, 0.1f}};
    const math::vec3 kept{0.5f, 0.05f, -0.05f};
    CHECK(near(re::clip_to_box(kept, box), kept));

    const math::vec3 ghost{3.0f, 0.0f, 0.0f};
    const math::vec3 clipped = re::clip_to_box(ghost, box);
    CHECK(inside(clipped, box));
    // Along the line to the centre, so it lands on the face it crossed.
    CHECK(clipped.x == doctest::Approx(1.0f).epsilon(1e-4));
    CHECK(clipped.y == doctest::Approx(0.0f));

    // A degenerate (flat) box pulls any history onto it.
    const re::colour_box point{{0.2f, 0.0f, 0.0f}, {0.2f, 0.0f, 0.0f}};
    CHECK(near(re::clip_to_box({0.9f, 0.3f, -0.2f}, point), {0.2f, 0.0f, 0.0f}, 1e-3f));
}

TEST_CASE("taa resolve: the history's rounding does not clip it where the neighbourhood is grey")
{
    // A grey surface's edge over black: the box spans the luma and is flat
    // along both chroma axes.
    const re::colour_box grey{{0.0f, 0.0f, 0.0f}, {4.0f, 0.0f, 0.0f}};
    const math::vec3 rounded{3.6f, 0.0015f, -0.0015f};
    CHECK(near(re::clip_to_box(rounded, grey), rounded));

    // A luma past the box is still clipped to its face.
    CHECK(re::clip_to_box({9.0f, 0.0015f, -0.0015f}, grey).x == doctest::Approx(4.0f).epsilon(1e-4));

    // A tint past the rounding is still pulled in.
    const math::vec3 tinted = re::clip_to_box({3.6f, 0.4f, 0.0f}, grey);
    CHECK(std::fabs(tinted.y) < 0.005f);
}

TEST_CASE("taa resolve: the luma-weighted blend keeps an HDR highlight from dominating")
{
    const math::vec3 current{0.2f, 0.2f, 0.2f};
    // Without a history weight the resolve is the current frame.
    CHECK(near(re::resolve_blend(current, {9.0f, 9.0f, 9.0f}, 0.0f), current));
    // Equal colours blend to themselves.
    CHECK(near(re::resolve_blend(current, current, 0.9f), current));

    // A firefly in the history pulls the result far less than a linear
    // blend with the same feedback would.
    const math::vec3 firefly{50.0f, 50.0f, 50.0f};
    const math::vec3 weighted = re::resolve_blend(current, firefly, 0.5f);
    const float linear = 0.5f * current.x + 0.5f * firefly.x;
    CHECK(weighted.x < linear * 0.2f);
    CHECK(weighted.x > current.x);
}
