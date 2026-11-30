// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <core/time.hpp>
#include <runtime/scheduler.hpp>

// The clock is never ticked here, so its frame delta stays 0 and the only fixed steps a frame runs are the ones
// a test puts in the accumulator itself; a quarter-second step keeps that arithmetic exact.

namespace
{
    struct scheduler_fixture
    {
        // Runs one frame with @p steps fixed steps, render extraction included.
        void run_frame(int steps = 0)
        {
            clock.accumulate(clock.fixed_delta_time() * steps);
            systems.run_frame();
            systems.run_render_extract();
        }

        // A system that appends @p name to the log when it runs.
        runtime::system_registration
        log_as(runtime::stage where, const std::string& name, runtime::system_options options = {})
        {
            return systems.add(where, name, [this, name](const runtime::frame_time&) { log.push_back(name); }, options);
        }

        core::time clock{0.25, 8};
        runtime::scheduler systems{clock};
        std::vector<std::string> log;
    };

    constexpr runtime::stage k_all_stages[] = {
        runtime::stage::input,
        runtime::stage::scripts_fixed,
        runtime::stage::physics,
        runtime::stage::post_physics,
        runtime::stage::update,
        runtime::stage::animation,
        runtime::stage::transform_propagation,
        runtime::stage::audio,
        runtime::stage::render_extract,
    };
} // namespace

TEST_CASE("scheduler: stages run in their fixed order, the fixed stage once per fixed step")
{
    scheduler_fixture fixture;
    std::vector<runtime::system_registration> registrations;
    // Added last stage first, so only the schedule can put them in order.
    for (auto it = std::rbegin(k_all_stages); it != std::rend(k_all_stages); ++it)
    {
        registrations.push_back(fixture.log_as(*it, runtime::stage_name(*it)));
    }

    fixture.run_frame(2);
    CHECK(fixture.systems.fixed_steps() == 2);
    CHECK(fixture.log == std::vector<std::string>{"input",
                                                  "scripts_fixed",
                                                  "physics",
                                                  "post_physics",
                                                  "scripts_fixed",
                                                  "physics",
                                                  "post_physics",
                                                  "update",
                                                  "animation",
                                                  "transform_propagation",
                                                  "audio",
                                                  "render_extract"});

    // A frame with no whole step in the accumulator skips the fixed stage.
    fixture.log.clear();
    fixture.run_frame(0);
    CHECK(fixture.systems.fixed_steps() == 0);
    CHECK(fixture.log ==
          std::vector<std::string>{"input", "update", "animation", "transform_propagation", "audio", "render_extract"});

    // run_frame alone stops before the render extraction.
    fixture.log.clear();
    fixture.systems.run_frame();
    CHECK(fixture.log == std::vector<std::string>{"input", "update", "animation", "transform_propagation", "audio"});
}

TEST_CASE("scheduler: stage names and the fixed-stage predicate")
{
    CHECK(std::string{runtime::stage_name(runtime::stage::transform_propagation)} == "transform_propagation");
    CHECK(runtime::is_fixed_stage(runtime::stage::scripts_fixed));
    CHECK(runtime::is_fixed_stage(runtime::stage::physics));
    CHECK(runtime::is_fixed_stage(runtime::stage::post_physics));
    CHECK_FALSE(runtime::is_fixed_stage(runtime::stage::input));
    CHECK_FALSE(runtime::is_fixed_stage(runtime::stage::update));
    CHECK_FALSE(runtime::is_fixed_stage(runtime::stage::render_extract));
}

TEST_CASE("scheduler: within a stage systems run by order, then in the order they were added")
{
    scheduler_fixture fixture;
    const auto late = fixture.log_as(runtime::stage::update, "late", {.order = 5});
    const auto early = fixture.log_as(runtime::stage::update, "early", {.order = -5});
    const auto first_default = fixture.log_as(runtime::stage::update, "default 1");
    const auto second_default = fixture.log_as(runtime::stage::update, "default 2");
    const auto later_late = fixture.log_as(runtime::stage::update, "late 2", {.order = 5});
    const auto engine_like = fixture.log_as(runtime::stage::update, "scene_update", {.order = 0});

    fixture.run_frame();
    CHECK(fixture.log == std::vector<std::string>{"early", "default 1", "default 2", "scene_update", "late", "late 2"});
}

TEST_CASE("scheduler: systems see the step length in a fixed stage and the frame's figures elsewhere")
{
    scheduler_fixture fixture;
    std::vector<runtime::frame_time> fixed;
    std::optional<runtime::frame_time> update;
    const auto fixed_system = fixture.systems.add(
        runtime::stage::physics, "fixed", [&](const runtime::frame_time& time) { fixed.push_back(time); });
    const auto update_system =
        fixture.systems.add(runtime::stage::update, "update", [&](const runtime::frame_time& time) { update = time; });

    // Three and a half steps: three run, half a step is left over for the interpolation.
    fixture.clock.accumulate(0.875);
    fixture.systems.run_frame();

    REQUIRE(fixed.size() == 3);
    for (const runtime::frame_time& step : fixed)
    {
        CHECK(step.delta == 0.25);
        CHECK(step.time_scale == 1.0);
    }
    REQUIRE(update.has_value());
    CHECK(update->delta == fixture.clock.delta_time());
    CHECK(update->time_scale == 1.0);
    CHECK(update->alpha == doctest::Approx(0.5));
}

TEST_CASE("scheduler: dropping the registration removes the system")
{
    scheduler_fixture fixture;
    auto kept = fixture.log_as(runtime::stage::update, "kept");
    auto dropped = fixture.log_as(runtime::stage::update, "dropped");
    CHECK(static_cast<bool>(dropped));

    dropped.reset();
    CHECK_FALSE(static_cast<bool>(dropped));
    fixture.run_frame();
    CHECK(fixture.log == std::vector<std::string>{"kept"});

    // Moving a registration moves the system's lifetime with it.
    fixture.log.clear();
    {
        runtime::system_registration moved = std::move(kept);
        fixture.run_frame();
    }
    fixture.run_frame();
    CHECK(fixture.log == std::vector<std::string>{"kept"});
}

TEST_CASE("scheduler: a system removed while its stage runs is not run again")
{
    scheduler_fixture fixture;
    runtime::system_registration self;
    runtime::system_registration victim;
    int self_runs = 0;

    self = fixture.systems.add(runtime::stage::scripts_fixed,
                               "self",
                               [&](const runtime::frame_time&)
                               {
                                   ++self_runs;
                                   fixture.log.push_back("self");
                                   // Removes itself and the system after it in the same stage.
                                   self.reset();
                                   victim.reset();
                               });
    victim = fixture.log_as(runtime::stage::scripts_fixed, "victim");
    const auto after = fixture.log_as(runtime::stage::scripts_fixed, "after");

    // Three steps: the removal takes effect in the step that made it, and holds for the rest of the frame.
    fixture.run_frame(3);
    CHECK(self_runs == 1);
    CHECK(fixture.log == std::vector<std::string>{"self", "after", "after", "after"});
}

TEST_CASE("scheduler: a system added while a stage runs joins once that run returns")
{
    scheduler_fixture fixture;
    std::vector<runtime::system_registration> added;
    const auto adder = fixture.systems.add(
        runtime::stage::scripts_fixed,
        "adder",
        [&](const runtime::frame_time&)
        {
            fixture.log.push_back("adder");
            if (added.empty())
            {
                added.push_back(fixture.log_as(runtime::stage::scripts_fixed, "added", {.order = -1}));
                added.push_back(fixture.log_as(runtime::stage::update, "added update"));
            }
        });

    // The step that added it does not run it; the next step and the frame's update do, in their places.
    fixture.run_frame(2);
    CHECK(fixture.log == std::vector<std::string>{"adder", "added", "adder", "added update"});
}

TEST_CASE("scheduler: while paused only the systems marked while_paused run")
{
    scheduler_fixture fixture;
    std::vector<double> scales;
    const auto game_fixed = fixture.log_as(runtime::stage::scripts_fixed, "game fixed");
    const auto game_update = fixture.log_as(runtime::stage::update, "game update");
    const auto tool_input = fixture.log_as(runtime::stage::input, "tool input", {.while_paused = true});
    const auto tool_render = fixture.log_as(runtime::stage::render_extract, "tool render", {.while_paused = true});
    const auto watcher =
        fixture.systems.add(runtime::stage::update,
                            "watcher",
                            [&](const runtime::frame_time& time) { scales.push_back(time.time_scale); },
                            {.while_paused = true});

    fixture.clock.set_paused(true);
    fixture.run_frame(1);
    CHECK(fixture.log == std::vector<std::string>{"tool input", "tool render"});
    CHECK(scales == std::vector<double>{0.0});

    fixture.log.clear();
    fixture.clock.set_paused(false);
    fixture.run_frame(1);
    CHECK(fixture.log == std::vector<std::string>{"tool input", "game fixed", "game update", "tool render"});
    CHECK(scales == std::vector<double>{0.0, 1.0});
}

TEST_CASE("scheduler: a scale set during a frame applies from the next frame")
{
    scheduler_fixture fixture;
    std::vector<double> scales;
    const auto pauser = fixture.systems.add(runtime::stage::input,
                                            "pauser",
                                            [&](const runtime::frame_time& time)
                                            {
                                                scales.push_back(time.time_scale);
                                                fixture.clock.set_paused(true);
                                            },
                                            {.while_paused = true});
    const auto game = fixture.log_as(runtime::stage::update, "game");

    fixture.run_frame();
    CHECK(fixture.log == std::vector<std::string>{"game"});
    fixture.run_frame();
    CHECK(fixture.log == std::vector<std::string>{"game"});
    CHECK(scales == std::vector<double>{1.0, 0.0});
}

TEST_CASE("scheduler: timings list every system in stage order with the runs of the latest frame")
{
    scheduler_fixture fixture;
    const auto update = fixture.log_as(runtime::stage::update, "update system");
    const auto fixed = fixture.log_as(runtime::stage::physics, "fixed system");
    const auto input = fixture.log_as(runtime::stage::input, "input system");

    fixture.run_frame(3);
    // A frame's figures are published when the next frame starts.
    fixture.run_frame(0);

    const std::vector<runtime::system_timing>& timings = fixture.systems.system_timings();
    REQUIRE(timings.size() == 3);
    CHECK(timings[0].name == "input system");
    CHECK(timings[1].name == "fixed system");
    CHECK(timings[2].name == "update system");
    CHECK(timings[0].runs == 1);
    CHECK(timings[1].runs == 3);
    CHECK(timings[1].where == runtime::stage::physics);
    CHECK(timings[2].runs == 1);
    CHECK(fixture.systems.stage_timings()[static_cast<std::size_t>(runtime::stage::physics)].runs == 3);
}

TEST_CASE("scheduler: an empty function is not added, and a registration may outlive its scheduler")
{
    std::optional<runtime::system_registration> survivor;
    {
        core::time clock;
        runtime::scheduler systems{clock};
        const runtime::system_registration empty = systems.add(runtime::stage::update, "empty", {});
        CHECK_FALSE(static_cast<bool>(empty));
        survivor = systems.add(runtime::stage::update, "survivor", [](const runtime::frame_time&) {});
        CHECK(static_cast<bool>(*survivor));
    }
    survivor->reset();
    CHECK_FALSE(static_cast<bool>(*survivor));
}
