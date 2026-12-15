// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file test_support.hpp
 * @brief Helpers the unit tests share: a scratch directory, a scoped environment variable, a scoped log
 *        level and a scoped decimal-comma locale, each undone when it goes out of scope so no test leaks state
 *        into the next.
 */

#pragma once

#include <filesystem>
#include <locale>
#include <optional>
#include <string>
#include <string_view>

#include <core/log.hpp>
#include <core/type_key.hpp>

namespace tests
{
    /**
     * @brief A new, empty directory under the system's temporary directory, removed with everything in it when
     *        the object is destroyed.
     */
    struct temporary_directory
    {
        temporary_directory();
        ~temporary_directory();

        temporary_directory(const temporary_directory&) = delete;
        temporary_directory& operator=(const temporary_directory&) = delete;
        temporary_directory(temporary_directory&&) = delete;
        temporary_directory& operator=(temporary_directory&&) = delete;

        /** @brief The directory's absolute path. */
        const std::filesystem::path& path() const noexcept
        {
            return m_path;
        }

        /** @brief Writes @p text to the file @p name inside the directory and returns its path. */
        std::filesystem::path write_file(std::string_view name, std::string_view text) const;

    private:
        std::filesystem::path m_path;
    };

    /** @brief The whole content of the file at @p path, or an empty string when it cannot be read. */
    std::string read_file(const std::filesystem::path& path);

    /**
     * @brief Sets (or, with @c std::nullopt, unsets) the environment variable @p name for the object's lifetime
     *        and restores the value it had before afterwards.
     */
    struct scoped_environment_variable
    {
        scoped_environment_variable(std::string name, const std::optional<std::string>& value);
        ~scoped_environment_variable();

        scoped_environment_variable(const scoped_environment_variable&) = delete;
        scoped_environment_variable& operator=(const scoped_environment_variable&) = delete;
        scoped_environment_variable(scoped_environment_variable&&) = delete;
        scoped_environment_variable& operator=(scoped_environment_variable&&) = delete;

    private:
        std::string m_name;
        std::optional<std::string> m_previous;
    };

    /** @brief Sets the engine's global log level for the object's lifetime, restoring the earlier one after. */
    struct scoped_log_level
    {
        explicit scoped_log_level(core::logging::verbosity level);
        ~scoped_log_level();

        scoped_log_level(const scoped_log_level&) = delete;
        scoped_log_level& operator=(const scoped_log_level&) = delete;
        scoped_log_level(scoped_log_level&&) = delete;
        scoped_log_level& operator=(scoped_log_level&&) = delete;

    private:
        core::logging::verbosity m_previous;
    };

    /**
     * @brief Replaces the global C++ locale for its lifetime with one that
     *        writes and reads numbers with a decimal comma, and switches the C
     *        numeric locale to a decimal-comma one when the system has one
     *        installed (many build machines have none, so the C++ locale is
     *        what every run can rely on); restores both after.
     */
    struct decimal_comma_locale
    {
        decimal_comma_locale();
        ~decimal_comma_locale();

        decimal_comma_locale(const decimal_comma_locale&) = delete;
        decimal_comma_locale& operator=(const decimal_comma_locale&) = delete;
        decimal_comma_locale(decimal_comma_locale&&) = delete;
        decimal_comma_locale& operator=(decimal_comma_locale&&) = delete;

    private:
        std::locale m_previous;
        std::string m_previous_c;
    };

    /**
     * @brief The type key of a type with internal linkage in another
     *        translation unit (support/type_key_probe.cpp), whose name a type
     *        of core/type_key_tests.cpp shares.
     */
    core::type_key other_probe_type_key() noexcept;
} // namespace tests
