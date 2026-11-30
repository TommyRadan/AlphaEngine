// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

// Each case crashes a forked child and reads the report it left, so the handler runs for real: in a signal handler
// on its alternate stack, or from std::terminate. Windows has no fork; its handler is built, not run, here.
#if !defined(_WIN32)

#include <csignal>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <core/log.hpp>
#include <platform/crash_handler.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // How a forked child ended, and the reports it left in its directory.
    struct crash_outcome
    {
        bool signalled{false};
        int signal{0};
        std::vector<std::string> reports;
    };

    // Forks a child that installs the crash handler with reports to @p directory, logs a marker line, then runs
    // @p crash; returns how the child ended and the reports it wrote.
    template<typename Crash>
    crash_outcome crash_child(const std::filesystem::path& directory, Crash crash)
    {
        const pid_t child = fork();
        REQUIRE(child >= 0);
        if (child == 0)
        {
            // No core file from the default disposition the handler hands the signal to.
            const rlimit no_core{0, 0};
            setrlimit(RLIMIT_CORE, &no_core);
            platform::install_crash_handler(platform::crash_report_options{directory, 20});
            platform::set_crash_report_details("crash test details");
            LOG_ERR("crash test marker line");
            crash();
            // Only reached if the crash did not end the process.
            _exit(0);
        }

        int status = 0;
        REQUIRE(waitpid(child, &status, 0) == child);
        crash_outcome outcome;
        outcome.signalled = WIFSIGNALED(status);
        outcome.signal = outcome.signalled ? WTERMSIG(status) : 0;
        for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator{directory})
        {
            if (entry.path().extension() == ".txt")
            {
                outcome.reports.push_back(tests::read_file(entry.path()));
            }
        }
        return outcome;
    }

    bool contains(const std::string& text, const std::string& part)
    {
        return text.find(part) != std::string::npos;
    }

    // Recurses with a frame the optimiser cannot drop until the stack runs out; the limit is never reached and
    // only keeps the compiler from calling the recursion infinite.
    int overflow(int depth, int limit)
    {
        volatile char frame[1024];
        frame[0] = static_cast<char>(depth);
        if (depth == limit)
        {
            return frame[0];
        }
        return overflow(depth + 1, limit) + frame[0];
    }
} // namespace

TEST_CASE("crash handler: a fatal signal leaves a report with the reason, the details, a stack trace and the log")
{
    const tests::temporary_directory directory;
    const crash_outcome outcome = crash_child(directory.path(), [] { std::raise(SIGSEGV); });

    // The handler hands the signal back to its default disposition, so the process still dies of it.
    CHECK(outcome.signalled);
    CHECK(outcome.signal == SIGSEGV);
    REQUIRE(outcome.reports.size() == 1);
    const std::string& report = outcome.reports[0];
    CHECK(contains(report, "=== AlphaEngine crash report ==="));
    CHECK(contains(report, "reason: SIGSEGV (segmentation fault)"));
    CHECK(contains(report, " UTC\n"));
    CHECK(contains(report, "--- details ---\ncrash test details\n"));
    CHECK(contains(report, "--- stack trace (innermost first) ---\n"));
    // A frame of the test executable itself, named through its exported symbols.
    CHECK(contains(report, "alpha_tests"));
    CHECK(contains(report, "--- last log lines ---\n"));
    CHECK(contains(report, "crash test marker line"));
}

TEST_CASE("crash handler: std::terminate reports the unhandled exception's message")
{
    const tests::temporary_directory directory;
    const crash_outcome outcome = crash_child(directory.path(),
                                              []
                                              {
                                                  try
                                                  {
                                                      throw std::runtime_error{"crash test exception"};
                                                  }
                                                  catch (...)
                                                  {
                                                      // An exception escaping a noexcept boundary, as from a
                                                      // destructor or a thread function: std::terminate with
                                                      // the exception active.
                                                      std::terminate();
                                                  }
                                              });

    CHECK(outcome.signalled);
    CHECK(outcome.signal == SIGABRT);
    // The abort that follows finds the report written and adds none.
    REQUIRE(outcome.reports.size() == 1);
    const std::string& report = outcome.reports[0];
    CHECK(contains(report, "reason: std::terminate with an unhandled exception: crash test exception"));
    CHECK(contains(report, "crash test marker line"));
}

TEST_CASE("crash handler: a stack overflow is reported from the alternate signal stack")
{
    const tests::temporary_directory directory;
    const crash_outcome outcome = crash_child(directory.path(), [] { static_cast<void>(overflow(0, -1)); });

    CHECK(outcome.signalled);
    CHECK(outcome.signal == SIGSEGV);
    REQUIRE(outcome.reports.size() == 1);
    CHECK(contains(outcome.reports[0], "reason: SIGSEGV (segmentation fault) at address "));
}

#endif
