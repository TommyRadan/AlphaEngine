// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>

#include <core/clipboard.hpp>

TEST_CASE("clipboard: without a backend the text stays in the process, and a backend takes it over")
{
    core::set_clipboard_text("kept here");
    CHECK(core::clipboard_text() == "kept here");

    std::string system;
    core::set_clipboard_backend(
        core::clipboard_backend{[&system] { return system; }, [&system](const std::string& text) { system = text; }});
    core::set_clipboard_text("to the system");
    CHECK(system == "to the system");
    system = "from the system";
    CHECK(core::clipboard_text() == "from the system");

    // An empty backend goes back to the process's own text.
    core::set_clipboard_backend({});
    core::set_clipboard_text("back home");
    CHECK(core::clipboard_text() == "back home");
    CHECK(system == "from the system");
}
