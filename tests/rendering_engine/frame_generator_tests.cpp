// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>

#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/passes/pass_list.hpp>
#include <rendering_engine/passes/post/copy_frame_generator.hpp>
#include <rendering_engine/passes/post/frame_generator.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace re = rendering_engine;

    re::camera_proxy_handle camera(uint32_t index)
    {
        re::camera_proxy_handle handle{};
        handle.index = index;
        handle.generation = 1;
        return handle;
    }

    // What a generator kept of frame 10, 1280x720, from camera 1.
    re::frame_generation_history last_frame()
    {
        return {true, 10, 1280, 720, camera(1)};
    }
} // namespace

TEST_CASE("frame generation: the frame after the one it kept generates from it")
{
    CHECK_FALSE(re::frame_generation_resets(last_frame(), 11, 1280, 720, camera(1), false));
}

TEST_CASE("frame generation: a first frame, a gap, a resize, another camera or a cut has nothing to generate from")
{
    CHECK(re::frame_generation_resets(re::frame_generation_history{}, 11, 1280, 720, camera(1), false));
    // The generator did not run on frame 11.
    CHECK(re::frame_generation_resets(last_frame(), 12, 1280, 720, camera(1), false));
    CHECK(re::frame_generation_resets(last_frame(), 11, 1920, 1080, camera(1), false));
    CHECK(re::frame_generation_resets(last_frame(), 11, 1280, 720, camera(2), false));
    CHECK(re::frame_generation_resets(last_frame(), 11, 1280, 720, camera(1), true));
}

TEST_CASE("frame generation: it runs when asked, with a generator, on a device that presents twice and has its needs")
{
    const re::frame_generation_selection runs = re::select_frame_generation(true, true, true, "");
    CHECK(runs.runs);
    CHECK(runs.fallback_reason.empty());

    // Not asked: nothing runs and nothing is said.
    const re::frame_generation_selection off = re::select_frame_generation(false, true, true, "");
    CHECK_FALSE(off.runs);
    CHECK(off.fallback_reason.empty());

    // Each missing piece says why.
    const re::frame_generation_selection no_generator = re::select_frame_generation(true, false, true, "");
    CHECK_FALSE(no_generator.runs);
    CHECK(no_generator.fallback_reason == "no frame generator is registered");
    const re::frame_generation_selection once = re::select_frame_generation(true, true, false, "");
    CHECK_FALSE(once.runs);
    CHECK(once.fallback_reason == "the device presents once a frame");
    const re::frame_generation_selection lacking =
        re::select_frame_generation(true, true, true, "the device has no compute");
    CHECK_FALSE(lacking.runs);
    CHECK(lacking.fallback_reason == "the device has no compute");
}

TEST_CASE("frame generation: its stage comes after the views' stages and before the UI")
{
    CHECK(re::render_stage::post < re::render_stage::generation);
    CHECK(re::render_stage::generation < re::render_stage::ui);
}

TEST_CASE("frame generation: the copy generator builds on a device that computes and names one that does not")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    re::gpu::backend::null::null_device device;
    device.set_runs_compute(true);
    // The null device holds the pipeline to what its kernel binds.
    re::copy_frame_generator generator{device};
    CHECK(std::string{generator.name()} == re::builtin_passes::frame_generation);
    CHECK(generator.device_problem(device).empty());

    device.set_runs_compute(false);
    CHECK(generator.device_problem(device) == "the device has no compute shaders");
}

TEST_CASE("frame generation runs with one view drawing the whole swapchain")
{
    CHECK(re::frame_generation_views_of(1, true) == re::frame_generation_views::whole);
    CHECK(re::frame_generation_views_of(0, false) == re::frame_generation_views::none_on_swapchain);
    CHECK(re::frame_generation_views_of(2, true) == re::frame_generation_views::several);
    CHECK(re::frame_generation_views_of(1, false) == re::frame_generation_views::part);
    CHECK(std::string(re::frame_generation_views_problem(re::frame_generation_views::whole)).empty());
    CHECK(std::string(re::frame_generation_views_problem(re::frame_generation_views::none_on_swapchain)) ==
          "with no view on the swapchain");
    CHECK(std::string(re::frame_generation_views_problem(re::frame_generation_views::several)) ==
          "with several views on the swapchain");
    CHECK(std::string(re::frame_generation_views_problem(re::frame_generation_views::part)) ==
          "whose one view draws part of the swapchain");
}
