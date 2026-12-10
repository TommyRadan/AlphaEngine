// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/vfs/byte_source.hpp>

#include <cstring>
#include <utility>

#include <core/os/os.hpp>

namespace core
{
    file_byte_source::file_byte_source(std::filesystem::path path) : m_path{std::move(path)} {}

    std::string file_byte_source::describe() const
    {
        return os::path_to_utf8(m_path);
    }

    std::optional<std::uint64_t> file_byte_source::size() const
    {
        return os::file_size(m_path);
    }

    bool file_byte_source::read(std::uint64_t offset,
                                std::uint64_t size,
                                std::vector<std::byte>& out,
                                std::string& error) const
    {
        return os::read_file_range(m_path, offset, size, out, &error);
    }

    std::optional<std::filesystem::file_time_type> file_byte_source::last_write_time() const
    {
        return os::last_write_time(m_path);
    }

    memory_byte_source::memory_byte_source(std::vector<std::byte> bytes, std::string name)
        : m_bytes{std::move(bytes)}, m_name{std::move(name)}
    {
    }

    std::string memory_byte_source::describe() const
    {
        return m_name;
    }

    std::optional<std::uint64_t> memory_byte_source::size() const
    {
        return m_bytes.size();
    }

    bool memory_byte_source::read(std::uint64_t offset,
                                  std::uint64_t size,
                                  std::vector<std::byte>& out,
                                  std::string& error) const
    {
        out.clear();
        if (offset > m_bytes.size() || size > m_bytes.size() - offset)
        {
            error = "range past the end of " + m_name;
            return false;
        }
        out.resize(static_cast<std::size_t>(size));
        if (size > 0)
        {
            std::memcpy(out.data(), m_bytes.data() + offset, static_cast<std::size_t>(size));
        }
        return true;
    }
} // namespace core
