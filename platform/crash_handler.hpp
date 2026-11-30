// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file crash_handler.hpp
 * @brief The crash handler: on a fatal signal, an unhandled structured exception (Windows) or @c std::terminate,
 *        a report file with the reason, the time, the details the engine set, a stack trace and the last log lines.
 *
 * The report is a text file, @c crash-<UTC date>-<UTC time>-<process id>.txt, in the directory handed to
 * @ref platform::install_crash_handler; on Windows a minidump (@c .dmp, @c MiniDumpWriteDump) is written beside it.
 * Its path goes to stderr. Then the default disposition takes over, so the OS still produces its own report or core
 * dump.
 *
 * - **POSIX** (Linux, macOS): the handlers for @c SIGSEGV, @c SIGBUS, @c SIGFPE, @c SIGILL and @c SIGABRT are
 *   installed with @c sigaction on an alternate signal stack (@c sigaltstack), set up for the thread that installs
 *   them, so a stack overflow on that thread is still reported. The handler stays async-signal-safe: it formats into
 *   fixed buffers, writes with @c write(2), and traces the stack with @c backtrace / @c backtrace_symbols_fd (libc;
 *   @c backtrace is called once at install, so its lazy library load does not happen in the handler). Its symbol
 *   names are mangled, since demangling allocates; @c c++filt reads them. The executables export their symbols
 *   (@c -rdynamic), so the trace names engine functions rather than bare offsets.
 * - **Windows**: @c SetUnhandledExceptionFilter catches what the CRT's @c signal does not (most structured
 *   exceptions); the trace is walked from the exception's context with @c StackWalk64 and symbolised through
 *   DbgHelp (a system library), and a minidump is written. @c SIGABRT (@c abort) is handled through the CRT.
 * - **@c std::terminate**: the report names the active exception and its @c what(), through
 *   @c std::current_exception.
 *
 * The details (@ref platform::set_crash_report_details: the engine's version, command line and resolved settings)
 * are copied into a fixed buffer when set, and the last log lines come from a ring the handler's own log sink keeps
 * (@c core::logging::add_sink), so the crash path reads only memory set aside beforehand and takes no lock.
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <string_view>

namespace platform
{
    /** @brief Where and what the crash handler reports (see @ref install_crash_handler). */
    struct crash_report_options
    {
        /** @brief The directory reports are written to, created if missing. Empty: the stderr line only. */
        std::filesystem::path directory;

        /** @brief How many of the last log lines a report holds (as many as the ring keeps, at most). */
        std::size_t log_lines{100};
    };

    /** @brief Bytes of report details @ref set_crash_report_details keeps; anything longer is cut. */
    inline constexpr std::size_t crash_report_details_capacity = std::size_t{32} * 1024;

    /** @brief Bytes of the most recent log text the crash handler keeps for a report. */
    inline constexpr std::size_t crash_report_log_capacity = std::size_t{64} * 1024;

    /**
     * @brief Installs the crash handler (see the file notes) and its log sink. Called once, early, from the main
     *        thread, after @c LOG_INIT; a second call only changes the options.
     */
    void install_crash_handler(const crash_report_options& options);

    /**
     * @brief Sets the text a report carries under its details heading: whatever identifies the run (version,
     *        command line, settings). Copied, up to @ref crash_report_details_capacity bytes. Call from the main
     *        thread, outside a crash.
     */
    void set_crash_report_details(std::string_view details);
} // namespace platform
