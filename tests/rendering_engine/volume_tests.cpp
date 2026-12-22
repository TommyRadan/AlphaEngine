// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/volume_grid.hpp>
#include <core/math/frustum.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/volumes/fluid_simulator.hpp>
#include <rendering_engine/volumes/packed_volumes.hpp>
#include <rendering_engine/volumes/volume.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;

    // The fixture of the volume reader's tests: grids "density" and
    // "temperature" over voxels 3 to 21, of 0.25 m (tests/CLAUDE.md).
    std::shared_ptr<const assets::volume_asset> ball()
    {
        const std::string text = tests::read_file(std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" /
                                                  "volumes" / "ball.nvdb");
        std::vector<std::byte> bytes(text.size());
        std::memcpy(bytes.data(), text.data(), text.size());
        std::string error;
        std::optional<assets::volume_asset> asset = assets::read_volume(bytes, "ball.nvdb", error);
        REQUIRE_MESSAGE(asset.has_value(), error);
        return std::make_shared<const assets::volume_asset>(std::move(*asset));
    }

    float luminance(const math::vec3& rgb)
    {
        return 0.2126f * rgb.x + 0.7152f * rgb.y + 0.0722f * rgb.z;
    }

    rendering_engine::volume_proxy placed(std::shared_ptr<const assets::volume_asset> asset, const math::vec3& at)
    {
        rendering_engine::volume_proxy proxy{};
        proxy.settings.asset = std::move(asset);
        proxy.world = math::translate(math::mat4{1.0f}, at);
        return proxy;
    }

    // A view from the origin along +X, 90 degrees across, 100 m deep.
    math::frustum view_along_x()
    {
        const math::mat4 view =
            math::look_at(math::vec3{0.0f}, math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f});
        const math::mat4 projection = math::perspective_reversed(1.5707964f, 1.0f, 0.1f, 100.0f);
        return math::frustum::from_view_projection(projection * view);
    }
} // namespace

TEST_CASE("volumes: a blackbody's colour has luminance 1 and runs from red through white to blue")
{
    for (const float kelvin : {1000.0f, 1500.0f, 3000.0f, 6500.0f, 10000.0f, 40000.0f})
    {
        CAPTURE(kelvin);
        const math::vec3 color = rendering_engine::blackbody_color(kelvin);
        CHECK(luminance(color) == doctest::Approx(1.0f).epsilon(1e-4));
        CHECK(color.x >= 0.0f);
        CHECK(color.y >= 0.0f);
        CHECK(color.z >= 0.0f);
    }
    const math::vec3 ember = rendering_engine::blackbody_color(1500.0f);
    CHECK(ember.x > ember.y);
    CHECK(ember.y > ember.z);
    // D65's colour temperature is close to white in Rec. 709.
    const math::vec3 daylight = rendering_engine::blackbody_color(6500.0f);
    CHECK(daylight.x == doctest::Approx(1.0f).epsilon(0.1));
    CHECK(daylight.z == doctest::Approx(1.0f).epsilon(0.15));
    const math::vec3 sky = rendering_engine::blackbody_color(12000.0f);
    CHECK(sky.z > sky.x);
}

TEST_CASE("volumes: a volume glows from the Draper point by the fourth power of its temperature")
{
    CHECK(rendering_engine::volume_emission(700.0f, 5.0f) == math::vec3{0.0f});
    CHECK(rendering_engine::volume_emission(1500.0f, 0.0f) == math::vec3{0.0f});
    CHECK(luminance(rendering_engine::volume_emission(1500.0f, 2.0f)) == doctest::Approx(2.0f).epsilon(1e-4));
    // Half-way through the fade above the Draper point.
    const float faded = luminance(rendering_engine::volume_emission(898.0f, 1.0f));
    const float relative = 898.0f / 1500.0f;
    CHECK(faded == doctest::Approx(0.5f * relative * relative * relative * relative).epsilon(1e-3));
    // Twice the temperature is sixteen times the light, before the colour.
    const float hot = luminance(rendering_engine::volume_emission(3000.0f, 1.0f));
    CHECK(hot == doctest::Approx(16.0f).epsilon(1e-3));
}

TEST_CASE("volumes: the grid buffer holds each distinct grid once, 32-byte aligned")
{
    const std::shared_ptr<const assets::volume_asset> asset = ball();
    const rendering_engine::volume_proxy first = placed(asset, {10.0f, 0.0f, 0.0f});
    const rendering_engine::volume_proxy second = placed(asset, {20.0f, 0.0f, 0.0f});
    rendering_engine::volume_proxy hidden = placed(asset, {30.0f, 0.0f, 0.0f});
    hidden.active = false;
    const std::vector<const rendering_engine::volume_proxy*> volumes{&first, &second, &hidden};

    const rendering_engine::volume_grid_pack pack = rendering_engine::plan_volume_grids(volumes, std::size_t{1} << 30u);
    REQUIRE(pack.grids.size() == 2);
    CHECK(pack.grids[0] == asset->find("density"));
    CHECK(pack.grids[1] == asset->find("temperature"));
    CHECK(pack.offsets[0] == 0u);
    const std::size_t density_words = asset->find("density")->words.size();
    CHECK(pack.offsets[1] == (density_words + 7u) / 8u * 32u);
    CHECK(pack.words == pack.offsets[1] / 4u + asset->find("temperature")->words.size());
    CHECK(pack.dropped == 0);

    std::vector<std::uint32_t> words(pack.words, 0xdeadbeefu);
    rendering_engine::write_volume_grids(pack, words);
    const std::vector<std::uint32_t>& temperature = asset->find("temperature")->words;
    CHECK(std::memcmp(words.data() + pack.offsets[1] / 4u, temperature.data(), temperature.size() * 4u) == 0);
    // Any words between the two grids are zero.
    for (std::size_t word = density_words; word < pack.offsets[1] / 4u; ++word)
    {
        CHECK(words[word] == 0u);
    }

    // A limit that holds the density grid alone leaves the temperature out.
    const rendering_engine::volume_grid_pack tight =
        rendering_engine::plan_volume_grids(volumes, asset->find("density")->words.size() * 4u);
    CHECK(tight.grids.size() == 1);
    CHECK(tight.dropped == 1);
    CHECK(tight.offset_of(asset->find("temperature")) == rendering_engine::no_volume_grid);
}

TEST_CASE("volumes: a view marches the volumes it sees, nearest first, up to the most it takes")
{
    const std::shared_ptr<const assets::volume_asset> asset = ball();
    std::vector<rendering_engine::volume_proxy> proxies;
    // Twelve ahead of the view at growing distances, listed far to near,
    // and one behind it.
    for (int i = 12; i >= 1; --i)
    {
        proxies.push_back(placed(asset, {static_cast<float>(i) * 6.0f, -3.0f, -3.0f}));
    }
    proxies.push_back(placed(asset, {-20.0f, -3.0f, -3.0f}));
    proxies[11].settings.emission_strength = 3.0f;
    std::vector<const rendering_engine::volume_proxy*> volumes;
    for (const rendering_engine::volume_proxy& proxy : proxies)
    {
        volumes.push_back(&proxy);
    }
    const rendering_engine::volume_grid_pack pack = rendering_engine::plan_volume_grids(volumes, std::size_t{1} << 30u);

    std::vector<rendering_engine::gpu_volume> records;
    rendering_engine::pack_view_volumes(volumes, pack, view_along_x(), math::vec3{0.0f}, records);
    REQUIRE(records.size() == rendering_engine::max_view_volumes);
    // The nearest, the last listed ahead, first: its grids' world space at 6 m.
    const math::mat4 expected = math::inverse(proxies[11].world);
    CHECK(records[0].to_grid.data()[12] == doctest::Approx(expected.data()[12]));
    CHECK(records[0].to_grid.data()[12] == doctest::Approx(-6.0f));
    CHECK(records[1].to_grid.data()[12] == doctest::Approx(-12.0f));
    // Only an emitting volume names its temperature grid.
    CHECK(records[0].temperature_grid == pack.offset_of(asset->find("temperature")));
    CHECK(records[1].temperature_grid == rendering_engine::no_volume_grid);
    CHECK(records[0].albedo.w == doctest::Approx(3.0f));
    // The bounds and the shortest step, a voxel, in its grids' world space.
    CHECK(records[0].bounds_min.x == doctest::Approx(0.75f));
    CHECK(records[0].bounds_max.w == doctest::Approx(0.25f));
    for (const rendering_engine::gpu_volume& record : records)
    {
        CHECK(record.density_grid == 0u);
    }
}

TEST_CASE("volumes: a view marches the nearest fluid it sees, from its texture, as one more volume")
{
    rendering_engine::fluid_proxy near{};
    near.world = math::translate(math::mat4{1.0f}, math::vec3{10.0f, 0.0f, -2.0f});
    near.look.density_scale = 5.0f;
    near.look.emission_strength = 2.0f;
    near.simulation.ambient_temperature = 290.0f;
    rendering_engine::fluid_proxy far = near;
    far.world = math::translate(math::mat4{1.0f}, math::vec3{40.0f, 0.0f, -2.0f});
    far.look.emission_strength = 0.0f;
    rendering_engine::fluid_proxy behind = near;
    behind.world = math::translate(math::mat4{1.0f}, math::vec3{-30.0f, 0.0f, -2.0f});
    rendering_engine::gpu::texture near_texture{};
    near_texture.id = 7;
    rendering_engine::gpu::texture far_texture{};
    far_texture.id = 8;
    const std::vector<rendering_engine::fluid_frame_entry> fluids{
        {&far, far_texture}, {&behind, near_texture}, {&near, near_texture}};

    std::vector<rendering_engine::gpu_volume> records;
    CHECK(rendering_engine::append_view_fluid(fluids, view_along_x(), math::vec3{0.0f}, records) == 2);
    REQUIRE(records.size() == 1);
    const rendering_engine::gpu_volume& record = records[0];
    CHECK(record.density_grid == rendering_engine::fluid_volume_grid);
    CHECK(record.temperature_grid == rendering_engine::fluid_volume_grid);
    CHECK(record.to_grid.data()[12] == doctest::Approx(-10.0f));
    CHECK(record.bounds_min.w == doctest::Approx(5.0f));
    CHECK(record.bounds_min.x == doctest::Approx(rendering_engine::fluid_box_min(near.simulation).x));
    CHECK(record.bounds_max.z == doctest::Approx(rendering_engine::fluid_box_max(near.simulation).z));
    CHECK(record.temperature.y == doctest::Approx(290.0f));

    // A full list gives up its farthest record for the fluid.
    records.assign(rendering_engine::max_view_volumes, rendering_engine::gpu_volume{});
    CHECK(rendering_engine::append_view_fluid(fluids, view_along_x(), math::vec3{0.0f}, records) == 2);
    CHECK(records.size() == rendering_engine::max_view_volumes);
    CHECK(records.back().density_grid == rendering_engine::fluid_volume_grid);

    // None in view adds nothing.
    records.clear();
    const std::vector<rendering_engine::fluid_frame_entry> unseen{{&behind, near_texture}};
    CHECK(rendering_engine::append_view_fluid(unseen, view_along_x(), math::vec3{0.0f}, records) == -1);
    CHECK(records.empty());
}
