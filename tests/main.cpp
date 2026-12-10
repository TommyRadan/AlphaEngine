// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file main.cpp
 * @brief Entry point of the unit-test runner: sets the engine's log level, then hands the command line to
 *        doctest (`--help` lists its options, e.g. `--test-case=<filter>` or `--success`).
 */

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <alpha/config.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

namespace
{
    /**
     * @brief A doctest listener that names the test case a run is in: it writes each case's name and place to stderr
     *        as the case starts when @c ALPHAENGINE_TESTS_TRACE_CASES is set, and ends the run when one case takes
     *        longer than @c ALPHAENGINE_TESTS_CASE_TIMEOUT seconds (default 180, 0 for no limit).
     *
     * stderr is unbuffered, so the trace line is out before the case runs, and the last such line of a run that
     * hangs names the case it hangs in. A case that overruns its limit is a hang, since none of them needs more than
     * a few seconds: a watchdog thread reports its name and exits with status 124, so a run that deadlocks fails
     * within minutes and says where, with or without the trace. CI sets the trace variable on its unit test steps.
     */
    class case_trace_listener final : public doctest::IReporter
    {
    public:
        explicit case_trace_listener(const doctest::ContextOptions& /*options*/)
            : m_enabled{core::os::environment_variable("ALPHAENGINE_TESTS_TRACE_CASES").has_value()}
        {
            long seconds = k_default_timeout_seconds;
            if (const auto text = core::os::environment_variable("ALPHAENGINE_TESTS_CASE_TIMEOUT"))
            {
                char* end = nullptr;
                const long parsed = std::strtol(text->c_str(), &end, 10);
                if (end != text->c_str() && parsed >= 0)
                {
                    seconds = parsed;
                }
            }
            // A build without threads (the single-threaded web build) has no
            // watchdog.
            if (seconds > 0 && alpha::config::threads)
            {
                m_timeout = std::chrono::seconds{seconds};
                m_watchdog = std::thread{[this] { watch(); }};
            }
        }
        ~case_trace_listener() override
        {
            {
                std::lock_guard lock{m_mutex};
                m_stopping = true;
            }
            m_changed.notify_all();
            if (m_watchdog.joinable())
            {
                m_watchdog.join();
            }
        }
        case_trace_listener(const case_trace_listener&) = delete;
        case_trace_listener& operator=(const case_trace_listener&) = delete;

        void report_query(const doctest::QueryData& /*data*/) override {}
        void test_run_start() override {}
        void test_run_end(const doctest::TestRunStats& /*stats*/) override {}
        void test_case_start(const doctest::TestCaseData& data) override
        {
            if (m_enabled)
            {
                std::cerr << "[case] " << data.m_name << " (" << data.m_file.c_str() << ':' << data.m_line << ")\n";
            }
            {
                std::lock_guard lock{m_mutex};
                m_running = true;
                m_started = std::chrono::steady_clock::now();
                m_case =
                    std::string{data.m_name} + " (" + data.m_file.c_str() + ':' + std::to_string(data.m_line) + ')';
            }
            m_changed.notify_all();
        }
        void test_case_reenter(const doctest::TestCaseData& /*data*/) override {}
        void test_case_end(const doctest::CurrentTestCaseStats& /*stats*/) override
        {
            {
                std::lock_guard lock{m_mutex};
                m_running = false;
            }
            m_changed.notify_all();
        }
        void test_case_exception(const doctest::TestCaseException& /*exception*/) override {}
        void subcase_start(const doctest::SubcaseSignature& /*signature*/) override {}
        void subcase_end() override {}
        void log_assert(const doctest::AssertData& /*data*/) override {}
        void log_message(const doctest::MessageData& /*data*/) override {}
        void test_case_skipped(const doctest::TestCaseData& /*data*/) override {}

    private:
        static constexpr long k_default_timeout_seconds = 180;

        void watch()
        {
            std::unique_lock lock{m_mutex};
            while (!m_stopping)
            {
                if (!m_running)
                {
                    m_changed.wait(lock);
                    continue;
                }
                const auto started = m_started;
                if (m_changed.wait_until(lock, started + m_timeout) == std::cv_status::timeout && !m_stopping &&
                    m_running && m_started == started)
                {
                    std::cerr << "[timeout] the test case has run for over " << m_timeout.count()
                              << " s and is taken to be hung: " << m_case << '\n';
                    std::_Exit(124);
                }
            }
        }

        bool m_enabled{false};
        std::chrono::seconds m_timeout{k_default_timeout_seconds};
        std::mutex m_mutex;
        std::condition_variable m_changed;
        bool m_running{false};
        bool m_stopping{false};
        std::chrono::steady_clock::time_point m_started;
        std::string m_case;
        std::thread m_watchdog;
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
