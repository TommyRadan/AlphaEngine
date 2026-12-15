// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/os/os.hpp>

#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <system_error>

#if defined(_WIN32)
#include <process.h>
#include <share.h>
#else
#include <unistd.h>
#endif

namespace core::os
{
    bool local_time(std::time_t when, std::tm& out)
    {
#if defined(_WIN32)
        return localtime_s(&out, &when) == 0;
#else
        return localtime_r(&when, &out) != nullptr;
#endif
    }

    std::filesystem::path current_directory()
    {
        std::error_code error;
        std::filesystem::path directory = std::filesystem::current_path(error);
        return error ? std::filesystem::path{} : directory;
    }

    std::filesystem::path utf8_path(std::string_view utf8)
    {
        return std::filesystem::path{std::u8string(utf8.begin(), utf8.end())};
    }

    std::string path_to_utf8(const std::filesystem::path& path)
    {
        const std::u8string text = path.u8string();
        return std::string(text.begin(), text.end());
    }

    std::string generic_path_to_utf8(const std::filesystem::path& path)
    {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    std::FILE* open_file(const std::filesystem::path& path, const char* mode)
    {
#if defined(_WIN32)
        // The mode is plain ASCII, so widening it byte by byte is exact.
        const std::string_view narrow{mode};
        const std::wstring wide_mode(narrow.begin(), narrow.end());
        // Shared like std::fopen's file, so another program can read a log
        // while it is written (_wfopen_s would deny that).
        return _wfsopen(path.c_str(), wide_mode.c_str(), _SH_DENYNO);
#else
        return std::fopen(path.c_str(), mode);
#endif
    }

    bool case_insensitive_paths()
    {
#if defined(_WIN32) || defined(__APPLE__)
        return true;
#else
        return false;
#endif
    }

    std::string fold_path_case(std::string path)
    {
        for (char& c : path)
        {
            const unsigned char byte = static_cast<unsigned char>(c);
            if (byte < 0x80)
            {
                c = static_cast<char>(std::tolower(byte));
            }
        }
        return path;
    }

    std::optional<std::string> environment_variable(const char* name)
    {
        if (name == nullptr)
        {
            return std::nullopt;
        }
        const char* value = std::getenv(name);
        if (value == nullptr)
        {
            return std::nullopt;
        }
        return std::string{value};
    }

    bool read_file(const std::filesystem::path& path, std::vector<std::byte>& out, std::string* error)
    {
        out.clear();
        std::ifstream file{path, std::ios::binary | std::ios::ate};
        if (!file.is_open())
        {
            if (error != nullptr)
            {
                *error = "cannot open file";
            }
            return false;
        }
        const std::streamoff size = file.tellg();
        if (size < 0)
        {
            if (error != nullptr)
            {
                *error = "cannot determine file size";
            }
            return false;
        }
        file.seekg(0, std::ios::beg);
        out.resize(static_cast<std::size_t>(size));
        if (size > 0 && !file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size)))
        {
            out.clear();
            if (error != nullptr)
            {
                *error = "read failed";
            }
            return false;
        }
        return true;
    }

    bool read_file_range(const std::filesystem::path& path,
                         std::uint64_t offset,
                         std::uint64_t size,
                         std::vector<std::byte>& out,
                         std::string* error)
    {
        out.clear();
        const auto fail = [error](const char* reason)
        {
            if (error != nullptr)
            {
                *error = reason;
            }
            return false;
        };
        std::ifstream file{path, std::ios::binary | std::ios::ate};
        if (!file.is_open())
        {
            return fail("cannot open file");
        }
        const std::streamoff length = file.tellg();
        if (length < 0)
        {
            return fail("cannot determine file size");
        }
        if (offset > static_cast<std::uint64_t>(length) || size > static_cast<std::uint64_t>(length) - offset)
        {
            return fail("range past the end of the file");
        }
        file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        out.resize(static_cast<std::size_t>(size));
        if (size > 0 && !file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size)))
        {
            out.clear();
            return fail("read failed");
        }
        return true;
    }

    std::optional<std::uint64_t> file_size(const std::filesystem::path& path)
    {
        std::error_code ec;
        const std::uintmax_t size = std::filesystem::file_size(path, ec);
        if (ec || !std::filesystem::is_regular_file(path, ec))
        {
            return std::nullopt;
        }
        return static_cast<std::uint64_t>(size);
    }

    bool read_text_file(const std::filesystem::path& path, std::string& out, std::string* error)
    {
        std::vector<std::byte> bytes;
        if (!read_file(path, bytes, error))
        {
            out.clear();
            return false;
        }
        out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        return true;
    }

    bool write_file(const std::filesystem::path& path, const void* data, std::size_t size, std::string* error)
    {
        std::ofstream file{path, std::ios::binary | std::ios::trunc};
        if (!file.is_open())
        {
            if (error != nullptr)
            {
                *error = "cannot create file";
            }
            return false;
        }
        if (size > 0 && !file.write(static_cast<const char*>(data), static_cast<std::streamsize>(size)))
        {
            if (error != nullptr)
            {
                *error = "write failed";
            }
            return false;
        }
        file.flush();
        if (!file)
        {
            if (error != nullptr)
            {
                *error = "flush failed";
            }
            return false;
        }
        file.close();
        if (file.fail())
        {
            if (error != nullptr)
            {
                *error = "close failed";
            }
            return false;
        }
        return true;
    }

    bool replace_file(const std::filesystem::path& path, const void* data, std::size_t size, std::string* error)
    {
        // A name of its own, so two processes replacing the same file (two games saving into the preference
        // directory they share) never write into each other's temporary file.
        // The process id tells two processes apart, and a counter two calls of one.
        static std::atomic<std::uint64_t> counter{0};
#if defined(_WIN32)
        const long long process = _getpid();
#else
        const long long process = getpid();
#endif
        char tag[48];
        std::snprintf(
            tag, sizeof(tag), ".%lld.%llu.tmp", process, static_cast<unsigned long long>(counter.fetch_add(1)));
        std::filesystem::path temporary = path;
        temporary += tag;
        std::error_code removed;
        if (!write_file(temporary, data, size, error))
        {
            std::filesystem::remove(temporary, removed);
            return false;
        }
        std::error_code renamed;
        std::filesystem::rename(temporary, path, renamed);
        if (renamed)
        {
            if (error != nullptr)
            {
                *error = "cannot replace the file: " + renamed.message();
            }
            std::filesystem::remove(temporary, removed);
            return false;
        }
        return true;
    }

    bool file_exists(const std::filesystem::path& path)
    {
        std::error_code error;
        return std::filesystem::is_regular_file(path, error);
    }

    void list_files(const std::filesystem::path& directory, std::vector<std::string>& names)
    {
        std::error_code error;
        for (std::filesystem::directory_iterator it{directory, error}, end; !error && it != end; it.increment(error))
        {
            std::error_code type_error;
            if (it->is_regular_file(type_error))
            {
                names.push_back(path_to_utf8(it->path().filename()));
            }
        }
    }

    bool remove_file(const std::filesystem::path& path, std::string* error)
    {
        std::error_code failure;
        if (!std::filesystem::is_regular_file(path, failure))
        {
            if (error != nullptr)
            {
                *error = "no such file: " + path_to_utf8(path);
            }
            return false;
        }
        if (!std::filesystem::remove(path, failure))
        {
            if (error != nullptr)
            {
                *error = "cannot delete " + path_to_utf8(path) + ": " + failure.message();
            }
            return false;
        }
        return true;
    }

    std::optional<std::filesystem::file_time_type> last_write_time(const std::filesystem::path& path)
    {
        std::error_code error;
        const std::filesystem::file_time_type time = std::filesystem::last_write_time(path, error);
        if (error)
        {
            return std::nullopt;
        }
        return time;
    }
} // namespace core::os
