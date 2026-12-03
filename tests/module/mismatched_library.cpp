// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// A game module library that says it was built against another engine
// version, which the loader must refuse with the reason, taking back the
// type its static initialiser registered as it loaded.

#include <alpha/module.hpp>
#include <runtime/reflection.hpp>

namespace
{
    struct mismatched_behavior final : alpha::behavior
    {
    };

    void register_nothing(alpha::game_module_registry& registry)
    {
        (void)registry;
    }
} // namespace

REFLECT_TYPES()
{
    registry.register_behavior<mismatched_behavior>("test_mismatched_behavior");
}

ALPHA_GAME_MODULE_LIBRARY_EXPORT const alpha_game_module_library* alpha_module_entry()
{
    static const alpha_game_module_library descriptor{runtime::game_module_library_layout,
                                                      ALPHA_VERSION_MAJOR + 1,
                                                      ALPHA_VERSION_MINOR,
                                                      ALPHA_VERSION_PATCH,
                                                      ALPHA_GAME_MODULE_BUILD_ID,
                                                      "test_mismatched",
                                                      &register_nothing};
    return &descriptor;
}
