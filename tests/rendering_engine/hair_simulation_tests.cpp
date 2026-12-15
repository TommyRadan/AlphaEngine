// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <bit>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <assets/strands.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/hair/hair_simulation.hpp>
#include <rendering_engine/hair/hair_simulator.hpp>
#include <rendering_engine/render_world.hpp>

namespace
{
    namespace math = core::math;
    namespace re = rendering_engine;

    // Strands rising 0.4 m along +x from roots along y, of five points each.
    assets::strand_set row_of_strands(int count, int points = 5)
    {
        assets::strand_set strands;
        for (int s = 0; s < count; ++s)
        {
            std::vector<math::vec3> strand;
            for (int k = 0; k < points; ++k)
            {
                strand.push_back({0.1f * static_cast<float>(k) * 4.0f / static_cast<float>(points - 1),
                                  0.05f * static_cast<float>(s),
                                  0.0f});
            }
            strands.add(strand);
        }
        return strands;
    }

    std::vector<math::mat4> frames_at(std::size_t count, const math::vec3& at)
    {
        return std::vector<math::mat4>(count, math::translate(at));
    }

    bool near(const math::vec3& a, const math::vec3& b, float tolerance = 1e-5f)
    {
        return math::distance(a, b) <= tolerance;
    }
} // namespace

TEST_CASE("hair simulation: guides hang from their roots under gravity, never stretching")
{
    const assets::strand_set guides = row_of_strands(3);
    const std::vector<math::mat4> frames = frames_at(3, {1.0f, 2.0f, 3.0f});
    re::hair_simulation_settings settings;
    settings.root_stiffness = 0.0f;
    settings.tip_stiffness = 0.0f;
    re::hair_guide_state state;
    for (int step = 0; step < 600; ++step)
    {
        re::step_hair(guides, frames, settings, state);
    }
    for (std::size_t g = 0; g < guides.count(); ++g)
    {
        const uint32_t first = guides.offsets[g];
        CHECK(near(state.positions[first], re::hair_frame_point(frames[g], guides.points[first])));
        for (uint32_t p = first + 1; p < guides.offsets[g + 1]; ++p)
        {
            CHECK(math::distance(state.positions[p], state.positions[p - 1]) ==
                  doctest::Approx(math::distance(guides.points[p], guides.points[p - 1])).epsilon(1e-4));
        }
        // Damped, it comes to hang straight down.
        const math::vec3 tip = state.positions[guides.offsets[g + 1] - 1];
        CHECK(tip.z == doctest::Approx(3.0f - 0.4f).epsilon(1e-2));
        CHECK(std::abs(tip.x - 1.0f) < 0.02f);
    }
}

TEST_CASE("hair simulation: a stiff strand keeps its rest shape and follows its frame as it turns")
{
    const assets::strand_set guides = row_of_strands(1);
    re::hair_simulation_settings settings;
    settings.root_stiffness = 1.0f;
    settings.tip_stiffness = 1.0f;
    re::hair_guide_state state;
    std::vector<math::mat4> frames = frames_at(1, {0.0f, 0.0f, 0.0f});
    re::step_hair(guides, frames, settings, state);
    for (std::size_t p = 0; p < guides.points.size(); ++p)
    {
        CHECK(near(state.positions[p], guides.points[p]));
    }
    // Turned a quarter about z, the strand points along +y.
    frames[0] = math::rotate(1.5707964f, math::vec3{0.0f, 0.0f, 1.0f});
    re::step_hair(guides, frames, settings, state);
    CHECK(near(state.positions.back(), {0.0f, 0.4f, 0.0f}, 1e-4f));

    // Soft, the tip lags behind the turn and the root does not.
    re::hair_simulation_settings soft = settings;
    soft.root_stiffness = 0.2f;
    soft.tip_stiffness = 0.02f;
    soft.gravity = {0.0f, 0.0f, 0.0f};
    re::hair_guide_state lagging;
    frames[0] = math::mat4{};
    re::reset_hair(guides, frames, lagging);
    frames[0] = math::rotate(1.5707964f, math::vec3{0.0f, 0.0f, 1.0f});
    re::step_hair(guides, frames, soft, lagging);
    CHECK(near(lagging.positions.front(), {0.0f, 0.0f, 0.0f}));
    CHECK(lagging.positions.back().x > 0.2f);
}

TEST_CASE("hair simulation: a strand falling onto a capsule stays outside it")
{
    const assets::strand_set guides = row_of_strands(1, 9);
    const std::vector<math::mat4> frames = frames_at(1, {0.0f, 0.0f, 0.0f});
    re::hair_simulation_settings settings;
    settings.root_stiffness = 0.0f;
    settings.tip_stiffness = 0.0f;
    settings.capsule_count = 1;
    settings.capsules[0] = {{0.25f, -1.0f, -0.15f}, {0.25f, 1.0f, -0.15f}, 0.1f};
    re::hair_guide_state state;
    for (int step = 0; step < 400; ++step)
    {
        re::step_hair(guides, frames, settings, state);
    }
    for (const math::vec3& point : state.positions)
    {
        const math::vec3 nearest{0.25f, point.y, -0.15f};
        CHECK(math::distance(point, nearest) >= 0.1f - 1e-4f);
    }
    // The strand drapes over the bar: it comes down past it beyond its far side.
    CHECK(state.positions.back().z < -0.15f);
}

TEST_CASE("hair simulation: render strands follow their guides by weight, and a guide's strand is the guide")
{
    assets::strand_set render = row_of_strands(5);
    assets::strand_asset asset = assets::make_strand_asset(render, 2);
    REQUIRE(asset.guide_strands.size() == 2);
    const std::vector<math::mat4> frames = frames_at(2, {0.0f, 0.0f, 1.0f});
    std::vector<math::vec3> out(asset.render.points.size());

    // At rest, every render strand is its rest shape through the frame.
    re::hair_guide_state state;
    re::reset_hair(asset.guides, frames, state);
    re::interpolate_hair(asset, frames, state, out);
    for (std::size_t p = 0; p < out.size(); ++p)
    {
        CHECK(near(out[p], asset.render.points[p] + math::vec3{0.0f, 0.0f, 1.0f}));
    }

    // Each guide moved: a guide's own strand moves with it, the one between
    // them by the blend of their moves.
    for (std::size_t g = 0; g < 2; ++g)
    {
        for (uint32_t p = asset.guides.offsets[g] + 1; p < asset.guides.offsets[g + 1]; ++p)
        {
            state.positions[p] = state.positions[p] + math::vec3{0.0f, 0.0f, g == 0 ? -0.1f : -0.3f};
        }
    }
    re::interpolate_hair(asset, frames, state, out);
    for (std::size_t g = 0; g < 2; ++g)
    {
        const uint32_t strand = asset.guide_strands[g];
        const std::size_t tip = asset.render.offsets[strand + 1] - 1;
        CHECK(out[tip].z == doctest::Approx(asset.render.points[tip].z + 1.0f + (g == 0 ? -0.1f : -0.3f)));
        CHECK(out[asset.render.offsets[strand]].z == doctest::Approx(1.0f));
    }
    const std::size_t middle_tip = asset.render.offsets[3] - 1;
    const assets::strand_guide_weights& weights = asset.interpolation[2];
    float expected = 0.0f;
    for (std::size_t slot = 0; slot < 3; ++slot)
    {
        expected += weights.weights[slot] *
                    (asset.guide_strands[weights.guides[slot]] == asset.guide_strands[0] ? -0.1f : -0.3f);
    }
    CHECK(out[middle_tip].z == doctest::Approx(1.0f + expected));
    CHECK(expected < -0.1f);
    CHECK(expected > -0.3f);
}

TEST_CASE("hair simulation: between steps the render strands ride with their roots, keeping their shape")
{
    assets::strand_asset asset = assets::make_strand_asset(row_of_strands(3), 3);
    std::vector<math::mat4> frames = frames_at(3, {0.0f, 0.0f, 0.0f});
    re::hair_simulation_settings settings;
    settings.root_stiffness = 0.0f;
    settings.tip_stiffness = 0.0f;
    re::hair_guide_state state;
    for (int step = 0; step < 30; ++step)
    {
        re::step_hair(asset.guides, frames, settings, state);
    }
    std::vector<math::vec3> stepped(asset.render.points.size());
    re::interpolate_hair(asset, frames, state, stepped);

    // The head moves and turns with no step run: every point moves as the
    // frame does, the roots onto the frame's roots.
    const math::mat4 moved =
        math::translate(math::vec3{2.0f, 0.0f, 1.0f}) * math::rotate(0.5f, math::vec3{0.0f, 0.0f, 1.0f});
    frames.assign(3, moved);
    std::vector<math::vec3> carried(asset.render.points.size());
    re::interpolate_hair(asset, frames, state, carried);
    for (std::size_t s = 0; s < asset.render.count(); ++s)
    {
        const std::size_t root = asset.render.offsets[s];
        CHECK(near(carried[root], re::hair_frame_point(moved, asset.render.points[root]), 1e-4f));
        for (std::size_t p = root; p < asset.render.offsets[s + 1]; ++p)
        {
            CHECK(near(carried[p], re::hair_frame_point(moved, stepped[p]), 1e-4f));
        }
    }
}

TEST_CASE("hair simulation: between steps the guides the cards are drawn over ride with their roots")
{
    assets::strand_asset asset = assets::make_strand_asset(row_of_strands(3), 3);
    std::vector<math::mat4> frames = frames_at(3, {0.0f, 0.0f, 0.0f});
    re::hair_guide_state state;
    std::vector<math::vec3> carried(asset.guides.points.size());
    // Before any step, the guides are at rest through their frames.
    re::carry_hair_guides(asset.guides, frames, state, carried);
    for (std::size_t p = 0; p < carried.size(); ++p)
    {
        CHECK(near(carried[p], asset.guides.points[p]));
    }
    re::hair_simulation_settings settings;
    for (int step = 0; step < 20; ++step)
    {
        re::step_hair(asset.guides, frames, settings, state);
    }
    // At the frames of the last step they are where it left them.
    re::carry_hair_guides(asset.guides, frames, state, carried);
    for (std::size_t p = 0; p < carried.size(); ++p)
    {
        CHECK(near(carried[p], state.positions[p], 1e-5f));
    }
    // The root moves and turns with no step run: every point moves as the frame does.
    const math::mat4 moved =
        math::translate(math::vec3{-1.0f, 3.0f, 0.5f}) * math::rotate(1.1f, math::vec3{0.0f, 0.0f, 1.0f});
    frames.assign(3, moved);
    re::carry_hair_guides(asset.guides, frames, state, carried);
    for (std::size_t p = 0; p < carried.size(); ++p)
    {
        CHECK(near(carried[p], re::hair_frame_point(moved, state.positions[p]), 1e-4f));
    }
}

TEST_CASE("hair simulation: the packed buffers hold the rest lengths, shares, strands and weights")
{
    assets::strand_asset asset = assets::make_strand_asset(row_of_strands(4, 3), 2);
    const re::packed_hair packed = re::pack_hair(asset);
    REQUIRE(packed.guide_rest.size() == asset.guides.points.size());
    CHECK(packed.guide_offsets == std::vector<uint32_t>(asset.guides.offsets.begin(), asset.guides.offsets.end()));
    CHECK(packed.guide_rest[0].w == 0.0f);
    CHECK(packed.guide_rest[1].w == doctest::Approx(0.2f));
    REQUIRE(packed.render_rest.size() == 12);
    CHECK(packed.render_rest[1].w == doctest::Approx(0.5f));
    CHECK(packed.render_rest[2].w == doctest::Approx(1.0f));
    CHECK(packed.render_point_strands[7] == 2);
    REQUIRE(packed.render_weights.size() == 4);
    float sum = 0.0f;
    for (std::size_t slot = 0; slot < 3; ++slot)
    {
        sum += std::bit_cast<float>(packed.render_weights[1][4 + slot]);
    }
    CHECK(sum == doctest::Approx(1.0f));

    re::hair_simulation_settings settings;
    settings.wind = {1.0f, 0.0f, 0.0f};
    settings.capsule_count = 1;
    settings.capsules[0] = {{1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 6.0f}, 0.5f};
    const re::gpu_hair_params params = re::pack_hair_params(settings, asset);
    CHECK(params.acceleration.x == 1.0f);
    CHECK(params.acceleration.z == doctest::Approx(-9.81f));
    CHECK(params.acceleration.w == doctest::Approx(1.0f / 60.0f));
    CHECK(params.motion.w == 1.0f);
    CHECK(params.counts[0] == 2);
    CHECK(params.counts[1] == 4);
    CHECK(params.counts[2] == 12);
    CHECK(params.capsules[0].w == 0.5f);
    CHECK(params.capsules[1].z == 6.0f);
}

TEST_CASE("hair simulation: the simulator's kernels are made against their layout and each frame dispatches its steps")
{
    re::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    re::hair_simulator simulator{device};
    for (const std::string& error : device.pipeline_errors())
    {
        FAIL_CHECK(error);
    }
    REQUIRE(simulator.supported());

    re::render_world world;
    re::hair_proxy proxy;
    proxy.strands = std::make_shared<const assets::strand_asset>(assets::make_strand_asset(row_of_strands(6), 3));
    proxy.frames = frames_at(3, {0.0f, 0.0f, 0.0f});
    proxy.steps = 2;
    const re::hair_proxy_handle handle = world.create_hair(proxy);

    auto encoder = device.create_command_encoder();
    const std::size_t before = device.dispatch_count();
    simulator.update(world, *encoder);
    device.submit(std::move(encoder));
    // Two steps, the first putting the guides at rest, the render strands and the cards' guides.
    CHECK(device.dispatch_count() - before == 4);
    REQUIRE(simulator.frame().size() == 1);
    CHECK(simulator.frame()[0].point_count == 30);
    CHECK(simulator.frame()[0].strand_count == 6);
    CHECK(simulator.frame()[0].points.valid());

    // More steps than a frame runs are dropped; with none due, only the strands and the guides are carried.
    world.hair(handle)->steps = 9;
    encoder = device.create_command_encoder();
    const std::size_t again = device.dispatch_count();
    simulator.update(world, *encoder);
    device.submit(std::move(encoder));
    CHECK(device.dispatch_count() - again == re::max_hair_steps_per_frame + 2);
    world.hair(handle)->steps = 0;
    encoder = device.create_command_encoder();
    const std::size_t idle = device.dispatch_count();
    simulator.update(world, *encoder);
    device.submit(std::move(encoder));
    CHECK(device.dispatch_count() - idle == 2);

    // A move of the render origin puts the guides back at rest, as a reset does.
    const std::uint64_t resets = simulator.resets_run();
    world.set_render_origin(core::math::dvec3{2048.0, 0.0, 0.0});
    encoder = device.create_command_encoder();
    simulator.update(world, *encoder);
    device.submit(std::move(encoder));
    CHECK(simulator.resets_run() == resets + 1);
    encoder = device.create_command_encoder();
    simulator.update(world, *encoder);
    device.submit(std::move(encoder));
    CHECK(simulator.resets_run() == resets + 1);

    // A hair that is not drawn is let go.
    world.hair(handle)->enabled = false;
    encoder = device.create_command_encoder();
    simulator.update(world, *encoder);
    device.submit(std::move(encoder));
    CHECK(simulator.frame().empty());
}

TEST_CASE("hair simulation: a hair of one or two guides, whose buffers are smaller than a binding's least, is stepped")
{
    re::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    re::hair_simulator simulator{device};
    REQUIRE(simulator.supported());
    re::render_world world;
    for (std::size_t guides : {1u, 2u})
    {
        re::hair_proxy proxy;
        proxy.strands =
            std::make_shared<const assets::strand_asset>(assets::make_strand_asset(row_of_strands(2, 2), guides));
        proxy.frames = frames_at(guides, {0.0f, 0.0f, 0.0f});
        proxy.steps = 1;
        world.create_hair(proxy);
    }
    auto encoder = device.create_command_encoder();
    const std::size_t before = device.dispatch_count();
    simulator.update(world, *encoder);
    device.submit(std::move(encoder));
    REQUIRE(simulator.frame().size() == 2);
    CHECK(device.dispatch_count() - before == 6);
    for (const re::hair_frame_entry& entry : simulator.frame())
    {
        CHECK(entry.points.valid());
        CHECK(entry.offsets.valid());
        CHECK(entry.point_count == 4);
    }
    // The render offsets of two strands, three words, less than a binding's
    // least, are what their buffer starts with.
    std::array<uint32_t, 3> offsets{};
    device.read_buffer(simulator.frame()[0].offsets, offsets.data(), sizeof(offsets));
    CHECK(offsets == std::array<uint32_t, 3>{0, 2, 4});
}
