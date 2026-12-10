// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <platform/pointer_lock.hpp>

TEST_CASE("pointer_lock: a held lock lost while still asked for is reported once")
{
    platform::pointer_lock_tracker tracker;
    // Asked for, the lock pending until a gesture: nothing was lost.
    CHECK_FALSE(tracker.update(true, false));
    CHECK_FALSE(tracker.update(true, false));
    // Held, then left by the user while still asked for.
    CHECK_FALSE(tracker.update(true, true));
    CHECK(tracker.update(true, false));
    // Reported once, however long it stays lost.
    CHECK_FALSE(tracker.update(true, false));
}

TEST_CASE("pointer_lock: a lock the engine lets go of is not a loss")
{
    platform::pointer_lock_tracker tracker;
    CHECK_FALSE(tracker.update(true, true));
    // Relative mouse mode turned off: the browser lets the lock go a frame or so later.
    CHECK_FALSE(tracker.update(false, true));
    CHECK_FALSE(tracker.update(false, false));
    // Asked for again and held, then lost: reported.
    CHECK_FALSE(tracker.update(true, true));
    CHECK(tracker.update(true, false));
}
