// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/vfs/directory_mount.hpp>

#include <system_error>
#include <utility>

#include <core/os/os.hpp>

namespace core
{
    directory_mount::directory_mount(std::filesystem::path root, bool writable)
        : m_root{std::move(root)}, m_writable{writable}
    {
    }

    const std::filesystem::path& directory_mount::root() const noexcept
    {
        return m_root;
    }

    std::string directory_mount::describe() const
    {
        return "directory " + os::path_to_utf8(m_root);
    }

    bool directory_mount::exists(const std::string& relative) const
    {
        return os::file_exists(native_path(relative));
    }

    bool directory_mount::read(const std::string& relative, std::vector<std::byte>& out, std::string& error) const
    {
        return os::read_file(native_path(relative), out, &error);
    }

    bool directory_mount::read_range(const std::string& relative,
                                     std::uint64_t offset,
                                     std::uint64_t size,
                                     std::vector<std::byte>& out,
                                     std::string& error) const
    {
        return os::read_file_range(native_path(relative), offset, size, out, &error);
    }

    std::optional<std::uint64_t> directory_mount::file_size(const std::string& relative) const
    {
        return os::file_size(native_path(relative));
    }

    std::filesystem::path directory_mount::native_path(const std::string& relative) const
    {
        return m_root / os::utf8_path(relative);
    }

    std::optional<std::filesystem::file_time_type> directory_mount::last_write_time(const std::string& relative) const
    {
        return os::last_write_time(native_path(relative));
    }

    bool directory_mount::writable() const
    {
        return m_writable;
    }

    bool directory_mount::write(const std::string& relative, const void* data, std::size_t size, std::string& error)
    {
        const std::filesystem::path target = native_path(relative);
        if (target.has_parent_path())
        {
            std::error_code created;
            std::filesystem::create_directories(target.parent_path(), created);
            if (created)
            {
                error = "cannot create directory " + os::path_to_utf8(target.parent_path()) + ": " + created.message();
                return false;
            }
        }
        return os::write_file(target, data, size, &error);
    }

    void directory_mount::list(const std::string& relative, std::vector<std::string>& names) const
    {
        os::list_files(relative.empty() ? m_root : native_path(relative), names);
    }

    bool directory_mount::remove(const std::string& relative, std::string& error)
    {
        if (!m_writable)
        {
            error = "the mount is read-only";
            return false;
        }
        return os::remove_file(native_path(relative), &error);
    }
} // namespace core
