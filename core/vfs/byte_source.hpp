// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file byte_source.hpp
 * @brief A blob of bytes read by range, the bytes a packed archive
 *        (@ref archive_mount) reads: a local file, bytes in memory, or, in the
 *        web build, a file fetched over HTTP by range (platform/).
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace core
{
    /**
     * @brief A blob of bytes read by range.
     *
     * Any number of threads read one source at once, so a source keeps no
     * state a read changes.
     */
    struct byte_source
    {
        byte_source() = default;
        byte_source(const byte_source&) = delete;
        byte_source& operator=(const byte_source&) = delete;
        virtual ~byte_source() = default;

        /** @brief What a message names the source by: a path, a URL. */
        virtual std::string describe() const = 0;

        /** @brief The blob's size in bytes, or nothing when it cannot be had. */
        virtual std::optional<std::uint64_t> size() const = 0;

        /**
         * @brief Reads the @p size bytes from @p offset into @p out, replacing
         *        what it held.
         * @return false with @p error set when the range cannot be read whole.
         */
        virtual bool
        read(std::uint64_t offset, std::uint64_t size, std::vector<std::byte>& out, std::string& error) const = 0;

        /** @brief When the blob last changed, or nothing where the source cannot tell. */
        virtual std::optional<std::filesystem::file_time_type> last_write_time() const
        {
            return std::nullopt;
        }
    };

    /** @brief A local file, opened for each read, so threads read it at once with no lock. */
    struct file_byte_source final : byte_source
    {
        explicit file_byte_source(std::filesystem::path path);

        /** @brief The file. */
        const std::filesystem::path& path() const noexcept
        {
            return m_path;
        }

        std::string describe() const override;
        std::optional<std::uint64_t> size() const override;
        bool
        read(std::uint64_t offset, std::uint64_t size, std::vector<std::byte>& out, std::string& error) const override;
        std::optional<std::filesystem::file_time_type> last_write_time() const override;

    private:
        std::filesystem::path m_path;
    };

    /** @brief Bytes held in memory, which never change: a test's, or bytes fetched ahead. */
    struct memory_byte_source final : byte_source
    {
        /** @brief The source of @p bytes, named @p name in messages. */
        explicit memory_byte_source(std::vector<std::byte> bytes, std::string name = "memory");

        std::string describe() const override;
        std::optional<std::uint64_t> size() const override;
        bool
        read(std::uint64_t offset, std::uint64_t size, std::vector<std::byte>& out, std::string& error) const override;

    private:
        std::vector<std::byte> m_bytes;
        std::string m_name;
    };
} // namespace core
