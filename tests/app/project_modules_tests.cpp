// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <app/project.hpp>
#include <app/project_modules.hpp>
#include <app/project_selection.hpp>
#include <core/log.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/game_module.hpp>
#include <runtime/tool.hpp>
#include <tests/support/test_support.hpp>

// app::application::run resolves the project's game modules with
// app::resolve_project_modules before the engine comes up: without
// allow_missing_modules a module the executable lacks stops the start-up
// there, with it the module is skipped and the tools are told. run cannot
// get past engine::init without a window and a GPU, so these cases check
// the decision and what a tool's init sees of it, on an engine that is
// never brought up.

namespace
{
    void bootstrap(runtime::scene& /*scene*/, const runtime::engine_services& /*services*/) {}

    // The modules an executable offers: "gameplay" and "ui".
    runtime::game_module_registry offered_modules()
    {
        runtime::game_module_registry modules;
        modules.add("gameplay", &bootstrap);
        modules.add("ui", &bootstrap);
        return modules;
    }

    // A project that names "gameplay", "editor_only", "ui" and "audio_extra", in that order.
    app::project project_naming_missing_modules()
    {
        app::project value;
        value.name = "Partly built game";
        value.modules = {"gameplay", "editor_only", "ui", "audio_extra"};
        return value;
    }

    // Whether a message at @p level whose text holds every one of @p parts reached the log.
    bool logged(core::logging::verbosity level, const std::vector<std::string>& parts)
    {
        const std::vector<core::logging::record> messages = core::logging::recent_messages();
        return std::any_of(messages.begin(),
                           messages.end(),
                           [&](const core::logging::record& message)
                           {
                               return message.level == level &&
                                      std::all_of(parts.begin(),
                                                  parts.end(),
                                                  [&](const std::string& part)
                                                  { return message.text.find(part) != std::string::npos; });
                           });
    }

    // Records the project its context gives at init.
    struct project_reading_tool final : runtime::tool
    {
        void init(runtime::tool_context& context) override
        {
            seen = context.project();
        }

        void shutdown() override {}

        runtime::project_info seen;
    };
} // namespace

TEST_CASE("project modules: a project whose modules the executable offers installs them all, in its order")
{
    const runtime::game_module_registry modules = offered_modules();
    app::project value;
    value.name = "Complete game";
    value.modules = {"ui", "gameplay"};

    const tests::scoped_log_level level{core::logging::verbosity::warn};
    core::logging::clear_recent_messages();
    for (const bool allow_missing : {false, true})
    {
        const std::optional<app::project_modules> resolved =
            app::resolve_project_modules(value, modules, allow_missing);
        REQUIRE(resolved.has_value());
        CHECK(resolved->installed == std::vector<std::string>{"ui", "gameplay"});
        CHECK(resolved->skipped.empty());
    }
    CHECK(core::logging::recent_messages().empty());
}

TEST_CASE("project modules: without the opt-in, a module the executable lacks stops the start-up with an error")
{
    const runtime::game_module_registry modules = offered_modules();

    const tests::scoped_log_level level{core::logging::verbosity::warn};
    core::logging::clear_recent_messages();
    CHECK_FALSE(app::resolve_project_modules(project_naming_missing_modules(), modules, false).has_value());
    CHECK(logged(core::logging::verbosity::error,
                 {"'Partly built game'", "editor_only, audio_extra", "(it has: gameplay, ui)"}));
    CHECK_FALSE(logged(core::logging::verbosity::warn, {"Partly built game"}));
}

TEST_CASE("project modules: with the opt-in, a module the executable lacks is skipped with a warning")
{
    const runtime::game_module_registry modules = offered_modules();

    const tests::scoped_log_level level{core::logging::verbosity::warn};
    core::logging::clear_recent_messages();
    const std::optional<app::project_modules> resolved =
        app::resolve_project_modules(project_naming_missing_modules(), modules, true);
    REQUIRE(resolved.has_value());
    CHECK(resolved->installed == std::vector<std::string>{"gameplay", "ui"});
    CHECK(resolved->skipped == std::vector<std::string>{"editor_only", "audio_extra"});
    CHECK(logged(core::logging::verbosity::warn,
                 {"'Partly built game'", "skips: editor_only, audio_extra", "(it has: gameplay, ui)"}));
    CHECK_FALSE(logged(core::logging::verbosity::error, {"Partly built game"}));
}

TEST_CASE("project modules: an executable with no modules names none in the message")
{
    const runtime::game_module_registry modules;

    const tests::scoped_log_level level{core::logging::verbosity::warn};
    core::logging::clear_recent_messages();
    const std::optional<app::project_modules> resolved =
        app::resolve_project_modules(project_naming_missing_modules(), modules, true);
    REQUIRE(resolved.has_value());
    CHECK(resolved->installed.empty());
    CHECK(resolved->skipped.size() == 4);
    CHECK(logged(core::logging::verbosity::warn, {"(it has: none)"}));
}

TEST_CASE("project modules: a tool sees the modules the application skipped through its context")
{
    const runtime::game_module_registry modules = offered_modules();
    app::selected_project selected;
    selected.value = project_naming_missing_modules();
    selected.source = runtime::project_source::command_line;

    const tests::scoped_log_level level{core::logging::verbosity::error};
    const std::optional<app::project_modules> resolved = app::resolve_project_modules(selected.value, modules, true);
    REQUIRE(resolved.has_value());

    // As application::run hands it over, before engine::init makes the tools' context.
    runtime::engine engine{runtime::engine_settings{}};
    runtime::project_info info = app::make_project_info(selected);
    info.skipped_modules = resolved->skipped;
    engine.set_project(std::move(info));
    runtime::tool_context context{engine};
    project_reading_tool tool;
    tool.init(context);
    tool.shutdown();

    CHECK(tool.seen.modules == std::vector<std::string>{"gameplay", "editor_only", "ui", "audio_extra"});
    CHECK(tool.seen.skipped_modules == std::vector<std::string>{"editor_only", "audio_extra"});
}

TEST_CASE("project modules: the skipped modules a late module library brings are picked out in the project's order")
{
    // "gameplay" and "ui" came with a library a reload request loaded;
    // "audio" is still missing.
    const runtime::game_module_registry modules = offered_modules();
    const std::vector<std::string> skipped{"ui", "audio", "gameplay"};

    const app::project_modules split = app::split_skipped_modules(skipped, modules);
    CHECK(split.installed == std::vector<std::string>{"ui", "gameplay"});
    CHECK(split.skipped == std::vector<std::string>{"audio"});

    const app::project_modules nothing = app::split_skipped_modules({}, modules);
    CHECK(nothing.installed.empty());
    CHECK(nothing.skipped.empty());
}
