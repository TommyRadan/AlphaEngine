// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

#include <app/message_box.hpp>
#include <core/settings.hpp>
#include <core/settings_registry.hpp>
#include <runtime/engine_settings.hpp>
#include <tests/support/test_support.hpp>

// app::application::run shows a failure at start-up or in the frame loop in
// a modal message box only when app::may_show_message_box allows it, which
// it decides from the resolved diagnostics settings. These cases check that
// decision, and that the settings reach it from every layer, with no window.

namespace
{
    // The diagnostics settings resolved from the settings file in
    // @p directory, the environment and @p arguments on the command line.
    runtime::diagnostics_settings resolve(const tests::temporary_directory& directory,
                                          std::vector<const char*> arguments)
    {
        runtime::engine_settings values;
        core::settings_registry registry;
        runtime::register_engine_settings(registry, values);
        arguments.insert(arguments.begin(), "alpha_tests");
        arguments.push_back(nullptr);
        core::load_settings(registry,
                            static_cast<int>(arguments.size() - 1),
                            const_cast<char* const*>(arguments.data()),
                            [&directory] { return directory.path(); });
        return values.diagnostics;
    }

    // Unsets the environment variables of the settings the decision reads,
    // so the run's own environment does not decide a case.
    struct clean_environment
    {
        tests::scoped_environment_variable frames{"ALPHAENGINE_FRAMES", std::nullopt};
        tests::scoped_environment_variable fail_on_error{"ALPHAENGINE_FAIL_ON_ERROR", std::nullopt};
        tests::scoped_environment_variable unattended{"ALPHAENGINE_UNATTENDED", std::nullopt};
    };
} // namespace

TEST_CASE("message box: an interactive run may show one, a run with a frame limit, fail-on-error or unattended not")
{
    runtime::diagnostics_settings diagnostics;
    CHECK(app::may_show_message_box(diagnostics));

    diagnostics.frame_limit = 300;
    CHECK_FALSE(app::may_show_message_box(diagnostics));
    diagnostics.frame_limit = 0;

    diagnostics.fail_on_error = true;
    CHECK_FALSE(app::may_show_message_box(diagnostics));
    diagnostics.fail_on_error = false;

    diagnostics.unattended = true;
    CHECK_FALSE(app::may_show_message_box(diagnostics));
}

TEST_CASE("message box: the command line's --frames, --fail-on-error and --unattended each turn it off")
{
    const tests::temporary_directory directory;
    const clean_environment environment;

    CHECK(app::may_show_message_box(resolve(directory, {})));
    CHECK_FALSE(app::may_show_message_box(resolve(directory, {"--frames", "60"})));
    CHECK_FALSE(app::may_show_message_box(resolve(directory, {"--fail-on-error"})));
    CHECK_FALSE(app::may_show_message_box(resolve(directory, {"--unattended"})));
}

TEST_CASE("message box: ALPHAENGINE_UNATTENDED and diagnostics.unattended in settings.json turn it off")
{
    const clean_environment environment;
    {
        const tests::temporary_directory directory;
        const tests::scoped_environment_variable unattended{"ALPHAENGINE_UNATTENDED", std::string{"1"}};
        CHECK_FALSE(app::may_show_message_box(resolve(directory, {})));
    }
    {
        const tests::temporary_directory directory;
        directory.write_file("settings.json", R"({"diagnostics": {"unattended": true}})");
        CHECK_FALSE(app::may_show_message_box(resolve(directory, {})));
    }
}
