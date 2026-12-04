// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <tests/support/test_support.hpp>

namespace
{
    // Shares its name with a type of tests/core/type_key_tests.cpp.
    struct probe
    {
    };
} // namespace

core::type_key tests::other_probe_type_key() noexcept
{
    return core::type_key_of<probe>();
}
