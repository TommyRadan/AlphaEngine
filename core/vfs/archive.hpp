// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file archive.hpp
 * @brief The engine's packed content archive (@c .apak): a writer and the
 *        read-only @ref vfs_mount over it.
 *
 * One file holds every file of a content root, so a shipped build opens one
 * file instead of thousands and reads any range of any entry with one seek.
 * The layout, every integer little-endian:
 * @code
 * header (40 bytes)
 *   char[4]  magic "APAK"
 *   u32      version (1)
 *   u32      entry count
 *   u32      reserved (0)
 *   u64      table offset
 *   u64      table size in bytes
 *   u64      reserved (0)
 * data
 *   each entry's bytes, stored as they are, starting on a multiple of
 *   @ref archive_alignment
 * table, at the table offset, one record per entry in path order
 *   u32      path length in bytes
 *   char[]   path: UTF-8, relative, '/' separators, as the VFS normalises it
 *   u64      offset of the entry's bytes from the start of the file
 *   u64      size in bytes
 * @endcode
 * The table comes last so the writer streams every entry straight to disk
 * and patches the header when it finishes. Entries are not compressed.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/vfs/vfs.hpp>

namespace core
{
    /** @brief The alignment of every entry's first byte in an archive. */
    inline constexpr std::uint64_t archive_alignment = 16;

    /** @brief The file extension of an archive, @c ".apak". */
    inline constexpr std::string_view archive_extension = ".apak";

    /** @brief Where one entry's bytes are in its archive. */
    struct archive_entry
    {
        std::uint64_t offset{0};
        std::uint64_t size{0};
    };

    /**
     * @brief Writes an archive, entry by entry, straight to disk.
     *
     * @ref open starts the file, each @ref add appends an entry's bytes, and
     * @ref finish writes the table and the header; an archive that is not
     * finished is not valid. Adding a path twice replaces nothing: the
     * second add fails.
     */
    class archive_writer
    {
    public:
        archive_writer() = default;
        archive_writer(const archive_writer&) = delete;
        archive_writer& operator=(const archive_writer&) = delete;
        ~archive_writer();

        /** @brief Creates (or truncates) the archive at @p path. False with @p error set on failure. */
        bool open(const std::filesystem::path& path, std::string& error);

        /**
         * @brief Appends @p size bytes from @p data as the entry @p relative
         *        (normalised like a VFS path).
         * @return false with @p error set when the path is empty, escapes the
         *         root or is already in the archive, or the write fails.
         */
        bool add(std::string_view relative, const void* data, std::size_t size, std::string& error);

        /** @brief Writes the table and the header and closes the file. False with @p error set on failure. */
        bool finish(std::string& error);

        /** @brief The entries added so far, by path. */
        const std::map<std::string, archive_entry, std::less<>>& entries() const noexcept
        {
            return m_entries;
        }

    private:
        std::FILE* m_file{nullptr};
        std::uint64_t m_end{0};
        std::map<std::string, archive_entry, std::less<>> m_entries;
    };

    /**
     * @brief A read-only mount over an archive: @c textures/wood.png
     *        resolves to that entry of the archive.
     *
     * Reads the table when constructed (@ref valid tells whether it could)
     * and opens the archive per read, so any number of threads read at once
     * with no lock. An archive that cannot be read mounts as empty, with the
     * reason logged.
     */
    struct archive_mount final : vfs_mount
    {
        explicit archive_mount(std::filesystem::path archive);

        /** @brief Whether the archive's header and table were read. */
        bool valid() const noexcept
        {
            return m_valid;
        }

        /** @brief The archive's file. */
        const std::filesystem::path& archive() const noexcept
        {
            return m_archive;
        }

        /** @brief Every entry, by path. */
        const std::map<std::string, archive_entry, std::less<>>& entries() const noexcept
        {
            return m_entries;
        }

        std::string describe() const override;
        bool exists(const std::string& relative) const override;
        bool read(const std::string& relative, std::vector<std::byte>& out, std::string& error) const override;
        bool read_range(const std::string& relative,
                        std::uint64_t offset,
                        std::uint64_t size,
                        std::vector<std::byte>& out,
                        std::string& error) const override;
        std::optional<std::uint64_t> file_size(const std::string& relative) const override;
        /** @brief Always empty: an archive's entries are no native files. */
        std::filesystem::path native_path(const std::string& relative) const override;
        /** @brief The archive file's own modification time, for every entry. */
        std::optional<std::filesystem::file_time_type> last_write_time(const std::string& relative) const override;
        void list(const std::string& relative, std::vector<std::string>& names) const override;

    private:
        const archive_entry* find(const std::string& relative) const;

        std::filesystem::path m_archive;
        bool m_valid{false};
        std::map<std::string, archive_entry, std::less<>> m_entries;
    };

    /**
     * @brief Writes every regular file under @p root into a new archive at
     *        @p archive, each under its path relative to @p root.
     * @return false with @p error set when the archive cannot be written or
     *         a file cannot be read.
     */
    bool write_archive_from_directory(const std::filesystem::path& root,
                                      const std::filesystem::path& archive,
                                      std::string& error);
} // namespace core
