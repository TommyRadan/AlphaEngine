// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// A shared library that is no game module library: it exports no
// alpha_module_entry, and registers nothing, so the loader tests can load
// and refuse it without touching what another test's library registers.

extern "C" __attribute__((visibility("default"))) int alpha_test_no_entry_marker()
{
    return 0;
}
