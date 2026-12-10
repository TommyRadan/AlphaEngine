// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <platform/crash_handler.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

#include <core/log.hpp>
#include <core/os/os.hpp>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// DbgHelp needs windows.h first.
#include <dbghelp.h>

#include <csignal>
#include <ctime>
#else
#include <csignal>
#include <cstdlib>
#include <ctime>

#include <cxxabi.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace
{
    constexpr std::size_t k_path_capacity = 4096;
    constexpr int k_max_frames = 64;
    constexpr std::size_t k_reason_capacity = 1024;

    // Everything the crash path reads is set aside here before a crash: static storage, written outside the
    // crash path, never freed.
    std::array<char, k_path_capacity> g_directory{};
    std::size_t g_log_lines = 100;
    std::array<char, platform::crash_report_details_capacity> g_details{};
    std::atomic<std::size_t> g_details_size{0};
    std::array<char, platform::crash_report_log_capacity> g_log_ring{};
    // Bytes ever written to the ring; the newest byte is at (g_log_written - 1) % capacity.
    std::atomic<std::uint64_t> g_log_written{0};
    bool g_installed = false;

    // No report yet, a report being written, or written. The first crashing thread writes the report; any other
    // that crashes meanwhile waits for it, so the process does not die with the report half written.
    constexpr int k_report_idle = 0;
    constexpr int k_report_writing = 1;
    constexpr int k_report_written = 2;
    std::atomic<int> g_report_state{k_report_idle};

    // A bounded text buffer that formats without allocating, for the crash path.
    struct fixed_text
    {
        char* data;
        std::size_t capacity;
        std::size_t size{0};

        fixed_text(char* buffer, std::size_t buffer_capacity) noexcept : data{buffer}, capacity{buffer_capacity}
        {
            data[0] = '\0';
        }

        void append(std::string_view text) noexcept
        {
            const std::size_t room = capacity - 1 - size;
            const std::size_t count = text.size() < room ? text.size() : room;
            std::memcpy(data + size, text.data(), count);
            size += count;
            data[size] = '\0';
        }

        void append_number(std::uint64_t value, int min_digits = 1) noexcept
        {
            char digits[24];
            int count = 0;
            do
            {
                digits[count++] = static_cast<char>('0' + value % 10);
                value /= 10;
            } while (value != 0 && count < 24);
            while (count < min_digits && count < 24)
            {
                digits[count++] = '0';
            }
            char ordered[24];
            for (int i = 0; i < count; ++i)
            {
                ordered[i] = digits[count - 1 - i];
            }
            append(std::string_view{ordered, static_cast<std::size_t>(count)});
        }

        void append_hex(std::uint64_t value) noexcept
        {
            constexpr char k_digits[] = "0123456789abcdef";
            char text[18] = {'0', 'x'};
            for (int i = 0; i < 16; ++i)
            {
                text[2 + i] = k_digits[(value >> ((15 - i) * 4)) & 0xF];
            }
            append(std::string_view{text, sizeof(text)});
        }

        std::string_view view() const noexcept
        {
            return std::string_view{data, size};
        }
    };

    // A UTC calendar time from seconds since the epoch (Howard Hinnant's civil_from_days): plain arithmetic, so
    // it is safe in a signal handler where gmtime_r is not.
    struct utc_time
    {
        std::int64_t year;
        unsigned month;
        unsigned day;
        unsigned hour;
        unsigned minute;
        unsigned second;
    };

    utc_time utc_from_epoch(std::int64_t seconds) noexcept
    {
        std::int64_t days = seconds / 86400;
        std::int64_t rest = seconds % 86400;
        if (rest < 0)
        {
            rest += 86400;
            --days;
        }
        days += 719468;
        const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
        const auto day_of_era = static_cast<unsigned>(days - era * 146097);
        const unsigned year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
        const unsigned day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
        const unsigned month_index = (5 * day_of_year + 2) / 153;
        const unsigned day = day_of_year - (153 * month_index + 2) / 5 + 1;
        const unsigned month = month_index < 10 ? month_index + 3 : month_index - 9;
        const std::int64_t year = static_cast<std::int64_t>(year_of_era) + era * 400 + (month <= 2 ? 1 : 0);
        return utc_time{year,
                        month,
                        day,
                        static_cast<unsigned>(rest / 3600),
                        static_cast<unsigned>(rest % 3600 / 60),
                        static_cast<unsigned>(rest % 60)};
    }

    // The log text the reports quote: every line the logger writes, into the ring above.
    struct crash_log_sink final : core::logging::sink
    {
        void write(std::string_view line) override
        {
            // Only the tail of a line longer than the ring fits.
            if (line.size() > g_log_ring.size())
            {
                line.remove_prefix(line.size() - g_log_ring.size());
            }
            const std::uint64_t written = g_log_written.load(std::memory_order_relaxed);
            std::size_t position = static_cast<std::size_t>(written % g_log_ring.size());
            std::size_t copied = 0;
            while (copied < line.size())
            {
                const std::size_t count = std::min(line.size() - copied, g_log_ring.size() - position);
                std::memcpy(g_log_ring.data() + position, line.data() + copied, count);
                copied += count;
                position = (position + count) % g_log_ring.size();
            }
            g_log_written.store(written + line.size(), std::memory_order_release);
        }

        void flush() override {}
    };

    // An open report file, written without allocating.
    struct report_file
    {
#if defined(_WIN32)
        HANDLE handle{INVALID_HANDLE_VALUE};

        bool open(const char* utf8_path) noexcept
        {
            std::array<wchar_t, k_path_capacity> wide{};
            if (MultiByteToWideChar(CP_UTF8, 0, utf8_path, -1, wide.data(), static_cast<int>(wide.size())) == 0)
            {
                return false;
            }
            handle = CreateFileW(
                wide.data(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            return handle != INVALID_HANDLE_VALUE;
        }

        void write(std::string_view text) const noexcept
        {
            if (handle != INVALID_HANDLE_VALUE && !text.empty())
            {
                DWORD written = 0;
                WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
            }
        }

        void close() noexcept
        {
            if (handle != INVALID_HANDLE_VALUE)
            {
                FlushFileBuffers(handle);
                CloseHandle(handle);
                handle = INVALID_HANDLE_VALUE;
            }
        }
#else
        int fd{-1};

        bool open(const char* utf8_path) noexcept
        {
            fd = ::open(utf8_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            return fd >= 0;
        }

        void write(std::string_view text) const noexcept
        {
            while (fd >= 0 && !text.empty())
            {
                const ssize_t count = ::write(fd, text.data(), text.size());
                if (count <= 0)
                {
                    return;
                }
                text.remove_prefix(static_cast<std::size_t>(count));
            }
        }

        void close() noexcept
        {
            if (fd >= 0)
            {
                ::fsync(fd);
                ::close(fd);
                fd = -1;
            }
        }
#endif
    };

    void write_to_stderr(std::string_view text) noexcept
    {
#if defined(_WIN32)
        const HANDLE error = GetStdHandle(STD_ERROR_HANDLE);
        if (error != nullptr && error != INVALID_HANDLE_VALUE)
        {
            DWORD written = 0;
            WriteFile(error, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
        }
#else
        while (!text.empty())
        {
            const ssize_t count = ::write(STDERR_FILENO, text.data(), text.size());
            if (count <= 0)
            {
                return;
            }
            text.remove_prefix(static_cast<std::size_t>(count));
        }
#endif
    }

    std::uint64_t process_id() noexcept
    {
#if defined(_WIN32)
        return GetCurrentProcessId();
#else
        return static_cast<std::uint64_t>(::getpid());
#endif
    }

    void sleep_briefly() noexcept
    {
#if defined(_WIN32)
        Sleep(10);
#else
        timespec duration{0, 10'000'000};
        ::nanosleep(&duration, nullptr);
#endif
    }

    // The last g_log_lines lines of the ring, as at most two contiguous pieces of it.
    void write_log_tail(const report_file& file) noexcept
    {
        const std::uint64_t written = g_log_written.load(std::memory_order_acquire);
        const std::uint64_t capacity = g_log_ring.size();
        const std::uint64_t oldest = written > capacity ? written - capacity : 0;
        if (written == oldest)
        {
            file.write("(none)\n");
            return;
        }
        // Walk back over the newest bytes counting line ends; the last byte is normally a line's own end.
        std::uint64_t begin = written - 1;
        std::size_t lines = 0;
        bool found = false;
        while (begin > oldest)
        {
            if (g_log_ring[static_cast<std::size_t>((begin - 1) % capacity)] == '\n')
            {
                if (++lines == g_log_lines)
                {
                    found = true;
                    break;
                }
            }
            --begin;
        }
        if (!found && oldest != 0)
        {
            // The ring wrapped: its oldest line is cut, so start after its end.
            while (begin < written && g_log_ring[static_cast<std::size_t>(begin % capacity)] != '\n')
            {
                ++begin;
            }
            begin = begin < written ? begin + 1 : written;
        }
        const std::size_t first = static_cast<std::size_t>(begin % capacity);
        const auto count = static_cast<std::size_t>(written - begin);
        const std::size_t head = std::min(count, static_cast<std::size_t>(capacity) - first);
        file.write(std::string_view{g_log_ring.data() + first, head});
        file.write(std::string_view{g_log_ring.data(), count - head});
    }

#if defined(_WIN32)
    // The stack of the crashing thread: walked from the exception's context when there is one (an unhandled
    // structured exception), captured from here otherwise; each frame symbolised through DbgHelp.
    void write_stack_trace(const report_file& file, const EXCEPTION_POINTERS* exception) noexcept
    {
        const HANDLE process = GetCurrentProcess();
        // DIAGNOSTIC: the modules loaded after the handler was installed.
        SymRefreshModuleList(process);
        std::array<DWORD64, k_max_frames> addresses{};
        int count = 0;
#if defined(_M_X64)
        if (exception != nullptr && exception->ContextRecord != nullptr)
        {
            CONTEXT context = *exception->ContextRecord;
            STACKFRAME64 frame{};
            frame.AddrPC.Offset = context.Rip;
            frame.AddrPC.Mode = AddrModeFlat;
            frame.AddrFrame.Offset = context.Rbp;
            frame.AddrFrame.Mode = AddrModeFlat;
            frame.AddrStack.Offset = context.Rsp;
            frame.AddrStack.Mode = AddrModeFlat;
            while (count < k_max_frames &&
                   StackWalk64(IMAGE_FILE_MACHINE_AMD64,
                               process,
                               GetCurrentThread(),
                               &frame,
                               &context,
                               nullptr,
                               SymFunctionTableAccess64,
                               SymGetModuleBase64,
                               nullptr) &&
                   frame.AddrPC.Offset != 0)
            {
                addresses[static_cast<std::size_t>(count++)] = frame.AddrPC.Offset;
            }
        }
#else
        static_cast<void>(exception);
#endif
        if (count == 0)
        {
            std::array<void*, k_max_frames> frames{};
            const USHORT captured = CaptureStackBackTrace(0, k_max_frames, frames.data(), nullptr);
            for (USHORT i = 0; i < captured; ++i)
            {
                addresses[static_cast<std::size_t>(count++)] = reinterpret_cast<DWORD64>(frames[i]);
            }
        }

        alignas(SYMBOL_INFO) std::array<char, sizeof(SYMBOL_INFO) + MAX_SYM_NAME> storage{};
        auto* symbol = reinterpret_cast<SYMBOL_INFO*>(storage.data());
        for (int i = 0; i < count; ++i)
        {
            const DWORD64 address = addresses[static_cast<std::size_t>(i)];
            std::array<char, 2048> buffer{};
            fixed_text line{buffer.data(), buffer.size()};
            line.append("#");
            line.append_number(static_cast<std::uint64_t>(i), 2);
            line.append(" ");
            line.append_hex(address);
            std::memset(storage.data(), 0, storage.size());
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = MAX_SYM_NAME;
            DWORD64 displacement = 0;
            {
                // DIAGNOSTIC: the module the frame is in, and where in it.
                HMODULE module = nullptr;
                std::array<char, MAX_PATH> module_name{};
                if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       reinterpret_cast<LPCSTR>(address),
                                       &module) &&
                    GetModuleFileNameA(module, module_name.data(), static_cast<DWORD>(module_name.size())) != 0)
                {
                    line.append(" [");
                    line.append(module_name.data());
                    line.append(" + ");
                    line.append_hex(address - reinterpret_cast<DWORD64>(module));
                    line.append("]");
                }
            }
            if (SymFromAddr(process, address, &displacement, symbol))
            {
                line.append(" ");
                line.append(std::string_view{symbol->Name, symbol->NameLen});
                line.append(" + ");
                line.append_number(displacement);
            }
            IMAGEHLP_LINE64 source{};
            source.SizeOfStruct = sizeof(source);
            DWORD line_displacement = 0;
            if (SymGetLineFromAddr64(process, address, &line_displacement, &source) && source.FileName != nullptr)
            {
                line.append(" (");
                line.append(source.FileName);
                line.append(":");
                line.append_number(source.LineNumber);
                line.append(")");
            }
            line.append("\n");
            file.write(line.view());
        }
    }

    // A minidump of the process beside the report: the same path with .dmp for .txt.
    void write_minidump(const char* report_path, EXCEPTION_POINTERS* exception) noexcept
    {
        std::array<char, k_path_capacity> buffer{};
        fixed_text path{buffer.data(), buffer.size()};
        const std::string_view text{report_path};
        path.append(text.substr(0, text.size() - 4));
        path.append(".dmp");
        report_file dump;
        if (!dump.open(path.data))
        {
            return;
        }
        MINIDUMP_EXCEPTION_INFORMATION information{};
        information.ThreadId = GetCurrentThreadId();
        information.ExceptionPointers = exception;
        information.ClientPointers = FALSE;
        const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory);
        MiniDumpWriteDump(GetCurrentProcess(),
                          GetCurrentProcessId(),
                          dump.handle,
                          type,
                          exception != nullptr ? &information : nullptr,
                          nullptr,
                          nullptr);
        dump.close();
        write_to_stderr("AlphaEngine: minidump: ");
        write_to_stderr(path.view());
        write_to_stderr("\n");
    }

    using crash_context = EXCEPTION_POINTERS*;
#else
    // The calling thread's stack through libc. In a signal handler the frames go straight to the file
    // (backtrace_symbols_fd allocates nothing); elsewhere they are demangled first.
    void write_stack_trace(const report_file& file, bool may_allocate) noexcept
    {
        std::array<void*, k_max_frames> frames{};
        const int count = ::backtrace(frames.data(), k_max_frames);
        char** symbols = may_allocate ? ::backtrace_symbols(frames.data(), count) : nullptr;
        if (symbols == nullptr)
        {
            ::backtrace_symbols_fd(frames.data(), count, file.fd);
            return;
        }
        for (int i = 0; i < count; ++i)
        {
            const std::string_view line{symbols[i]};
            // A mangled C++ name starts with _Z and runs to the '+' of its offset, a ')' or a space.
            const std::size_t start = line.find("_Z");
            const std::size_t end = start == std::string_view::npos ? start : line.find_first_of("+) ", start);
            char* demangled = nullptr;
            if (end != std::string_view::npos)
            {
                const std::string mangled{line.substr(start, end - start)};
                int status = 0;
                demangled = abi::__cxa_demangle(mangled.c_str(), nullptr, nullptr, &status);
            }
            if (demangled != nullptr)
            {
                file.write(line.substr(0, start));
                file.write(demangled);
                file.write(line.substr(end));
                std::free(demangled);
            }
            else
            {
                file.write(line);
            }
            file.write("\n");
        }
        std::free(symbols); // NOLINT(bugprone-multi-level-implicit-pointer-conversion): backtrace_symbols' block
    }

    using crash_context = bool;
#endif

    // Writes the report of a crash for @p reason, unless another thread already is; then waits for that one.
    // @p context is the platform's: the exception on Windows, whether the trace may allocate elsewhere.
    void report(std::string_view reason, crash_context context) noexcept
    {
        int expected = k_report_idle;
        if (!g_report_state.compare_exchange_strong(expected, k_report_writing))
        {
            for (int attempt = 0; attempt < 500 && g_report_state.load() == k_report_writing; ++attempt)
            {
                sleep_briefly();
            }
            return;
        }
        // The log's buffered lines go out first, so engine.log holds everything up to the crash.
        core::logging::flush_after_crash();

        std::array<char, k_path_capacity> path_buffer{};
        fixed_text path{path_buffer.data(), path_buffer.size()};
        report_file file;
        const std::int64_t now = static_cast<std::int64_t>(std::time(nullptr));
        const utc_time time = utc_from_epoch(now);
        if (g_directory[0] != '\0')
        {
            path.append(g_directory.data());
            path.append("crash-");
            path.append_number(static_cast<std::uint64_t>(time.year), 4);
            path.append_number(time.month, 2);
            path.append_number(time.day, 2);
            path.append("-");
            path.append_number(time.hour, 2);
            path.append_number(time.minute, 2);
            path.append_number(time.second, 2);
            path.append("-");
            path.append_number(process_id());
            path.append(".txt");
            if (!file.open(path.data))
            {
                path.size = 0;
            }
        }

        if (path.size != 0)
        {
            std::array<char, 512> header_buffer{};
            fixed_text header{header_buffer.data(), header_buffer.size()};
            header.append("time: ");
            header.append_number(static_cast<std::uint64_t>(time.year), 4);
            header.append("-");
            header.append_number(time.month, 2);
            header.append("-");
            header.append_number(time.day, 2);
            header.append(" ");
            header.append_number(time.hour, 2);
            header.append(":");
            header.append_number(time.minute, 2);
            header.append(":");
            header.append_number(time.second, 2);
            header.append(" UTC\nprocess: ");
            header.append_number(process_id());
            header.append("\n");

            file.write("=== AlphaEngine crash report ===\nreason: ");
            file.write(reason);
            file.write("\n");
            file.write(header.view());
            file.write("\n--- details ---\n");
            const std::size_t details = g_details_size.load(std::memory_order_acquire);
            file.write(details != 0 ? std::string_view{g_details.data(), details} : std::string_view{"(none)"});
            file.write("\n\n--- stack trace (innermost first) ---\n");
#if !defined(_WIN32)
            if (!context)
            {
                file.write("(c++filt demangles the names; addr2line -Cfpe <executable> <+offset> gives a frame's "
                           "source line)\n");
            }
#endif
            write_stack_trace(file, context);
            file.write("\n--- last log lines ---\n");
            write_log_tail(file);
            file.close();
#if defined(_WIN32)
            write_minidump(path.data, context);
#endif
        }

        write_to_stderr("AlphaEngine: fatal ");
        write_to_stderr(reason);
        if (path.size != 0)
        {
            write_to_stderr("\nAlphaEngine: crash report: ");
            write_to_stderr(path.view());
        }
        write_to_stderr("\n");
        g_report_state.store(k_report_written);
    }

    void on_terminate() noexcept
    {
        std::array<char, k_reason_capacity> buffer{};
        fixed_text reason{buffer.data(), buffer.size()};
        reason.append("std::terminate");
        if (const std::exception_ptr active = std::current_exception())
        {
            try
            {
                std::rethrow_exception(active);
            }
            catch (const std::exception& error)
            {
                reason.append(" with an unhandled exception: ");
                reason.append(error.what());
            }
            catch (...)
            {
                reason.append(" with an unhandled exception of a type not derived from std::exception");
            }
        }
        else
        {
            reason.append(" with no active exception");
        }
#if defined(_WIN32)
        report(reason.view(), nullptr);
#else
        report(reason.view(), true);
#endif
        // The abort's SIGABRT finds the report written and only hands the process to the default disposition.
        std::abort();
    }

#if defined(_WIN32)
    const char* exception_name(DWORD code) noexcept
    {
        switch (code)
        {
        case EXCEPTION_ACCESS_VIOLATION:
            return "access violation";
        case EXCEPTION_STACK_OVERFLOW:
            return "stack overflow";
        case EXCEPTION_ILLEGAL_INSTRUCTION:
            return "illegal instruction";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
            return "integer divide by zero";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
            return "array bounds exceeded";
        case EXCEPTION_DATATYPE_MISALIGNMENT:
            return "datatype misalignment";
        case EXCEPTION_IN_PAGE_ERROR:
            return "in-page error";
        default:
            return "structured exception";
        }
    }

    LONG WINAPI on_unhandled_exception(EXCEPTION_POINTERS* exception)
    {
        std::array<char, k_reason_capacity> buffer{};
        fixed_text reason{buffer.data(), buffer.size()};
        const EXCEPTION_RECORD* record = exception != nullptr ? exception->ExceptionRecord : nullptr;
        if (record != nullptr)
        {
            reason.append(exception_name(record->ExceptionCode));
            reason.append(" (code ");
            reason.append_hex(record->ExceptionCode);
            reason.append(") at ");
            reason.append_hex(reinterpret_cast<std::uintptr_t>(record->ExceptionAddress));
            if ((record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION ||
                 record->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
                record->NumberParameters >= 2)
            {
                reason.append(record->ExceptionInformation[0] == 0   ? ", reading "
                              : record->ExceptionInformation[0] == 1 ? ", writing "
                                                                     : ", executing ");
                reason.append_hex(record->ExceptionInformation[1]);
            }
        }
        else
        {
            reason.append("unhandled structured exception");
        }
        report(reason.view(), exception);
        // Let the OS's own handling (Windows Error Reporting) run as well.
        return EXCEPTION_CONTINUE_SEARCH;
    }

    void on_abort_signal(int /*signal*/)
    {
        report("SIGABRT (abort)", nullptr);
    }

    void install_platform_handlers()
    {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
        SymInitialize(GetCurrentProcess(), nullptr, TRUE);
        SetUnhandledExceptionFilter(&on_unhandled_exception);
        // Stack the filter can still run on after this thread overflows its own.
        ULONG guarantee = 64 * 1024;
        SetThreadStackGuarantee(&guarantee);
        std::signal(SIGABRT, &on_abort_signal);
    }
#else
    constexpr int k_fatal_signals[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT};

    // The alternate stack the handlers run on, so a stack overflow can still be reported.
    alignas(16) std::array<char, std::size_t{256} * 1024> g_alternate_stack{};

    const char* signal_description(int signal) noexcept
    {
        switch (signal)
        {
        case SIGSEGV:
            return "SIGSEGV (segmentation fault)";
        case SIGBUS:
            return "SIGBUS (bus error)";
        case SIGFPE:
            return "SIGFPE (arithmetic exception)";
        case SIGILL:
            return "SIGILL (illegal instruction)";
        case SIGABRT:
            return "SIGABRT (abort)";
        default:
            return "fatal signal";
        }
    }

    void on_fatal_signal(int signal, siginfo_t* information, void* /*context*/)
    {
        std::array<char, k_reason_capacity> buffer{};
        fixed_text reason{buffer.data(), buffer.size()};
        reason.append(signal_description(signal));
        // A fault the kernel raised carries the faulting address; one sent by kill or raise (si_code <= 0) does
        // not.
        if (signal != SIGABRT && information != nullptr && information->si_code > 0)
        {
            reason.append(" at address ");
            reason.append_hex(reinterpret_cast<std::uintptr_t>(information->si_addr));
        }
        report(reason.view(), false);

        // Hand the signal to its default disposition: re-raised here, it is delivered once this handler returns
        // (the signal is blocked meanwhile), so the OS still writes its own report or core dump.
        struct sigaction fallback
        {
        };
        fallback.sa_handler = SIG_DFL;
        sigemptyset(&fallback.sa_mask);
        sigaction(signal, &fallback, nullptr);
        raise(signal);
    }

    void install_platform_handlers()
    {
        // backtrace loads its unwinder lazily, which allocates: let that happen here rather than in a handler.
        std::array<void*, 4> warm_up{};
        ::backtrace(warm_up.data(), static_cast<int>(warm_up.size()));

        stack_t alternate{};
        alternate.ss_sp = g_alternate_stack.data();
        alternate.ss_size = g_alternate_stack.size();
        alternate.ss_flags = 0;
        if (sigaltstack(&alternate, nullptr) != 0)
        {
            LOG_WRN("crash handler: no alternate signal stack; a stack overflow will not be reported");
        }

        struct sigaction action
        {
        };
        action.sa_sigaction = &on_fatal_signal;
        action.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&action.sa_mask);
        for (const int signal : k_fatal_signals)
        {
            sigaction(signal, &action, nullptr);
        }
    }
#endif
} // namespace

void platform::install_crash_handler(const crash_report_options& options)
{
    g_directory[0] = '\0';
    if (!options.directory.empty())
    {
        std::error_code error;
        std::filesystem::create_directories(options.directory, error);
        const std::string directory = core::os::path_to_utf8(options.directory) + "/";
        if (error)
        {
            LOG_WRN("crash handler: cannot create '%s' (%s); crashes will be reported on stderr only",
                    directory.c_str(),
                    error.message().c_str());
        }
        else if (directory.size() + 64 >= g_directory.size())
        {
            LOG_WRN("crash handler: the directory path is too long; crashes will be reported on stderr only");
        }
        else
        {
            std::memcpy(g_directory.data(), directory.c_str(), directory.size() + 1);
        }
    }
    g_log_lines = options.log_lines != 0 ? options.log_lines : 1;

    if (!g_installed)
    {
        core::logging::add_sink(std::make_unique<crash_log_sink>());
        std::set_terminate(&on_terminate);
        install_platform_handlers();
        g_installed = true;
    }
    LOG_INF("crash handler: installed, reports to '%s'", g_directory[0] != '\0' ? g_directory.data() : "(stderr)");
}

void platform::set_crash_report_details(std::string_view details)
{
    const std::size_t size = std::min(details.size(), g_details.size());
    // Hidden from the crash path while it changes.
    g_details_size.store(0, std::memory_order_release);
    std::memcpy(g_details.data(), details.data(), size);
    g_details_size.store(size, std::memory_order_release);
}
