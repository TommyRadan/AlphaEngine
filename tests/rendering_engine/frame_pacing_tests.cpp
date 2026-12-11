// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <rendering_engine/gpu/frame_pacing.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // Steady frames 1/30 s apart, each slot waiting @p slot_wait, their
    // intermediate presents from time 0.
    gpu::frame_pacer steady(int frames, double slot_wait)
    {
        gpu::frame_pacer pacer;
        for (int i = 0; i < frames; ++i)
        {
            pacer.note_slot_wait(slot_wait);
            pacer.note_intermediate_present(static_cast<double>(i) / 30.0);
        }
        return pacer;
    }
} // namespace

TEST_CASE("frame pacing: steady frames present their second image half a frame after the first")
{
    const gpu::frame_pacer pacer = steady(10, 0.02);
    CHECK(pacer.interval() == doctest::Approx(1.0 / 30.0));
    const double last = 9.0 / 30.0;
    // Right after the intermediate present: the whole half frame.
    CHECK(pacer.final_present_delay(last) == doctest::Approx(1.0 / 60.0));
    // Part of it already spent recording the frame's last passes.
    CHECK(pacer.final_present_delay(last + 0.01) == doctest::Approx(1.0 / 60.0 - 0.01));
    // Past the target: at once.
    CHECK(pacer.final_present_delay(last + 0.05) == 0.0);
}

TEST_CASE("frame pacing: the wait never exceeds the time the frame would spend waiting for the GPU")
{
    // A frame limited by the CPU waits for nothing at begin_frame.
    CHECK(steady(10, 0.0).final_present_delay(9.0 / 30.0) == 0.0);
    // A little slack: only that much.
    CHECK(steady(10, 0.004).final_present_delay(9.0 / 30.0) == doctest::Approx(0.004));
    // The slot wait is smoothed: one long wait moves it a tenth of the way.
    gpu::frame_pacer pacer = steady(10, 0.0);
    pacer.note_slot_wait(0.1);
    CHECK(pacer.slot_wait() == doctest::Approx(0.01));
}

TEST_CASE("frame pacing: nothing waits before an interval is measured")
{
    gpu::frame_pacer pacer;
    pacer.note_slot_wait(0.02);
    CHECK(pacer.final_present_delay(0.0) == 0.0);
    pacer.note_intermediate_present(1.0);
    CHECK(pacer.final_present_delay(1.0) == 0.0);
    pacer.note_intermediate_present(1.0 + 1.0 / 30.0);
    CHECK(pacer.final_present_delay(1.0 + 1.0 / 30.0) == doctest::Approx(1.0 / 60.0));
}

TEST_CASE("frame pacing: a hitch presents at once and barely moves the interval")
{
    gpu::frame_pacer pacer = steady(10, 0.02);
    const double last = 9.0 / 30.0;
    // A frame of half a second.
    pacer.note_intermediate_present(last + 0.5);
    CHECK(pacer.final_present_delay(last + 0.5) == 0.0);
    // The interval moves a tenth of the way to twice itself.
    CHECK(pacer.interval() == doctest::Approx(1.1 / 30.0));
    // The next steady frame paces again.
    pacer.note_intermediate_present(last + 0.5 + 1.0 / 30.0);
    CHECK(pacer.final_present_delay(last + 0.5 + 1.0 / 30.0) > 0.0);
}

TEST_CASE("frame pacing: a resize forgets the intervals")
{
    gpu::frame_pacer pacer = steady(10, 0.02);
    pacer.reset();
    CHECK(pacer.interval() == 0.0);
    CHECK(pacer.slot_wait() == 0.0);
    pacer.note_intermediate_present(5.0);
    CHECK(pacer.final_present_delay(5.0) == 0.0);
}
