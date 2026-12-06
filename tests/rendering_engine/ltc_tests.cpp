// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include <core/math/vec3.hpp>
#include <rendering_engine/lighting/ltc.hpp>

namespace
{
    namespace math = core::math;
    using rendering_engine::ltc_disc;
    using rendering_engine::ltc_rect;
    using rendering_engine::ltc_shading;
    using rendering_engine::ltc_tube;

    // A rectangle light 1 x 0.5 facing down onto the floor (z = 0) from a
    // height of 1.5, seen from the side and above.
    ltc_rect ceiling_light()
    {
        ltc_rect rect;
        rect.center = math::vec3{0.0f, 0.0f, 1.5f};
        rect.half_x = math::vec3{0.5f, 0.0f, 0.0f};
        rect.half_y = math::vec3{0.0f, -0.25f, 0.0f};
        return rect;
    }

    constexpr math::vec3 eye{-3.0f, 0.5f, 1.2f};
    constexpr math::vec3 up{0.0f, 0.0f, 1.0f};

    // The floor points of a grid across the light's reflection.
    std::vector<math::vec3> floor_points(int side)
    {
        std::vector<math::vec3> points;
        for (int j = 0; j < side; ++j)
        {
            for (int i = 0; i < side; ++i)
            {
                const float x = -2.0f + 3.5f * (static_cast<float>(i) + 0.5f) / static_cast<float>(side);
                const float y = -1.5f + 3.0f * (static_cast<float>(j) + 0.5f) / static_cast<float>(side);
                points.push_back(math::vec3{x, y, 0.0f});
            }
        }
        return points;
    }

    struct comparison
    {
        float rms{0.0f};
        float highlight_overlap{0.0f};
        float peak_ratio{0.0f};
    };

    // The LTC specular from @p fitted against the integrated one from
    // @p reference over the grid: the RMS of their difference over the
    // reference's peak; the overlap of the two highlights, each over its own
    // peak, summed over the points where either reaches a quarter of it (the
    // sum of the smaller over the sum of the larger, 1 for the same shape);
    // and the ratio of their peaks.
    template<typename Fitted, typename Reference>
    comparison compare_highlights(Fitted fitted_at, Reference reference_at)
    {
        std::vector<float> fitted;
        std::vector<float> reference;
        for (const math::vec3& point : floor_points(24))
        {
            const math::vec3 view = math::normalize(eye - point);
            fitted.push_back(fitted_at(point, view).specular);
            reference.push_back(reference_at(point, view).specular);
        }
        const float fitted_peak = *std::max_element(fitted.begin(), fitted.end());
        const float reference_peak = *std::max_element(reference.begin(), reference.end());
        double squares = 0.0;
        double overlap = 0.0;
        double extent = 0.0;
        for (std::size_t i = 0; i < fitted.size(); ++i)
        {
            const double d = (fitted[i] - reference[i]) / reference_peak;
            squares += d * d;
            const double a = fitted[i] / fitted_peak;
            const double b = reference[i] / reference_peak;
            if (std::max(a, b) >= 0.25)
            {
                overlap += std::min(a, b);
                extent += std::max(a, b);
            }
        }
        comparison result;
        result.rms = static_cast<float>(std::sqrt(squares / static_cast<double>(fitted.size())));
        result.highlight_overlap = extent > 0.0 ? static_cast<float>(overlap / extent) : 0.0f;
        result.peak_ratio = fitted_peak / reference_peak;
        return result;
    }

    comparison compare_specular(float roughness, uint32_t steps)
    {
        const ltc_rect rect = ceiling_light();
        return compare_highlights(
            [&](const math::vec3& point, const math::vec3& view)
            { return rendering_engine::shade_rect_light(point, up, view, roughness, rect); },
            [&](const math::vec3& point, const math::vec3& view)
            { return rendering_engine::integrate_rect_light(point, up, view, roughness, rect, steps); });
    }

    // A disc light of radius 0.5 facing down onto the floor from a height
    // of 1.5, tilted a little toward the eye.
    ltc_disc ceiling_disc()
    {
        ltc_disc disc;
        disc.center = math::vec3{0.0f, 0.0f, 1.5f};
        disc.half_x = math::normalize(math::vec3{1.0f, 0.0f, 0.2f}) * 0.5f;
        disc.half_y = math::vec3{0.0f, -0.5f, 0.0f};
        return disc;
    }

    // A tube light 1.2 long and 0.05 thick across the view, 1.5 above the
    // floor.
    ltc_tube ceiling_tube()
    {
        ltc_tube tube;
        tube.center = math::vec3{0.0f, 0.0f, 1.5f};
        tube.half_axis = math::vec3{0.2f, 0.6f, 0.0f};
        tube.radius = 0.05f;
        return tube;
    }
} // namespace

TEST_CASE("ltc: a rectangle's diffuse integral is its form factor, as direct integration gives it")
{
    const ltc_rect rect = ceiling_light();
    for (const math::vec3& point : floor_points(6))
    {
        const math::vec3 view = math::normalize(eye - point);
        const ltc_shading fitted = rendering_engine::shade_rect_light(point, up, view, 0.5f, rect);
        const ltc_shading reference = rendering_engine::integrate_rect_light(point, up, view, 0.5f, rect, 128);
        CAPTURE(point.x);
        CAPTURE(point.y);
        CHECK(fitted.diffuse == doctest::Approx(reference.diffuse).epsilon(0.01));
    }
}

TEST_CASE("ltc: a rectangle light's specular highlight matches direct integration on glossy and rough surfaces")
{
    // A glossy, a medium and a rough floor, seen from the side and above,
    // so the view runs from steep to grazing across the grid. The fitted
    // lobes measure an RMS of at most 0.016 of the peak, a highlight overlap
    // of at least 0.97 and peaks within 2%; their tails, far from the
    // highlight, run a few percent of the peak longer than the reference
    // at medium roughness, which the RMS counts and the overlap leaves out.
    struct surface
    {
        float roughness;
        uint32_t steps;
    };
    for (const surface s : {surface{0.1f, 128}, surface{0.4f, 64}, surface{0.8f, 48}})
    {
        CAPTURE(s.roughness);
        const comparison c = compare_specular(s.roughness, s.steps);
        CAPTURE(c.rms);
        CAPTURE(c.highlight_overlap);
        CAPTURE(c.peak_ratio);
        CHECK(c.rms <= 0.03f);
        CHECK(c.highlight_overlap >= 0.95f);
        CHECK(c.peak_ratio == doctest::Approx(1.0f).epsilon(0.05));
    }
}

TEST_CASE("ltc: a one-sided rectangle lights only what is in front of it, a two-sided one both sides")
{
    ltc_rect rect = ceiling_light();
    const math::vec3 above{0.0f, 0.0f, 3.0f};
    const math::vec3 down{0.0f, 0.0f, -1.0f};
    const math::vec3 view = math::normalize(math::vec3{1.0f, 0.0f, 1.0f});
    CHECK(rendering_engine::shade_rect_light(above, down, view, 0.5f, rect).diffuse == 0.0f);
    rect.two_sided = true;
    const ltc_shading back = rendering_engine::shade_rect_light(above, down, view, 0.5f, rect);
    const ltc_shading direct = rendering_engine::integrate_rect_light(above, down, view, 0.5f, rect, 128);
    CHECK(back.diffuse > 0.0f);
    CHECK(back.diffuse == doctest::Approx(direct.diffuse).epsilon(0.01));
}

TEST_CASE("ltc: a rectangle partly below a surface's horizon counts only the part above it")
{
    // A wall light crossing the floor's plane: half of it lies below the
    // horizon of a floor point in front of it.
    ltc_rect rect;
    rect.center = math::vec3{2.0f, 0.0f, 0.0f};
    rect.half_x = math::vec3{0.0f, 0.0f, 0.5f};
    rect.half_y = math::vec3{0.0f, 0.5f, 0.0f};
    const math::vec3 point{0.0f, 0.0f, 0.0f};
    const math::vec3 view = math::normalize(math::vec3{-1.0f, 0.2f, 1.0f});
    const ltc_shading fitted = rendering_engine::shade_rect_light(point, up, view, 0.6f, rect);
    const ltc_shading reference = rendering_engine::integrate_rect_light(point, up, view, 0.6f, rect, 256);
    CHECK(fitted.diffuse > 0.0f);
    CHECK(fitted.diffuse == doctest::Approx(reference.diffuse).epsilon(0.02));
}

TEST_CASE("ltc: a disc's diffuse integral matches direct integration")
{
    const ltc_disc disc = ceiling_disc();
    for (const math::vec3& point : floor_points(6))
    {
        const math::vec3 view = math::normalize(eye - point);
        const ltc_shading fitted = rendering_engine::shade_disc_light(point, up, view, 0.5f, disc);
        const ltc_shading reference = rendering_engine::integrate_disc_light(point, up, view, 0.5f, disc, 160);
        CAPTURE(point.x);
        CAPTURE(point.y);
        CHECK(fitted.diffuse == doctest::Approx(reference.diffuse).epsilon(0.02));
    }
}

TEST_CASE("ltc: a disc's specular highlight matches direct integration on glossy and rough surfaces")
{
    // The rectangle's tolerances. The disc measures an RMS of at most 0.019
    // of the peak, a highlight overlap of at least 0.96 and peaks within 3%:
    // the spherical cap that stands in for the transformed disc adds a
    // little to the fit's own error.
    struct surface
    {
        float roughness;
        uint32_t steps;
    };
    const ltc_disc disc = ceiling_disc();
    for (const surface s : {surface{0.1f, 128}, surface{0.4f, 64}, surface{0.8f, 48}})
    {
        CAPTURE(s.roughness);
        const comparison c = compare_highlights(
            [&](const math::vec3& point, const math::vec3& view)
            { return rendering_engine::shade_disc_light(point, up, view, s.roughness, disc); },
            [&](const math::vec3& point, const math::vec3& view)
            { return rendering_engine::integrate_disc_light(point, up, view, s.roughness, disc, s.steps); });
        CAPTURE(c.rms);
        CAPTURE(c.highlight_overlap);
        CAPTURE(c.peak_ratio);
        CHECK(c.rms <= 0.03f);
        CHECK(c.highlight_overlap >= 0.95f);
        CHECK(c.peak_ratio == doctest::Approx(1.0f).epsilon(0.05));
    }
}

TEST_CASE("ltc: a one-sided disc lights only what is in front of it, a two-sided one both sides")
{
    ltc_disc disc = ceiling_disc();
    const math::vec3 above{0.0f, 0.0f, 3.0f};
    const math::vec3 down{0.0f, 0.0f, -1.0f};
    const math::vec3 view = math::normalize(math::vec3{1.0f, 0.0f, 1.0f});
    CHECK(rendering_engine::shade_disc_light(above, down, view, 0.5f, disc).diffuse == 0.0f);
    disc.two_sided = true;
    const ltc_shading back = rendering_engine::shade_disc_light(above, down, view, 0.5f, disc);
    const ltc_shading direct = rendering_engine::integrate_disc_light(above, down, view, 0.5f, disc, 160);
    CHECK(back.diffuse == doctest::Approx(direct.diffuse).epsilon(0.02));
}

TEST_CASE("ltc: a disc seen along its axis gives its exact form factor")
{
    // r^2 / (r^2 + h^2) for a disc of radius r at height h facing the point.
    ltc_disc disc;
    disc.center = math::vec3{0.0f, 0.0f, 2.0f};
    disc.half_x = math::vec3{0.6f, 0.0f, 0.0f};
    disc.half_y = math::vec3{0.0f, -0.6f, 0.0f};
    const math::vec3 view = math::normalize(math::vec3{1.0f, 0.0f, 1.0f});
    const ltc_shading shading = rendering_engine::shade_disc_light(math::vec3{0.0f, 0.0f, 0.0f}, up, view, 0.5f, disc);
    CHECK(shading.diffuse == doctest::Approx(0.36f / (0.36f + 4.0f)).epsilon(0.001));
}

TEST_CASE("ltc: a tube's diffuse integral matches direct integration over its surface")
{
    const ltc_tube tube = ceiling_tube();
    for (const math::vec3& point : floor_points(6))
    {
        const math::vec3 view = math::normalize(eye - point);
        const ltc_shading fitted = rendering_engine::shade_tube_light(point, up, view, 0.5f, tube);
        const ltc_shading reference = rendering_engine::integrate_tube_light(point, up, view, 0.5f, tube, 96);
        CAPTURE(point.x);
        CAPTURE(point.y);
        CHECK(fitted.diffuse == doctest::Approx(reference.diffuse).epsilon(0.02));
    }
}

TEST_CASE("ltc: a tube's specular highlight matches direct integration on glossy and rough surfaces")
{
    // The rectangle's tolerances. The tube measures an RMS of at most 0.021
    // of the peak, a highlight overlap of at least 0.96 and peaks within 1%.
    struct surface
    {
        float roughness;
        uint32_t steps;
    };
    const ltc_tube tube = ceiling_tube();
    for (const surface s : {surface{0.1f, 192}, surface{0.4f, 96}, surface{0.8f, 64}})
    {
        CAPTURE(s.roughness);
        const comparison c = compare_highlights(
            [&](const math::vec3& point, const math::vec3& view)
            { return rendering_engine::shade_tube_light(point, up, view, s.roughness, tube); },
            [&](const math::vec3& point, const math::vec3& view)
            { return rendering_engine::integrate_tube_light(point, up, view, s.roughness, tube, s.steps); });
        CAPTURE(c.rms);
        CAPTURE(c.highlight_overlap);
        CAPTURE(c.peak_ratio);
        CHECK(c.rms <= 0.03f);
        CHECK(c.highlight_overlap >= 0.95f);
        CHECK(c.peak_ratio == doctest::Approx(1.0f).epsilon(0.05));
    }
}

TEST_CASE("ltc: a tube partly below a surface's horizon counts only the part above it")
{
    // A tube standing through the floor in front of the point.
    ltc_tube tube;
    tube.center = math::vec3{1.5f, 0.0f, 0.0f};
    tube.half_axis = math::vec3{0.0f, 0.0f, 0.8f};
    tube.radius = 0.08f;
    const math::vec3 point{0.0f, 0.0f, 0.0f};
    const math::vec3 view = math::normalize(math::vec3{-1.0f, 0.2f, 1.0f});
    const ltc_shading fitted = rendering_engine::shade_tube_light(point, up, view, 0.6f, tube);
    const ltc_shading reference = rendering_engine::integrate_tube_light(point, up, view, 0.6f, tube, 128);
    CHECK(fitted.diffuse > 0.0f);
    CHECK(fitted.diffuse == doctest::Approx(reference.diffuse).epsilon(0.03));
}
