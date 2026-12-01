// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file editor_main.cpp
 * @brief The entry point of the standalone editor, @c AlphaEditor: opens the
 *        project named on the command line, in the environment or beside the
 *        executable, as @c AlphaEngine would run it, under the editor in edit
 *        mode (@c app::launch_mode::editor; see app/application.hpp), with the
 *        same game modules (@c app::register_modules, external/modules.cpp).
 */

#include <alpha/application.hpp>

int main(int argc, char* argv[])
{
    app::application application{argc, argv};
    application.set_launch_mode(app::launch_mode::editor);
    app::register_modules(application);
    return application.run();
}
