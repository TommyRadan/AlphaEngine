// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "vfs"

#include <core/vfs/archive.hpp>

#include <array>
#include <system_error>
#include <utility>

#include <core/log.hpp>
#include <core/os/os.hpp>

namespace core
{
    namespace
    {
        constexpr std::array<char, 4> k_magic{'A', 'P', 'A', 'K'};
        constexpr std::uint32_t k_version = 2;
        constexpr std::size_t k_header_size = 40;
        // A table record's fixed part: the path length, the offset and the size.
        constexpr std::size_t k_record_fixed_size = 4 + 8 + 8;

        void put_u32(std::vector<std::byte>& out, std::uint32_t value)
        {
            for (int i = 0; i < 4; ++i)
            {
                out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xffu));
            }
        }

        void put_u64(std::vector<std::byte>& out, std::uint64_t value)
        {
            for (int i = 0; i < 8; ++i)
            {
                out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xffu));
            }
        }

        std::uint64_t get_le(const std::byte* data, int bytes)
        {
            std::uint64_t value = 0;
            for (int i = bytes - 1; i >= 0; --i)
            {
                value = (value << 8) | static_cast<std::uint64_t>(data[i]);
            }
            return value;
        }

        // The VFS's normal form of an entry path, or empty when it is not one.
        std::string normalise(std::string_view relative)
        {
            const std::filesystem::path normal = os::utf8_path(std::string{relative}).lexically_normal();
            if (normal.has_root_path())
            {
                return {};
            }
            std::string text = os::generic_path_to_utf8(normal);
            if (text.empty() || text == "." || text == ".." || text.starts_with("../"))
            {
                return {};
            }
            return text;
        }

        void put_path(std::vector<std::byte>& out, const std::string& path)
        {
            put_u32(out, static_cast<std::uint32_t>(path.size()));
            for (const char c : path)
            {
                out.push_back(static_cast<std::byte>(c));
            }
        }

        bool write_all(std::FILE* file, const void* data, std::size_t size)
        {
            return size == 0 || std::fwrite(data, 1, size, file) == size;
        }
    } // namespace

    archive_writer::~archive_writer()
    {
        if (m_file != nullptr)
        {
            std::fclose(m_file);
        }
    }

    bool archive_writer::open(const std::filesystem::path& path, std::string& error)
    {
        if (m_file != nullptr)
        {
            std::fclose(m_file);
            m_file = nullptr;
        }
        m_entries.clear();
        m_removed.clear();
        if (path.has_parent_path())
        {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        m_file = os::open_file(path, "wb");
        if (m_file == nullptr)
        {
            error = "cannot create " + os::path_to_utf8(path);
            return false;
        }
        // The header is written by finish; until then its bytes are zero.
        const std::array<std::byte, k_header_size> zeros{};
        if (!write_all(m_file, zeros.data(), zeros.size()))
        {
            error = "cannot write " + os::path_to_utf8(path);
            return false;
        }
        m_end = k_header_size;
        return true;
    }

    bool archive_writer::add(std::string_view relative, const void* data, std::size_t size, std::string& error)
    {
        if (m_file == nullptr)
        {
            error = "the archive is not open";
            return false;
        }
        std::string path = normalise(relative);
        if (path.empty())
        {
            error = "'" + std::string{relative} + "' is not a relative path inside the archive";
            return false;
        }
        if (m_entries.contains(path) || m_removed.contains(path))
        {
            error = "'" + path + "' is already in the archive";
            return false;
        }
        const std::uint64_t start = (m_end + archive_alignment - 1) / archive_alignment * archive_alignment;
        const std::array<std::byte, archive_alignment> padding{};
        if (!write_all(m_file, padding.data(), static_cast<std::size_t>(start - m_end)) ||
            !write_all(m_file, data, size))
        {
            error = "cannot write '" + path + "' into the archive";
            return false;
        }
        m_end = start + size;
        m_entries.emplace(std::move(path), archive_entry{start, size});
        return true;
    }

    bool archive_writer::remove(std::string_view relative, std::string& error)
    {
        std::string path = normalise(relative);
        if (path.empty())
        {
            error = "'" + std::string{relative} + "' is not a relative path inside the archive";
            return false;
        }
        if (m_entries.contains(path) || m_removed.contains(path))
        {
            error = "'" + path + "' is already in the archive";
            return false;
        }
        m_removed.insert(std::move(path));
        return true;
    }

    bool archive_writer::finish(std::string& error)
    {
        if (m_file == nullptr)
        {
            error = "the archive is not open";
            return false;
        }
        std::vector<std::byte> table;
        for (const auto& [path, entry] : m_entries)
        {
            put_path(table, path);
            put_u64(table, entry.offset);
            put_u64(table, entry.size);
        }
        const std::uint64_t removed_offset = m_end + table.size();
        for (const std::string& path : m_removed)
        {
            put_path(table, path);
        }
        const std::uint64_t table_size = removed_offset - m_end;
        std::vector<std::byte> header;
        header.reserve(k_header_size);
        for (const char c : k_magic)
        {
            header.push_back(static_cast<std::byte>(c));
        }
        put_u32(header, k_version);
        put_u32(header, static_cast<std::uint32_t>(m_entries.size()));
        put_u32(header, static_cast<std::uint32_t>(m_removed.size()));
        put_u64(header, m_end);
        put_u64(header, table_size);
        put_u64(header, removed_offset);

        const bool ok = write_all(m_file, table.data(), table.size()) && std::fseek(m_file, 0, SEEK_SET) == 0 &&
                        write_all(m_file, header.data(), header.size());
        const bool closed = std::fclose(m_file) == 0;
        m_file = nullptr;
        if (!ok || !closed)
        {
            error = "cannot write the archive's table";
            return false;
        }
        return true;
    }

    archive_mount::archive_mount(std::filesystem::path archive)
        : m_archive{archive}, m_source{std::make_shared<file_byte_source>(std::move(archive))}
    {
        read_table();
    }

    archive_mount::archive_mount(std::shared_ptr<const byte_source> source) : m_source{std::move(source)}
    {
        if (const auto* file = dynamic_cast<const file_byte_source*>(m_source.get()); file != nullptr)
        {
            m_archive = file->path();
        }
        read_table();
    }

    void archive_mount::read_table()
    {
        if (!m_source)
        {
            LOG_ERR("archive: no source to read");
            return;
        }
        const std::string label = m_source->describe();
        std::vector<std::byte> header;
        std::string error;
        if (!m_source->read(0, k_header_size, header, error))
        {
            LOG_ERR("archive %s: cannot read the header: %s", label.c_str(), error.c_str());
            return;
        }
        for (std::size_t i = 0; i < k_magic.size(); ++i)
        {
            if (header[i] != static_cast<std::byte>(k_magic[i]))
            {
                LOG_ERR("archive %s: not an archive", label.c_str());
                return;
            }
        }
        const auto version = static_cast<std::uint32_t>(get_le(&header[4], 4));
        if (version > k_version)
        {
            LOG_ERR("archive %s: version %u is newer than this build reads", label.c_str(), version);
            return;
        }
        const auto count = static_cast<std::uint32_t>(get_le(&header[8], 4));
        const std::uint64_t table_offset = get_le(&header[16], 8);
        const std::uint64_t table_size = get_le(&header[24], 8);
        std::vector<std::byte> table;
        if (!m_source->read(table_offset, table_size, table, error))
        {
            LOG_ERR("archive %s: cannot read the table: %s", label.c_str(), error.c_str());
            return;
        }
        const std::optional<std::uint64_t> archive_size = m_source->size();
        std::size_t cursor = 0;
        for (std::uint32_t i = 0; i < count; ++i)
        {
            if (table.size() - cursor < 4)
            {
                LOG_ERR("archive %s: the table is truncated", label.c_str());
                m_entries.clear();
                return;
            }
            const auto length = static_cast<std::size_t>(get_le(&table[cursor], 4));
            if (table.size() - cursor < k_record_fixed_size + length)
            {
                LOG_ERR("archive %s: the table is truncated", label.c_str());
                m_entries.clear();
                return;
            }
            std::string path(length, '\0');
            for (std::size_t c = 0; c < length; ++c)
            {
                path[c] = static_cast<char>(table[cursor + 4 + c]);
            }
            archive_entry entry;
            entry.offset = get_le(&table[cursor + 4 + length], 8);
            entry.size = get_le(&table[cursor + 12 + length], 8);
            cursor += k_record_fixed_size + length;
            if (!archive_size.has_value() || entry.offset > *archive_size || entry.size > *archive_size - entry.offset)
            {
                LOG_ERR("archive %s: '%s' lies past the end of the file", label.c_str(), path.c_str());
                m_entries.clear();
                return;
            }
            m_entries.emplace(std::move(path), entry);
        }
        const auto removed_count = version >= 2 ? static_cast<std::uint32_t>(get_le(&header[12], 4)) : 0u;
        if (removed_count > 0)
        {
            const std::uint64_t removed_offset = get_le(&header[32], 8);
            std::vector<std::byte> removed;
            if (!archive_size.has_value() || removed_offset > *archive_size ||
                !m_source->read(removed_offset, *archive_size - removed_offset, removed, error))
            {
                LOG_ERR("archive %s: cannot read the removed paths", label.c_str());
                m_entries.clear();
                return;
            }
            cursor = 0;
            for (std::uint32_t i = 0; i < removed_count; ++i)
            {
                const std::size_t length =
                    removed.size() - cursor < 4 ? 0 : static_cast<std::size_t>(get_le(&removed[cursor], 4));
                if (removed.size() - cursor < 4 || removed.size() - cursor - 4 < length)
                {
                    LOG_ERR("archive %s: the removed paths are truncated", label.c_str());
                    m_entries.clear();
                    m_removed.clear();
                    return;
                }
                m_removed.emplace(reinterpret_cast<const char*>(&removed[cursor + 4]), length);
                cursor += 4 + length;
            }
        }
        m_valid = true;
    }

    const archive_entry* archive_mount::find(const std::string& relative) const
    {
        const auto it = m_entries.find(relative);
        return it != m_entries.end() ? &it->second : nullptr;
    }

    std::string archive_mount::describe() const
    {
        std::string text = "archive " + (m_source ? m_source->describe() : std::string{"(none)"}) + " (" +
                           std::to_string(m_entries.size()) + " files";
        if (!m_removed.empty())
        {
            text += ", " + std::to_string(m_removed.size()) + " removed";
        }
        return text + ")";
    }

    void archive_mount::list(const std::string& relative, std::vector<std::string>& names) const
    {
        const std::string lead = relative.empty() ? std::string{} : relative + "/";
        for (auto it = m_entries.lower_bound(lead); it != m_entries.end() && it->first.starts_with(lead); ++it)
        {
            const std::string_view rest = std::string_view{it->first}.substr(lead.size());
            if (!rest.empty() && rest.find('/') == std::string_view::npos)
            {
                names.emplace_back(rest);
            }
        }
    }

    bool archive_mount::exists(const std::string& relative) const
    {
        return find(relative) != nullptr;
    }

    bool archive_mount::removes(const std::string& relative) const
    {
        return m_removed.contains(relative);
    }

    bool archive_mount::read(const std::string& relative, std::vector<std::byte>& out, std::string& error) const
    {
        const archive_entry* entry = find(relative);
        if (entry == nullptr)
        {
            out.clear();
            error = "no such file in the archive";
            return false;
        }
        return m_source->read(entry->offset, entry->size, out, error);
    }

    bool archive_mount::read_range(const std::string& relative,
                                   std::uint64_t offset,
                                   std::uint64_t size,
                                   std::vector<std::byte>& out,
                                   std::string& error) const
    {
        out.clear();
        const archive_entry* entry = find(relative);
        if (entry == nullptr)
        {
            error = "no such file in the archive";
            return false;
        }
        if (offset > entry->size || size > entry->size - offset)
        {
            error = "range past the end of the file";
            return false;
        }
        return m_source->read(entry->offset + offset, size, out, error);
    }

    std::optional<std::uint64_t> archive_mount::file_size(const std::string& relative) const
    {
        const archive_entry* entry = find(relative);
        if (entry == nullptr)
        {
            return std::nullopt;
        }
        return entry->size;
    }

    bool archive_mount::fetch(const std::string& relative,
                              std::uint64_t offset,
                              std::optional<std::uint64_t> size,
                              const std::function<void(bool ok, const std::string& error)>& done) const
    {
        const archive_entry* entry = find(relative);
        if (entry == nullptr || offset > entry->size)
        {
            return false;
        }
        const std::uint64_t length = size.value_or(entry->size - offset);
        if (length > entry->size - offset || m_source->ready(entry->offset + offset, length))
        {
            return false;
        }
        return m_source->fetch(entry->offset + offset, length, done);
    }

    std::filesystem::path archive_mount::native_path(const std::string& /*relative*/) const
    {
        return {};
    }

    std::optional<std::filesystem::file_time_type> archive_mount::last_write_time(const std::string& relative) const
    {
        if (find(relative) == nullptr)
        {
            return std::nullopt;
        }
        return m_source->last_write_time();
    }

    bool write_archive_from_directory(const std::filesystem::path& root,
                                      const std::filesystem::path& archive,
                                      std::string& error)
    {
        // Gathered first, in path order, so the archive does not depend on
        // the order the directory lists its entries in.
        std::map<std::string, std::filesystem::path> files;
        std::error_code ec;
        for (auto it = std::filesystem::recursive_directory_iterator{root, ec};
             !ec && it != std::filesystem::recursive_directory_iterator{};
             it.increment(ec))
        {
            if (it->is_regular_file(ec))
            {
                files.emplace(os::generic_path_to_utf8(it->path().lexically_relative(root)), it->path());
            }
        }
        if (ec)
        {
            error = "cannot list " + os::path_to_utf8(root) + ": " + ec.message();
            return false;
        }
        archive_writer writer;
        if (!writer.open(archive, error))
        {
            return false;
        }
        for (const auto& [relative, native] : files)
        {
            std::vector<std::byte> bytes;
            if (!os::read_file(native, bytes, &error))
            {
                std::string reason = "cannot read ";
                reason.append(os::path_to_utf8(native)).append(": ").append(error);
                error = std::move(reason);
                return false;
            }
            if (!writer.add(relative, bytes.data(), bytes.size(), error))
            {
                return false;
            }
        }
        return writer.finish(error);
    }
} // namespace core
