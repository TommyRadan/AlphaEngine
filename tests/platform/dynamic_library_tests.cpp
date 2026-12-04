// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <platform/dynamic_library.hpp>

namespace
{
    int local_function()
    {
        return 1;
    }

    const int local_value = 2;
} // namespace

TEST_CASE("dynamic library: a closed library holds no address")
{
    const platform::dynamic_library library;
    CHECK_FALSE(library.is_open());
    CHECK_FALSE(library.contains(reinterpret_cast<const void*>(&local_function)));
    CHECK_FALSE(library.contains(nullptr));
}

#if defined(ALPHA_TEST_MODULE_NO_ENTRY_PATH)

TEST_CASE("dynamic library: a library holds the addresses of its own image and no other")
{
    platform::dynamic_library library{ALPHA_TEST_MODULE_NO_ENTRY_PATH};
    REQUIRE_MESSAGE(library.is_open(), library.last_error());

    const void* marker = library.symbol("alpha_test_no_entry_marker");
    REQUIRE(marker != nullptr);
    CHECK(library.contains(marker));

    // The executable's code and data are not the library's.
    CHECK_FALSE(library.contains(reinterpret_cast<const void*>(&local_function)));
    CHECK_FALSE(library.contains(&local_value));
    CHECK_FALSE(library.contains(nullptr));

    library.close();
    CHECK_FALSE(library.contains(marker));
}

#endif
