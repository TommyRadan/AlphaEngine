// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <thread>

#include <core/time.hpp>

// Every step length below is a power of two, so the accumulator's sums and differences are exact and the step
// counts cannot drift with rounding.

namespace
{
    // Constructs a clock; a function call so the assertion macros see an expression, not a declaration.
    core::time make_clock(double fixed_delta_time, int max_steps_per_frame = 5)
    {
        return core::time{fixed_delta_time, max_steps_per_frame};
    }

    int drain(core::time& clock)
    {
        int steps = 0;
        while (clock.next_fixed_step())
        {
            ++steps;
        }
        return steps;
    }
} // namespace

TEST_CASE("time: the constructor rejects a step that is not positive and a step cap below one")
{
    CHECK_THROWS_AS(make_clock(0.0), std::invalid_argument);
    CHECK_THROWS_AS(make_clock(-1.0), std::invalid_argument);
    CHECK_THROWS_AS(make_clock(std::numeric_limits<double>::quiet_NaN()), std::invalid_argument);
    CHECK_THROWS_AS(make_clock(0.25, 0), std::invalid_argument);
    CHECK_NOTHROW(make_clock(0.25, 1));
}

TEST_CASE("time: the first tick reports a zero delta and counts the frame")
{
    core::time clock;
    CHECK(clock.frame_count() == 0);
    clock.perform_tick();
    CHECK(clock.frame_count() == 1);
    CHECK(clock.delta_time() == 0.0);
    CHECK(clock.unscaled_delta_time() == 0.0);
    clock.perform_tick();
    CHECK(clock.frame_count() == 2);
    CHECK(clock.unscaled_delta_time() >= 0.0);
    CHECK(clock.total_time() >= clock.unscaled_delta_time());
}

TEST_CASE("time: next_fixed_step drains whole steps and keeps the remainder")
{
    core::time clock{0.25, 8};
    CHECK(clock.fixed_delta_time() == 0.25);
    CHECK_FALSE(clock.next_fixed_step());

    clock.accumulate(0.625);
    CHECK(drain(clock) == 2);
    CHECK(clock.interpolation_alpha() == doctest::Approx(0.5));

    // The remainder carries into the next frame.
    clock.accumulate(0.125);
    CHECK(drain(clock) == 1);
    CHECK(clock.interpolation_alpha() == 0.0);

    // Less than a step runs nothing but advances the alpha.
    clock.accumulate(0.0625);
    CHECK(drain(clock) == 0);
    CHECK(clock.interpolation_alpha() == doctest::Approx(0.25));
}

TEST_CASE("time: the accumulator is clamped to max_steps_per_frame steps")
{
    core::time clock{0.25, 3};
    clock.accumulate(10.0);
    CHECK(drain(clock) == 3);
    CHECK(clock.interpolation_alpha() == 0.0);

    // The clamp applies to the running total, not just to one frame's delta.
    clock.accumulate(0.5);
    clock.accumulate(0.5);
    CHECK(drain(clock) == 3);
}

TEST_CASE("time: fixed_time adds up the steps drained, not the time that passed")
{
    core::time clock{0.25, 3};
    CHECK(clock.fixed_time() == 0.0);
    clock.accumulate(0.625);
    CHECK(drain(clock) == 2);
    CHECK(clock.fixed_time() == 0.5);

    // A frame longer than the steps it may run drops the rest, which the steps never cover.
    clock.accumulate(10.0);
    CHECK(drain(clock) == 3);
    CHECK(clock.fixed_time() == 1.25);
}

TEST_CASE("time: set_time_scale clamps to [0, max_time_scale] and ignores NaN")
{
    core::time clock;
    CHECK(clock.time_scale() == 1.0);
    CHECK_FALSE(clock.is_paused());

    clock.set_time_scale(0.5);
    CHECK(clock.time_scale() == 0.5);

    clock.set_time_scale(-2.0);
    CHECK(clock.time_scale() == 0.0);
    CHECK(clock.is_paused());

    clock.set_time_scale(1.0e6);
    CHECK(clock.time_scale() == core::time::max_time_scale);

    clock.set_time_scale(std::numeric_limits<double>::quiet_NaN());
    CHECK(clock.time_scale() == core::time::max_time_scale);
}

TEST_CASE("time: pausing stops the scaled delta and resuming restores the last positive scale")
{
    core::time clock;
    clock.set_time_scale(2.0);
    clock.set_paused(true);
    CHECK(clock.is_paused());
    CHECK(clock.time_scale() == 0.0);

    // A paused clock reports no game time, whatever the real time.
    clock.perform_tick();
    clock.perform_tick();
    CHECK(clock.delta_time() == 0.0);

    // Pausing twice changes nothing; resuming returns to the scale it ran at.
    clock.set_paused(true);
    clock.set_paused(false);
    CHECK(clock.time_scale() == 2.0);
    CHECK_FALSE(clock.is_paused());

    // Resuming a running clock changes nothing either.
    clock.set_time_scale(0.5);
    clock.set_paused(false);
    CHECK(clock.time_scale() == 0.5);

    // A scale of 0 is a pause, and resuming from it returns to the last positive scale.
    clock.set_time_scale(0.0);
    CHECK(clock.is_paused());
    clock.set_paused(false);
    CHECK(clock.time_scale() == 0.5);
}

TEST_CASE("time: a step on a paused clock advances one tick by exactly one fixed step, then stays paused")
{
    core::time clock{0.25};
    clock.perform_tick();
    clock.set_paused(true);

    // Stepping a running clock does nothing.
    clock.set_paused(false);
    clock.step();
    clock.set_paused(true);
    clock.perform_tick();
    CHECK_FALSE(clock.is_stepping());
    CHECK(clock.delta_time() == 0.0);

    clock.step();
    clock.step();
    clock.perform_tick();
    CHECK(clock.is_stepping());
    CHECK(clock.is_paused());
    CHECK(clock.time_scale() == 1.0);
    CHECK(clock.delta_time() == 0.25);
    clock.accumulate(clock.delta_time());
    CHECK(clock.next_fixed_step());
    CHECK_FALSE(clock.next_fixed_step());

    clock.perform_tick();
    CHECK_FALSE(clock.is_stepping());
    CHECK(clock.time_scale() == 0.0);
    CHECK(clock.delta_time() == 0.0);
}

TEST_CASE("time: the scaled delta is the real delta times the scale in effect at the tick")
{
    core::time clock;
    clock.perform_tick();
    clock.set_time_scale(0.5);
    clock.perform_tick();
    CHECK(clock.delta_time() == doctest::Approx(clock.unscaled_delta_time() * 0.5));
    clock.set_time_scale(4.0);
    // The new scale applies from the next tick, not to the delta already measured.
    CHECK(clock.delta_time() == doctest::Approx(clock.unscaled_delta_time() * 0.5));
    clock.perform_tick();
    CHECK(clock.delta_time() == doctest::Approx(clock.unscaled_delta_time() * 4.0));
}

TEST_CASE("time: a fixed frame time makes every tick after the first advance the clock by exactly that step")
{
    core::time clock = make_clock(0.25);
    clock.set_fixed_frame_time(0.125);
    CHECK(clock.fixed_frame_time() == 0.125);

    clock.perform_tick();
    CHECK(clock.total_time() == 0.0);
    CHECK(clock.unscaled_delta_time() == 0.0);

    for (int tick = 0; tick < 4; ++tick)
    {
        clock.perform_tick();
    }
    CHECK(clock.unscaled_delta_time() == 0.125);
    CHECK(clock.delta_time() == 0.125);
    CHECK(clock.total_time() == 0.5);

    clock.set_time_scale(0.5);
    clock.perform_tick();
    CHECK(clock.unscaled_delta_time() == 0.125);
    CHECK(clock.delta_time() == 0.0625);
    CHECK(clock.total_time() == 0.625);
}

TEST_CASE("time: a zero, negative or NaN fixed frame time restores real time")
{
    core::time clock = make_clock(0.25);
    clock.set_fixed_frame_time(0.5);
    clock.set_fixed_frame_time(0.0);
    CHECK(clock.fixed_frame_time() == 0.0);
    clock.set_fixed_frame_time(0.5);
    clock.set_fixed_frame_time(-1.0);
    CHECK(clock.fixed_frame_time() == 0.0);
    clock.set_fixed_frame_time(0.5);
    clock.set_fixed_frame_time(std::numeric_limits<double>::quiet_NaN());
    CHECK(clock.fixed_frame_time() == 0.0);
}

TEST_CASE("time: a tick after a stall reports at most the maximum delta")
{
    core::time clock;
    CHECK(clock.max_delta_time() == core::time::default_max_delta_time);

    // A sixteenth of a second, exact in binary; the stall below is longer than three of them.
    constexpr double max_delta = 1.0 / 16.0;
    clock.set_max_delta_time(max_delta);
    CHECK(clock.max_delta_time() == max_delta);
    clock.set_time_scale(2.0);

    clock.perform_tick();
    std::this_thread::sleep_for(std::chrono::milliseconds{200});
    clock.perform_tick();
    CHECK(clock.unscaled_delta_time() == max_delta);
    CHECK(clock.delta_time() == 2.0 * max_delta);
    // The FPS reading still follows the measured frame time.
    CHECK(clock.current_fps() < 1.0f / static_cast<float>(max_delta));
}

TEST_CASE("time: set_max_delta_time ignores a maximum that is not positive")
{
    core::time clock;
    clock.set_max_delta_time(0.5);
    clock.set_max_delta_time(0.0);
    clock.set_max_delta_time(-1.0);
    clock.set_max_delta_time(std::numeric_limits<double>::quiet_NaN());
    CHECK(clock.max_delta_time() == 0.5);
}

TEST_CASE("time: a fixed frame time longer than the maximum delta is not clamped")
{
    core::time clock = make_clock(0.25);
    clock.set_max_delta_time(0.25);
    clock.set_fixed_frame_time(0.5);

    clock.perform_tick();
    clock.perform_tick();
    clock.perform_tick();
    CHECK(clock.unscaled_delta_time() == 0.5);
    CHECK(clock.total_time() == 1.0);
}

TEST_CASE("time: a suspended clock stops game time and resumes with one bounded step")
{
    core::time clock;
    constexpr double max_delta = 1.0 / 16.0;
    clock.set_max_delta_time(max_delta);
    clock.set_time_scale(2.0);
    clock.perform_tick();

    clock.set_suspended(true);
    CHECK(clock.is_suspended());
    CHECK(clock.is_paused());
    CHECK(clock.time_scale() == 0.0);
    // A step does nothing while suspended.
    clock.step();
    std::this_thread::sleep_for(std::chrono::milliseconds{20});
    clock.perform_tick();
    CHECK(clock.delta_time() == 0.0);
    CHECK_FALSE(clock.is_stepping());

    // Suspended for longer than the maximum, the first tick back is bounded by it, at the scale set before.
    std::this_thread::sleep_for(std::chrono::milliseconds{200});
    clock.set_suspended(false);
    CHECK_FALSE(clock.is_paused());
    CHECK(clock.time_scale() == 2.0);
    clock.perform_tick();
    CHECK(clock.unscaled_delta_time() == max_delta);
    CHECK(clock.delta_time() == 2.0 * max_delta);
}

TEST_CASE("time: suspending keeps a paused clock paused once resumed")
{
    core::time clock;
    clock.set_paused(true);
    clock.set_suspended(true);
    clock.set_suspended(false);
    CHECK(clock.is_paused());
    clock.set_paused(false);
    CHECK(clock.time_scale() == 1.0);
}
