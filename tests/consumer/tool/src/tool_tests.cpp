// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file tool_tests.cpp
 * @brief The consumer tool's unit tests (see ../CMakeLists.txt): run its device-free checks, exiting non-zero when
 *        one fails. The executable links the tool, and through it the whole engine, with the tools API alone.
 */

#include "consumer_tool.hpp"

int main()
{
    return consumer::self_test() ? 0 : 1;
}
