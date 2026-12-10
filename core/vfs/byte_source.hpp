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
#include <functional>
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

        /**
         * @brief Whether a @ref read of the @p size bytes from @p offset is
         *        served without waiting for them to arrive: always for a local
         *        file or bytes in memory; for a fetch over HTTP, once they have
         *        been fetched.
         */
        virtual bool ready(std::uint64_t offset, std::uint64_t size) const
        {
            (void)offset;
            (void)size;
            return true;
        }

        /** @brief What a fetch ahead (@ref fetch) reports as it ends: whether it got the bytes, else why not. */
        using fetched = std::function<void(bool ok, const std::string& error)>;

        /**
         * @brief Starts fetching the @p size bytes from @p offset ahead of a
         *        read, so that a later @ref read of them is served at once, on
         *        any thread; @p done is called when they arrive or the fetch
         *        fails, between frames on the thread that serves the source's
         *        callbacks (the browser's main thread).
         * @return false, with nothing started and @p done never called, when
         *         the source has nothing to fetch (@ref ready).
         */
        virtual bool fetch(std::uint64_t offset, std::uint64_t size, const fetched& /*done*/) const
        {
            (void)offset;
            (void)size;
            return false;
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
