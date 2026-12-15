// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <tests/support/test_support.hpp>

#include <clocale>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <locale>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>

#include <core/os/os.hpp>

namespace
{
    void set_environment(const std::string& name, const std::optional<std::string>& value)
    {
#ifdef _WIN32
        // An empty value removes the variable on Windows, which is also how it is unset.
        _putenv_s(name.c_str(), value.has_value() ? value->c_str() : "");
#else
        if (value.has_value())
        {
            setenv(name.c_str(), value->c_str(), 1);
        }
        else
        {
            unsetenv(name.c_str());
        }
#endif
    }
} // namespace

tests::temporary_directory::temporary_directory()
{
    std::random_device seed;
    std::mt19937_64 generator{(static_cast<std::uint64_t>(seed()) << 32) ^ seed()};
    const std::filesystem::path base = std::filesystem::temp_directory_path();
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        std::ostringstream name;
        name << "alpha_tests-" << std::hex << generator();
        std::error_code error;
        if (std::filesystem::create_directory(base / name.str(), error))
        {
            m_path = base / name.str();
            return;
        }
    }
    throw std::runtime_error{"temporary_directory: could not create a directory under " + core::os::path_to_utf8(base)};
}

tests::temporary_directory::~temporary_directory()
{
    std::error_code error;
    std::filesystem::remove_all(m_path, error);
}

std::filesystem::path tests::temporary_directory::write_file(std::string_view name, std::string_view text) const
{
    const std::filesystem::path target = m_path / core::os::utf8_path(name);
    std::filesystem::create_directories(target.parent_path());
    std::ofstream stream{target, std::ios::binary | std::ios::trunc};
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
    return target;
}

std::string tests::read_file(const std::filesystem::path& path)
{
    std::ifstream stream{path, std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

tests::scoped_environment_variable::scoped_environment_variable(std::string name,
                                                                const std::optional<std::string>& value)
    : m_name{std::move(name)}, m_previous{core::os::environment_variable(m_name.c_str())}
{
    set_environment(m_name, value);
}

tests::scoped_environment_variable::~scoped_environment_variable()
{
    set_environment(m_name, m_previous);
}

tests::scoped_log_level::scoped_log_level(core::logging::verbosity level) : m_previous{core::logging::level()}
{
    core::logging::set_level(level);
}

tests::scoped_log_level::~scoped_log_level()
{
    core::logging::set_level(m_previous);
}

namespace
{
    // Numbers with a decimal comma and a full stop between groups of three digits.
    struct comma_numpunct : std::numpunct<char>
    {
    protected:
        char do_decimal_point() const override
        {
            return ',';
        }

        char do_thousands_sep() const override
        {
            return '.';
        }

        std::string do_grouping() const override
        {
            return "\3";
        }
    };
} // namespace

tests::decimal_comma_locale::decimal_comma_locale()
    : m_previous{std::locale::global(std::locale{std::locale::classic(), new comma_numpunct})},
      m_previous_c{std::setlocale(LC_NUMERIC, nullptr)}
{
    for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "fr_FR.utf8", "German_Germany.1252"})
    {
        if (std::setlocale(LC_NUMERIC, name) != nullptr)
        {
            break;
        }
    }
}

tests::decimal_comma_locale::~decimal_comma_locale()
{
    std::locale::global(m_previous);
    std::setlocale(LC_NUMERIC, m_previous_c.c_str());
}
