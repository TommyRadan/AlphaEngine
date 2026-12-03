// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file main.cpp
 * @brief The entry point of the consumer fixture, a game built against the engine as a subproject
 *        (see CMakeLists.txt beside it): runs the application with no game module of its own, which CI
 *        starts with @c --help. It includes the whole public API, which compiles against the API's include
 *        directory alone.
 */

#include <alpha/alpha.hpp>

namespace app
{
    void register_modules(application& /*application*/) {}
} // namespace app

int main(int argc, char* argv[])
{
    app::application application{argc, argv};
    app::register_modules(application);
    return application.run();
}
