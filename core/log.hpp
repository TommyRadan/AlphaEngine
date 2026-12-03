// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file log.hpp
 * @brief Printf-style logging facade: stderr, pluggable sinks and an in-memory ring.
 *
 * Prefer the @c LOG_TRC / @c LOG_DBG / @c LOG_INF / @c LOG_WRN / @c LOG_ERR / @c LOG_FTL macros over calling
 * @ref core::logging::message directly — they capture the originating @c __FILE__ / @c __LINE__ and the
 * translation unit's @c LOG_CATEGORY automatically.
 *
 * Categories: every message carries a category name, @c "engine" unless the translation unit says otherwise.
 * To tag a file's messages, define @c LOG_CATEGORY before its first include (headers may pull this file in
 * transitively, so it has to come first):
 * @code
 * #define LOG_CATEGORY "gpu"
 * #include <core/log.hpp>
 * @endcode
 *
 * Levels: messages below the effective level are dropped before formatting. The level is resolved by
 * @ref core::logging::init from the build type (@c debug in tools builds, @c info otherwise) and the
 * @c ALPHAENGINE_LOG_LEVEL environment variable — a level name, optionally followed by per-category overrides,
 * e.g. @c "info,gpu=trace". Level names are case-insensitive.
 *
 * Fatal: @c LOG_FTL logs and flushes the sinks but does @b not terminate the process. The call site throws (or
 * exits) right after it; that is what lets @c main unwind, show the error dialog and tear the engine down.
 *
 * Sinks: every message is written to stderr and to each sink added through @ref core::logging::add_sink — the
 * platform module adds an engine.log mirror in the per-user preference directory and routes its OS library's own
 * diagnostics in through @ref core::logging::forward.
 *
 * Buffering: while @ref core::logging::set_buffered is on — the engine turns it on for its frame loop — formatted
 * lines collect in memory and reach the sinks in batches: at once for a warning or worse (with everything buffered
 * before it), when the buffer grows large, at every @ref core::logging::flush (the engine's is at the end of each
 * frame), at @ref core::logging::shutdown (process exit) and on the crash path (@ref core::logging::flush_after_crash,
 * which the platform's crash handler, @c platform::install_crash_handler, runs before writing its report). Otherwise
 * every line is written and flushed as it is logged.
 *
 * Every message that reaches the sinks is also kept in a bounded in-memory ring (@ref core::logging::recent_messages)
 * so a debug console can display the recent log without re-parsing the file.
 */

#pragma once

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

/**
 * @brief Marks a variadic function as taking a printf-style format string so GCC / Clang validate the conversions
 * at every call site (-Wformat). @p format_index is the 1-based position of the format parameter and
 * @p first_argument_index that of the first variadic argument. MSVC has no equivalent outside /analyze, so the
 * macro expands to nothing there.
 */
#if defined(__MINGW32__) && defined(__MINGW_PRINTF_FORMAT)
#define ALPHAENGINE_PRINTF_FORMAT(format_index, first_argument_index)                                                  \
    __attribute__((format(__MINGW_PRINTF_FORMAT, format_index, first_argument_index)))
#elif defined(__GNUC__) || defined(__clang__)
#define ALPHAENGINE_PRINTF_FORMAT(format_index, first_argument_index)                                                  \
    __attribute__((format(printf, format_index, first_argument_index)))
#else
#define ALPHAENGINE_PRINTF_FORMAT(format_index, first_argument_index)
#endif

/**
 * @brief The category the LOG_* macros stamp on every message from this translation unit. Defaults to
 * @c "engine"; a file overrides it by defining the macro before its first include.
 */
#ifndef LOG_CATEGORY
#define LOG_CATEGORY "engine"
#endif

/** @brief Initializes the logging system. Wraps @ref core::logging::init. */
#define LOG_INIT(argc, argv) core::logging::init(argc, argv)

/** @brief Logs a trace message (printf-style): per-frame / per-draw detail, off unless explicitly enabled. */
#define LOG_TRC(...)                                                                                                   \
    core::logging::message(core::logging::verbosity::trace, LOG_CATEGORY, __FILE__, __LINE__, __VA_ARGS__)
/** @brief Logs a debug message (printf-style): resource loads, state changes; on by default in tools builds. */
#define LOG_DBG(...)                                                                                                   \
    core::logging::message(core::logging::verbosity::debug, LOG_CATEGORY, __FILE__, __LINE__, __VA_ARGS__)
/** @brief Logs an informational message (printf-style). */
#define LOG_INF(...)                                                                                                   \
    core::logging::message(core::logging::verbosity::info, LOG_CATEGORY, __FILE__, __LINE__, __VA_ARGS__)
/** @brief Logs a warning message (printf-style). */
#define LOG_WRN(...)                                                                                                   \
    core::logging::message(core::logging::verbosity::warn, LOG_CATEGORY, __FILE__, __LINE__, __VA_ARGS__)
/** @brief Logs an error message (printf-style). */
#define LOG_ERR(...)                                                                                                   \
    core::logging::message(core::logging::verbosity::error, LOG_CATEGORY, __FILE__, __LINE__, __VA_ARGS__)
/**
 * @brief Logs a fatal message (printf-style) and flushes the sinks. It does not terminate the process: the call
 * site must throw (or exit) immediately afterwards.
 */
#define LOG_FTL(...)                                                                                                   \
    core::logging::message(core::logging::verbosity::fatal, LOG_CATEGORY, __FILE__, __LINE__, __VA_ARGS__)

namespace core
{
    /**
     * @brief The logging system
     */
    namespace logging
    {
        /** @brief Severity levels accepted by @ref message, least to most severe. */
        enum class verbosity
        {
            trace,
            debug,
            info,
            warn,
            error,
            fatal
        };

        /** @brief One message as retained by the in-memory ring (see @ref recent_messages). */
        struct record
        {
            std::chrono::system_clock::time_point timestamp;
            verbosity level = verbosity::info;
            std::string category;
            std::string file;
            unsigned line = 0;
            std::string text;
        };

        /** @brief How many messages @ref recent_messages retains; older ones are dropped. */
        inline constexpr std::size_t k_recent_capacity = 512;

        /**
         * @brief A destination every message is written to besides stderr (see @ref add_sink).
         *
         * Calls are serialised under the logger's sink lock, so a sink needs no locking of its own; it must not log.
         * The logger hands it batches of lines and calls @ref flush after each batch.
         */
        struct ALPHA_API sink
        {
            virtual ~sink() = default;

            /** @brief Writes one message as the complete formatted line stderr receives, trailing newline included. */
            virtual void write(std::string_view lines) = 0;

            /** @brief Pushes anything it buffered to its destination. */
            virtual void flush() = 0;
        };

        /**
         * @brief Initializes the logging system: stashes the command line (see @ref arguments), resolves the level
         * from the build type and @c ALPHAENGINE_LOG_LEVEL, and registers @ref shutdown with @c atexit so the sinks
         * are closed when the process exits.
         * @param argc The number of arguments
         * @param argv The arguments
         */
        ALPHA_API void init(int argc, char* argv[]);

        /**
         * @brief Writes out the buffered lines, then flushes and destroys every sink @ref add_sink added, and turns
         * buffering off. Registered with @c atexit by @ref init; safe to call earlier and more than once. Messages
         * logged afterwards still reach stderr and the ring.
         */
        ALPHA_API void shutdown();

        /** @brief Adds @p destination to the sinks every later message is written to. Thread-safe. */
        ALPHA_API void add_sink(std::unique_ptr<sink> destination);

        /**
         * @brief Logs @p text that a library emitted on its own, under @p category, with no engine call site.
         * Subject to the same level filter as every other message; as a library's diagnostic rather than the
         * engine's, it is not counted by @ref error_count or @ref fatal_count. Thread-safe.
         */
        ALPHA_API void forward(verbosity level, const char* category, const char* text);

        /** @brief Called after every change to the global or a per-category level (see @ref set_level_observer). */
        using level_observer = void (*)();

        /**
         * @brief Installs @p observer, replacing any earlier one; null removes it. A library that filters its own
         * diagnostics installs one to follow @ref level_for its category.
         */
        ALPHA_API void set_level_observer(level_observer observer);

        /** @brief Hands the buffered lines to the sinks and flushes them. Thread-safe. */
        ALPHA_API void flush();

        /**
         * @brief Turns buffering (see the file notes) on or off. Turning it off writes out and flushes whatever is
         * buffered. Off until turned on. Thread-safe.
         */
        ALPHA_API void set_buffered(bool buffered);

        /**
         * @brief The crash path's @ref flush: writes out the buffered lines and flushes the sinks, best effort. It
         * only tries the sink lock (a crashing thread may hold it) and gives up if the lock stays taken. Called by
         * the platform's crash handler (@c platform::install_crash_handler) before it writes its report.
         */
        ALPHA_API void flush_after_crash() noexcept;

        /**
         * @brief Logs a message
         * @param level The severity of the message
         * @param category The category the message belongs to (e.g. "engine", "gpu"); never null
         * @param file The source file the call originated from
         * @param line The source line the call originated from
         * @param format The printf-style format of the message
         * @param ... The arguments
         */
        ALPHA_API void
        message(verbosity level, const char* category, const char* file, unsigned line, const char* format, ...)
            ALPHAENGINE_PRINTF_FORMAT(5, 6);

        /** @brief Sets the global level; messages below it are dropped unless their category overrides it. */
        ALPHA_API void set_level(verbosity level);

        /** @brief The global level. */
        ALPHA_API verbosity level();

        /** @brief Sets a per-category level that takes precedence over the global one for that category. */
        ALPHA_API void set_category_level(const char* category, verbosity level);

        /** @brief Removes every per-category override. */
        ALPHA_API void clear_category_levels();

        /** @brief The level in effect for @p category: its override if one is set, else the global level. */
        ALPHA_API verbosity level_for(const char* category);

        /** @brief Whether a message at @p level under @p category would currently be emitted. */
        ALPHA_API bool is_enabled(verbosity level, const char* category);

        /**
         * @brief Applies a level specification of the form accepted by @c ALPHAENGINE_LOG_LEVEL:
         * @c "<level>" or @c "<level>,<category>=<level>,...", case-insensitive, whitespace ignored; the leading
         * global level may be omitted. Nothing changes if any entry fails to parse.
         * @return true if the whole specification was valid and applied
         */
        ALPHA_API bool configure_levels(std::string_view spec);

        /** @brief Parses a level name (@c trace, @c debug, @c info, @c warn, @c error, @c fatal), ignoring case. */
        ALPHA_API std::optional<verbosity> parse_verbosity(std::string_view name);

        /** @brief The lowercase name of @p level, the inverse of @ref parse_verbosity. */
        ALPHA_API const char* verbosity_name(verbosity level);

        /** @brief A snapshot of the last @ref k_recent_capacity messages, oldest first. Thread-safe. */
        ALPHA_API std::vector<record> recent_messages();

        /** @brief Empties the ring returned by @ref recent_messages. */
        ALPHA_API void clear_recent_messages();

        /** @brief The command line handed to @ref init (argv[0] included), for a later command-line parser. */
        ALPHA_API const std::vector<std::string>& arguments();

        /**
         * @brief Number of messages logged at @ref verbosity::error since the process started, so a headless run
         * (@c app::application::run) can turn a validation message or any other error into a non-zero exit code
         * without a second log sink. Counts only messages that actually reached the sinks — one a category
         * override filtered out was never "logged". Thread-safe.
         */
        ALPHA_API std::size_t error_count();

        /**
         * @brief Number of messages logged at @ref verbosity::fatal since the process started, for the same
         * headless-run use as @ref error_count. Thread-safe.
         */
        ALPHA_API std::size_t fatal_count();
    } // namespace logging
} // namespace core
