// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file os.hpp
 * @brief The operating-system services core itself relies on, written
 *        against the C++ standard library alone: local time, file I/O,
 *        UTF-8 paths and the environment.
 *
 * `core` never includes an OS library: `core/log`, `core/settings` and the
 * VFS reach files, paths and the environment through here. The services
 * that need one — the executable and preference directories, the window,
 * audio devices, dynamic libraries, the crash handler — belong to the
 * top-level platform module (platform/platform.hpp), which the engine
 * hands to core where core needs them. Directory watching has a header of
 * its own (directory_watcher.hpp).
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
namespace core::os
{
    // -- Time ----------------------------------------------------------------

    /**
     * @brief Breaks @p when down into local calendar time.
     * The thread-safe variant of @c localtime on every platform
     * (@c localtime_s on Windows, @c localtime_r elsewhere).
     * @return false, leaving @p out untouched, when the conversion fails.
     */
    ALPHA_API bool local_time(std::time_t when, std::tm& out);

    // -- Paths ---------------------------------------------------------------

    /** @brief The process's current working directory, or an empty path on failure. */
    std::filesystem::path current_directory();

    /**
     * @brief Builds a path from UTF-8 text.
     * The OS hands paths back as UTF-8; going through @c char8_t keeps that
     * meaning on Windows, where a narrow @c std::filesystem::path would be
     * read in the ANSI code page.
     */
    ALPHA_API std::filesystem::path utf8_path(std::string_view utf8);

    /** @brief The UTF-8 spelling of @p path, the inverse of @ref utf8_path. */
    ALPHA_API std::string path_to_utf8(const std::filesystem::path& path);

    /**
     * @brief The UTF-8 spelling of @p path with generic ('/') separators:
     *        what @c generic_string() gives, without its trip through the
     *        ANSI code page on Windows.
     */
    ALPHA_API std::string generic_path_to_utf8(const std::filesystem::path& path);

    /**
     * @brief Whether the platform's filesystems compare paths without regard
     *        to case (Windows, macOS). Cache keys are folded through
     *        @ref fold_path_case when this is true so two spellings of one
     *        file share an entry.
     */
    bool case_insensitive_paths();

    /**
     * @brief Lower-cases the ASCII letters of @p path. Non-ASCII bytes pass
     *        through unchanged: a full Unicode fold would need the OS's
     *        collation tables, and ASCII covers every path the engine ships.
     */
    std::string fold_path_case(std::string path);

    // -- Environment ---------------------------------------------------------

    /** @brief The value of the environment variable @p name, or @c std::nullopt when it is unset. */
    ALPHA_API std::optional<std::string> environment_variable(const char* name);

    // -- Files ---------------------------------------------------------------

    /**
     * @brief Reads the whole file at @p path into @p out.
     * @param error When non-null, receives a one-line reason on failure.
     * @return false when the file cannot be opened or read; @p out is then
     *         left empty.
     */
    ALPHA_API bool
    read_file(const std::filesystem::path& path, std::vector<std::byte>& out, std::string* error = nullptr);

    /**
     * @brief Reads @p size bytes of the file at @p path, starting @p offset
     *        bytes in, into @p out.
     * @param error When non-null, receives a one-line reason on failure.
     * @return false when the file cannot be opened or holds fewer than
     *         @p offset + @p size bytes; @p out is then left empty.
     */
    ALPHA_API bool read_file_range(const std::filesystem::path& path,
                                   std::uint64_t offset,
                                   std::uint64_t size,
                                   std::vector<std::byte>& out,
                                   std::string* error = nullptr);

    /** @brief The size in bytes of the regular file at @p path, or @c std::nullopt. Never throws. */
    ALPHA_API std::optional<std::uint64_t> file_size(const std::filesystem::path& path);

    /**
     * @brief Opens @p path with @c std::fopen's @p mode, by its wide name on
     *        Windows so a non-ASCII path does not depend on the ANSI code
     *        page.
     * @return The open file, or null when it cannot be opened.
     */
    ALPHA_API std::FILE* open_file(const std::filesystem::path& path, const char* mode);

    /** @brief @ref read_file into a string. */
    ALPHA_API bool read_text_file(const std::filesystem::path& path, std::string& out, std::string* error = nullptr);

    /**
     * @brief Writes @p size bytes from @p data to @p path, creating or
     *        truncating it (the parent directory must exist).
     * @return false when the file cannot be created or fully written.
     */
    ALPHA_API bool
    write_file(const std::filesystem::path& path, const void* data, std::size_t size, std::string* error = nullptr);

    /**
     * @brief Replaces @p path with @p size bytes from @p data as one step: writes them to a temporary file of a
     *        name of its own beside it (@c <name>.<process id>.<count>.tmp) and renames that over @p path, so a
     *        process that stops mid-write leaves the old file as it was (the parent directory must exist). The
     *        bytes are not forced to the disk before the rename, so a loss of power can still leave either file
     *        short, and a process killed between the write and the rename leaves its temporary file behind. A
     *        symbolic link at @p path is replaced by the file, not followed.
     * @return false, the temporary file removed and @p path untouched, when it cannot be written or renamed.
     */
    ALPHA_API bool
    replace_file(const std::filesystem::path& path, const void* data, std::size_t size, std::string* error = nullptr);

    /** @brief Whether a regular file exists at @p path. Never throws. */
    ALPHA_API bool file_exists(const std::filesystem::path& path);

    /**
     * @brief Appends to @p names the UTF-8 name of each regular file directly
     *        in the directory @p directory, in no set order; nothing when it
     *        is no directory. Never throws.
     */
    ALPHA_API void list_files(const std::filesystem::path& directory, std::vector<std::string>& names);

    /**
     * @brief Deletes the regular file at @p path.
     * @param error When non-null, receives a one-line reason on failure.
     * @return false when there is no such file or it cannot be deleted. Never throws.
     */
    ALPHA_API bool remove_file(const std::filesystem::path& path, std::string* error = nullptr);

    /** @brief The last modification time of @p path, or @c std::nullopt when it cannot be read. Never throws. */
    ALPHA_API std::optional<std::filesystem::file_time_type> last_write_time(const std::filesystem::path& path);
} // namespace core::os
