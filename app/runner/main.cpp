// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file main.cpp
 * @brief The runner's entry point (@c alpha_runner), which a game's executable gets from
 *        @c alpha_add_game() (cmake/AlphaEngineGame.cmake): runs the project named on the command line, in the
 *        environment or beside the executable, with the game modules the game registers
 *        (@c app::register_modules) and those of the plugins it names (@c app::register_plugins; see
 *        app/application.hpp).
 *
 * In a browser (the web build, cmake/web.cmake) the page calls back once per frame, so @c main starts the run and
 * hands the frames to Emscripten's main loop, which runs @c application::frame until it returns false, then stops
 * the run and exits with its code.
 */

#include <alpha/application.hpp>

#if defined(__EMSCRIPTEN__)
#include <optional>

#include <emscripten/emscripten.h>

namespace
{
    void run_frame(void* argument)
    {
        auto& application = *static_cast<app::application*>(argument);
        if (application.frame())
        {
            return;
        }
        const int code = application.stop();
        emscripten_cancel_main_loop();
        emscripten_force_exit(code);
    }
} // namespace
#endif

int main(int argc, char* argv[])
{
#if defined(__EMSCRIPTEN__)
    // Outlives main, which unwinds into the page's frame callbacks.
    static app::application application{argc, argv};
    app::register_modules(application);
    app::register_plugins(application);
    if (const std::optional<int> ended = application.start())
    {
        return *ended;
    }
    emscripten_set_main_loop_arg(&run_frame, &application, 0, true);
    return 0;
#else
    app::application application{argc, argv};
    app::register_modules(application);
    app::register_plugins(application);
    return application.run();
#endif
}
