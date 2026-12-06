// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file main.cpp
 * @brief Entry point of the unit-test runner: sets the engine's log level, then hands the command line to
 *        doctest (`--help` lists its options, e.g. `--test-case=<filter>` or `--success`).
 */

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>

#include <iostream>

namespace
{
    /**
     * @brief A doctest listener that, when @c ALPHAENGINE_TESTS_TRACE_CASES is set, writes each test case's name
     *        and place to stderr as the case starts.
     *
     * stderr is unbuffered, so the line is out before the case runs, and the last such line of a run that hangs
     * names the case it hangs in. CI sets the variable on its unit test steps.
     */
    class case_trace_listener final : public doctest::IReporter
    {
    public:
        explicit case_trace_listener(const doctest::ContextOptions& /*options*/)
            : m_enabled{core::os::environment_variable("ALPHAENGINE_TESTS_TRACE_CASES").has_value()}
        {
        }

        void report_query(const doctest::QueryData& /*data*/) override {}
        void test_run_start() override {}
        void test_run_end(const doctest::TestRunStats& /*stats*/) override {}
        void test_case_start(const doctest::TestCaseData& data) override
        {
            if (m_enabled)
            {
                std::cerr << "[case] " << data.m_name << " (" << data.m_file.c_str() << ':' << data.m_line << ")\n";
            }
        }
        void test_case_reenter(const doctest::TestCaseData& /*data*/) override {}
        void test_case_end(const doctest::CurrentTestCaseStats& /*stats*/) override {}
        void test_case_exception(const doctest::TestCaseException& /*exception*/) override {}
        void subcase_start(const doctest::SubcaseSignature& /*signature*/) override {}
        void subcase_end() override {}
        void log_assert(const doctest::AssertData& /*data*/) override {}
        void log_message(const doctest::MessageData& /*data*/) override {}
        void test_case_skipped(const doctest::TestCaseData& /*data*/) override {}

    private:
        bool m_enabled{false};
    };
} // namespace

DOCTEST_REGISTER_LISTENER("case_trace", 1, case_trace_listener);

int main(int argc, char** argv)
{
    // Several tests hand the engine malformed input on purpose, which it answers with warnings; at the Debug
    // build's default level those would bury the test report. Errors still print, so an unexpected one shows up
    // next to the failure it explains, and ALPHAENGINE_LOG_LEVEL sets the level the way it does for the engine.
    core::logging::set_level(core::logging::verbosity::error);
    if (const auto spec = core::os::environment_variable("ALPHAENGINE_LOG_LEVEL"))
    {
        core::logging::configure_levels(*spec);
    }

    // The shader tests compile their sources in every configuration; the tests link no precompiled variants.
    rendering_engine::gpu::set_runtime_shader_compilation(true);

    doctest::Context context{argc, argv};
    return context.run();
}
