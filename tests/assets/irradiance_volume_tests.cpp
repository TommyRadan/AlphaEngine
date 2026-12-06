// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <assets/irradiance_volume.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>

namespace
{
    namespace math = core::math;

    // A volume whose probes' irradiance and moments are given per probe by
    // functions of the probe's position and a texel's direction.
    template<typename Light, typename Moments>
    assets::irradiance_volume
    volume_of(const std::array<std::uint32_t, 3>& counts, const math::vec3& size, Light light, Moments moments)
    {
        const std::uint32_t probes = counts[0] * counts[1] * counts[2];
        std::vector<math::vec3> irradiance;
        std::vector<math::vec2> distances;
        for (std::uint32_t probe = 0; probe < probes; ++probe)
        {
            const math::vec3 at = assets::irradiance_probe_position(counts, size, probe);
            for (std::uint32_t y = 0; y < assets::irradiance_probe_texels; ++y)
            {
                for (std::uint32_t x = 0; x < assets::irradiance_probe_texels; ++x)
                {
                    const math::vec3 direction = assets::irradiance_probe_texel_direction(x, y);
                    irradiance.push_back(light(at, direction));
                    distances.push_back(moments(at, direction));
                }
            }
        }
        return assets::make_irradiance_volume(counts, size, irradiance, distances);
    }

    math::vec2 far_away(const math::vec3& /*at*/, const math::vec3& /*direction*/)
    {
        return math::vec2{100.0f, 10000.0f};
    }
} // namespace

TEST_CASE("irradiance volume: probes stand on a grid spanning the box, at least two to an axis")
{
    const std::array<std::uint32_t, 3> counts = assets::irradiance_probe_counts(math::vec3{4.0f, 1.0f, 0.0f}, 1.0f);
    CHECK(counts[0] == 5);
    CHECK(counts[1] == 2);
    CHECK(counts[2] == 2);
    CHECK(assets::irradiance_probe_counts(math::vec3{3.0f}, 0.0f)[0] == 2);

    const std::array<std::uint32_t, 3> grid{3, 2, 2};
    const math::vec3 size{2.0f, 1.0f, 4.0f};
    const math::vec3 first = assets::irradiance_probe_position(grid, size, 0);
    CHECK(first.x == doctest::Approx(-1.0f));
    CHECK(first.y == doctest::Approx(-0.5f));
    CHECK(first.z == doctest::Approx(-2.0f));
    const math::vec3 last = assets::irradiance_probe_position(grid, size, 11);
    CHECK(last.x == doctest::Approx(1.0f));
    CHECK(last.y == doctest::Approx(0.5f));
    CHECK(last.z == doctest::Approx(2.0f));
    const math::vec3 middle =
        assets::irradiance_probe_position(grid, size, assets::irradiance_probe_index(grid, 1, 1, 0));
    CHECK(middle.x == doctest::Approx(0.0f));
    CHECK(middle.y == doctest::Approx(0.5f));
}

TEST_CASE("irradiance volume: the octahedral map and its inverse agree in every direction")
{
    for (int i = 0; i < 500; ++i)
    {
        const float a = static_cast<float>(i) * 2.399963f;
        const float z = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / 500.0f;
        const float r = std::sqrt(std::max(1.0f - z * z, 0.0f));
        const math::vec3 direction{r * std::cos(a), r * std::sin(a), z};
        const math::vec2 uv = assets::octahedral_uv(direction);
        CHECK(uv.x >= 0.0f);
        CHECK(uv.x <= 1.0f);
        const math::vec3 back = assets::octahedral_direction(uv);
        CHECK(math::dot(back, direction) == doctest::Approx(1.0f).epsilon(1e-4));
    }
}

TEST_CASE("irradiance volume: a sample reads the light about the normal, across the octahedron's seams")
{
    // Every probe holds a smooth function of direction; with every probe
    // seeing far, a sample anywhere returns that function at the normal,
    // seams and corners included, which the tiles' borders make possible.
    const auto light = [](const math::vec3& /*at*/, const math::vec3& d)
    { return math::vec3{d.x * 0.5f + 0.5f, d.y * 0.5f + 0.5f, d.z * 0.5f + 0.5f}; };
    const assets::irradiance_volume volume = volume_of({2, 2, 2}, math::vec3{1.0f}, light, far_away);
    REQUIRE(volume.atlas.levels.size() == 1);
    float worst = 0.0f;
    for (int i = 0; i < 400; ++i)
    {
        const float a = static_cast<float>(i) * 2.399963f;
        const float z = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / 400.0f;
        const float r = std::sqrt(std::max(1.0f - z * z, 0.0f));
        const math::vec3 n{r * std::cos(a), r * std::sin(a), z};
        const math::vec3 got = assets::sample_irradiance_volume(volume, math::vec3{0.1f, -0.2f, 0.05f}, n, 0.0f);
        const math::vec3 want = light(math::vec3{0.0f}, n);
        worst = std::max({worst, std::abs(got.x - want.x), std::abs(got.y - want.y), std::abs(got.z - want.z)});
    }
    CHECK(worst < 0.1f);
}

TEST_CASE("irradiance volume: a wall between a lit side and a dark side lets no light through")
{
    // Probes at x = -0.5 see a lit room, those at x = +0.5 a dark one, and a
    // wall at x = 0 stands between them: each probe's distances stop at it.
    const auto light = [](const math::vec3& at, const math::vec3& /*d*/)
    { return at.x < 0.0f ? math::vec3{1.0f} : math::vec3{0.0f}; };
    const auto wall = [](const math::vec3& at, const math::vec3& d)
    {
        constexpr float reach = 4.0f;
        float t = reach;
        if (std::abs(d.x) > 1e-6f)
        {
            const float hit = (0.0f - at.x) / d.x;
            if (hit > 0.0f)
            {
                t = std::min(hit, reach);
            }
        }
        return math::vec2{t, t * t};
    };
    const assets::irradiance_volume volume = volume_of({2, 2, 2}, math::vec3{1.0f}, light, wall);

    // On the dark side, facing the wall: the lit probes face it too, and
    // only their visibility keeps their light out.
    const math::vec3 dark =
        assets::sample_irradiance_volume(volume, math::vec3{0.2f, 0.0f, 0.0f}, math::vec3{-1.0f, 0.0f, 0.0f}, 0.05f);
    CHECK(dark.x < 0.05f);
    // On the lit side, facing the wall: lit.
    const math::vec3 lit =
        assets::sample_irradiance_volume(volume, math::vec3{-0.2f, 0.0f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f}, 0.05f);
    CHECK(lit.x > 0.95f);

    // Without the wall, the same dark-side point takes in the lit probes.
    const assets::irradiance_volume open = volume_of({2, 2, 2}, math::vec3{1.0f}, light, far_away);
    const math::vec3 leaked =
        assets::sample_irradiance_volume(open, math::vec3{0.2f, 0.0f, 0.0f}, math::vec3{-1.0f, 0.0f, 0.0f}, 0.05f);
    CHECK(leaked.x > 0.3f);
}

TEST_CASE("irradiance volume: visibility is whole in front of the surfaces and falls off behind them")
{
    CHECK(assets::irradiance_probe_visibility(0.5f, 1.0f, 1.0f) == doctest::Approx(1.0f));
    CHECK(assets::irradiance_probe_visibility(2.0f, 1.0f, 1.0f) < 1e-4f);
    // A wide spread of distances gives a soft edge.
    const float soft = assets::irradiance_probe_visibility(1.2f, 1.0f, 1.25f);
    CHECK(soft > 0.1f);
    CHECK(soft < 1.0f);
}

TEST_CASE("irradiance volume: the file keeps the grid and the tiles, and the same volume writes the same bytes")
{
    const auto light = [](const math::vec3& at, const math::vec3& d) { return at + d * 0.25f + math::vec3{2.0f}; };
    const auto moments = [](const math::vec3& at, const math::vec3& /*d*/)
    { return math::vec2{1.0f + at.y, (1.0f + at.y) * (1.0f + at.y)}; };
    const assets::irradiance_volume volume = volume_of({3, 2, 4}, math::vec3{3.0f, 1.5f, 6.25f}, light, moments);
    std::string error;
    REQUIRE(assets::valid_irradiance_volume(volume, error));
    CHECK(volume.tiles_across() == assets::irradiance_atlas_tiles_across(24));
    CHECK(volume.tiles_across() == 7);

    const std::vector<std::byte> bytes = assets::encode_irradiance_volume(volume);
    REQUIRE_FALSE(bytes.empty());
    CHECK(assets::encode_irradiance_volume(volume) == bytes);
    CHECK(assets::read_ktx2_value(bytes, assets::irradiance_volume_key).has_value());
    CHECK_FALSE(assets::read_ktx2_value(bytes, "Other").has_value());

    const std::optional<assets::irradiance_volume> back = assets::decode_irradiance_volume(bytes, error);
    REQUIRE(back.has_value());
    CHECK(back->counts == volume.counts);
    CHECK(back->size.x == volume.size.x);
    CHECK(back->size.y == volume.size.y);
    CHECK(back->size.z == volume.size.z);
    CHECK(back->atlas.levels.front().texels == volume.atlas.levels.front().texels);

    // A lightmap's file is not a volume's: it names no grid.
    CHECK_FALSE(assets::decode_irradiance_volume(assets::encode_half_float_texture(volume.atlas), error).has_value());
    CHECK_FALSE(error.empty());

    assets::irradiance_volume wrong = volume;
    wrong.counts = {2, 2, 2};
    CHECK_FALSE(assets::valid_irradiance_volume(wrong, error));
    CHECK(assets::encode_irradiance_volume(wrong).empty());

    CHECK(assets::is_irradiance_volume_path("lighting/Room.IRRADIANCE.ktx2"));
    CHECK_FALSE(assets::is_irradiance_volume_path("lighting/room.lightmap.ktx2"));
}
