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
 *   u32      version (2)
 *   u32      entry count
 *   u32      removed path count (0 in version 1)
 *   u64      table offset
 *   u64      table size in bytes
 *   u64      removed table offset (0 in version 1)
 * data
 *   each entry's bytes, stored as they are, starting on a multiple of
 *   @ref archive_alignment
 * table, at the table offset, one record per entry in path order
 *   u32      path length in bytes
 *   char[]   path: UTF-8, relative, '/' separators, as the VFS normalises it
 *   u64      offset of the entry's bytes from the start of the file
 *   u64      size in bytes
 * removed table, at the removed table offset to the end of the file, one
 * record per removed path in path order
 *   u32      path length in bytes
 *   char[]   path, normalised as an entry's
 * @endcode
 * The tables come last so the writer streams every entry straight to disk
 * and patches the header when it finishes. Entries are not compressed.
 *
 * A removed path is one a content patch takes away (assets/cook.hpp): the
 * archive holds no entry there, and mounted above the content it patches it
 * hides the file a lower mount holds at that path (@ref vfs_mount::removes).
 * Version 1, without the removed table, still reads.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <core/vfs/byte_source.hpp>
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

        /**
         * @brief Records @p relative (normalised like a VFS path) as removed:
         *        the archive hides a lower mount's file there.
         * @return false with @p error set when the path is empty, escapes the
         *         root, or is already an entry or removed.
         */
        bool remove(std::string_view relative, std::string& error);

        /** @brief Writes the tables and the header and closes the file. False with @p error set on failure. */
        bool finish(std::string& error);

        /** @brief The entries added so far, by path. */
        const std::map<std::string, archive_entry, std::less<>>& entries() const noexcept
        {
            return m_entries;
        }

        /** @brief The paths removed so far. */
        const std::set<std::string, std::less<>>& removed() const noexcept
        {
            return m_removed;
        }

    private:
        std::FILE* m_file{nullptr};
        std::uint64_t m_end{0};
        std::map<std::string, archive_entry, std::less<>> m_entries;
        std::set<std::string, std::less<>> m_removed;
    };

    /**
     * @brief A read-only mount over an archive: @c textures/wood.png
     *        resolves to that entry of the archive.
     *
     * Reads the header and the table once, when constructed (@ref valid
     * tells whether it could), and then each read is one read of the
     * archive's bytes, through a @ref byte_source: the archive's file, opened
     * per read, so any number of threads read at once with no lock, or any
     * other source of its bytes (bytes in memory, a file fetched by range in
     * the web build). An archive that cannot be read mounts as empty, with
     * the reason logged.
     */
    struct archive_mount final : vfs_mount
    {
        /** @brief The archive in the file @p archive. */
        explicit archive_mount(std::filesystem::path archive);

        /** @brief The archive whose bytes @p source reads. */
        explicit archive_mount(std::shared_ptr<const byte_source> source);

        /** @brief Whether the archive's header and table were read. */
        bool valid() const noexcept
        {
            return m_valid;
        }

        /** @brief The archive's file, or an empty path for one read through another source. */
        const std::filesystem::path& archive() const noexcept
        {
            return m_archive;
        }

        /** @brief Every entry, by path. */
        const std::map<std::string, archive_entry, std::less<>>& entries() const noexcept
        {
            return m_entries;
        }

        /** @brief Every path the archive removes. */
        const std::set<std::string, std::less<>>& removed() const noexcept
        {
            return m_removed;
        }

        std::string describe() const override;
        bool exists(const std::string& relative) const override;
        bool removes(const std::string& relative) const override;
        bool read(const std::string& relative, std::vector<std::byte>& out, std::string& error) const override;
        bool read_range(const std::string& relative,
                        std::uint64_t offset,
                        std::uint64_t size,
                        std::vector<std::byte>& out,
                        std::string& error) const override;
        std::optional<std::uint64_t> file_size(const std::string& relative) const override;
        /** @brief Fetches the entry's range through the archive's source, where it is not ready yet. */
        bool fetch(const std::string& relative,
                   std::uint64_t offset,
                   std::optional<std::uint64_t> size,
                   const std::function<void(bool ok, const std::string& error)>& done) const override;
        /** @brief Always empty: an archive's entries are no native files. */
        std::filesystem::path native_path(const std::string& relative) const override;
        /** @brief The archive's own modification time, for every entry, where its source tells it. */
        std::optional<std::filesystem::file_time_type> last_write_time(const std::string& relative) const override;
        void list(const std::string& relative, std::vector<std::string>& names) const override;

    private:
        const archive_entry* find(const std::string& relative) const;
        void read_table();

        std::filesystem::path m_archive;
        std::shared_ptr<const byte_source> m_source;
        bool m_valid{false};
        std::map<std::string, archive_entry, std::less<>> m_entries;
        std::set<std::string, std::less<>> m_removed;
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
