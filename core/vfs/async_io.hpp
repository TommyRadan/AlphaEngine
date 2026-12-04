// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file async_io.hpp
 * @brief Asynchronous file reads and writes through the VFS on a dedicated
 *        I/O thread.
 *
 * File I/O blocks on the disk, not the CPU, so it runs on a thread of
 * its own rather than on the job pool's workers, which would sit idle
 * waiting for the disk while CPU work queues behind them. A read is a
 * request for a whole file or a range of it, a write a request to create
 * or replace a whole file with bytes the request owns, each with a
 * priority; the thread serves the highest priority first (the oldest
 * first among equals), and a request's priority can change, or the
 * request be cancelled, until the thread starts it. The bytes of a
 * finished read are charged to the @c io tag of core::memory until they
 * are taken, and those of a write until it finishes.
 */

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <core/export.hpp>
#include <core/memory_tracking.hpp>

namespace core
{
    struct vfs;

    /** @brief One read for @ref async_io. */
    struct io_request
    {
        /** @brief The file, as the VFS names it (relative to the mounts, or absolute). */
        std::filesystem::path path;
        /** @brief The first byte to read. */
        std::uint64_t offset{0};
        /** @brief How many bytes to read; the rest of the file from @ref offset when empty. */
        std::optional<std::uint64_t> size;
        /** @brief Higher is served first. */
        int priority{0};
    };

    /** @brief One write for @ref async_io: the whole file, created or replaced. */
    struct io_write_request
    {
        /**
         * @brief The file, as the VFS names it; written where
         *        @c vfs::write_file writes it (an absolute path is that native
         *        file), with any missing parent directory created.
         */
        std::filesystem::path path;
        /** @brief What the file holds once written; the request owns it until the write finishes. */
        std::vector<std::byte> bytes;
        /** @brief Higher is served first, among reads and writes alike. */
        int priority{0};
    };

    /** @brief Where a request stands. */
    enum class io_status : std::uint8_t
    {
        /** @brief Queued, not started: its priority can change and it can be cancelled. */
        pending,
        /** @brief Being read or written. */
        reading,
        /** @brief Finished: a read's bytes are ready, a write's file is on disk. */
        done,
        /** @brief The read or write failed; the error says why. */
        failed,
        /** @brief Cancelled before it started. */
        cancelled,
    };

    class io_ticket;

    namespace detail
    {
        struct io_state
        {
            io_request request;
            // Whether the request writes request.path rather than reading it.
            bool write{false};
            std::uint64_t sequence{0};
            std::atomic<int> priority{0};
            std::atomic<io_status> status{io_status::pending};
            // A read's bytes, written by the I/O thread before status
            // leaves reading and read by the owner once ready() is true; a
            // write's bytes, handed in by the owner and released by the I/O
            // thread once written.
            std::vector<std::byte> bytes;
            memory::tracked_block accounted;
            std::string error;
            std::function<void(io_ticket&)> completion;
            std::mutex mutex;
            std::condition_variable finished;
        };
    } // namespace detail

    /**
     * @brief A request handed to @ref async_io, shared between its owner and
     *        the I/O thread. Cheap to copy; every copy names the same read.
     */
    class ALPHA_API io_ticket
    {
    public:
        io_ticket() = default;
        explicit io_ticket(std::shared_ptr<detail::io_state> state) : m_state{std::move(state)} {}

        /** @brief Whether the ticket names a request. */
        bool valid() const noexcept
        {
            return m_state != nullptr;
        }

        /** @brief Where the request stands. */
        io_status status() const noexcept;

        /** @brief Whether the request has finished: done, failed or cancelled. */
        bool ready() const noexcept;

        /** @brief Blocks until the request has finished. */
        void wait() const;

        /**
         * @brief Takes the bytes of a done request, leaving the ticket with
         *        none (and their charge to the @c io tag released). Empty
         *        unless the request is done.
         */
        std::vector<std::byte> take_bytes();

        /** @brief Why a failed request failed; empty otherwise. */
        std::string error() const;

        /** @brief The request as it was made; for a write, its path and priority. */
        const io_request& request() const;

        /** @brief Whether the request is a write (@ref async_io::write). */
        bool is_write() const noexcept;

        /** @brief Changes the priority of a request the thread has not started; no effect after. */
        void set_priority(int priority) noexcept;

        /** @brief Cancels the request if the thread has not started it. Whether it was cancelled. */
        bool cancel() noexcept;

    private:
        std::shared_ptr<detail::io_state> m_state;
    };

    /**
     * @brief The I/O thread: reads requested files and ranges, and writes
     *        requested files, through a @ref vfs, one at a time, by priority.
     *
     * Thread-safe: any thread may submit, re-prioritise, cancel and wait.
     * The destructor cancels every request not yet started and joins the
     * thread after the one being read finishes.
     */
    class ALPHA_API async_io
    {
    public:
        /** @brief Runs on the I/O thread when a request finishes (done or failed), with its ticket. */
        using completion = std::function<void(io_ticket&)>;

        /** @brief Starts the I/O thread, reading through @p files. */
        explicit async_io(vfs& files);
        ~async_io();

        async_io(const async_io&) = delete;
        async_io& operator=(const async_io&) = delete;

        /**
         * @brief Queues @p request. @p done, when set, runs on the I/O thread
         *        once the read finishes (not when it is cancelled); it should
         *        be brief and hand heavy work on, to the job pool say.
         */
        io_ticket read(io_request request, completion done = {});

        /**
         * @brief Queues @p request, which writes its bytes to its file. The
         *        ticket is done once the file is written and failed (with the
         *        reason) when it could not be; it carries no bytes. @p done,
         *        when set, runs on the I/O thread once the write finishes (not
         *        when it is cancelled), as a read's does.
         */
        io_ticket write(io_write_request request, completion done = {});

        /** @brief Requests queued and not yet started, cancelled ones excluded. */
        std::size_t pending() const;

        /** @brief Bytes read since the thread started. */
        std::uint64_t bytes_read() const noexcept
        {
            return m_bytes_read.load(std::memory_order_relaxed);
        }

        /** @brief Bytes written since the thread started. */
        std::uint64_t bytes_written() const noexcept
        {
            return m_bytes_written.load(std::memory_order_relaxed);
        }

        /** @brief Blocks until no request is queued or being served. */
        void wait_idle();

    private:
        void run();
        // Queues @p state; the caller made it.
        io_ticket submit(std::shared_ptr<detail::io_state> state);
        // Serves one read or write; fills the state's bytes or error.
        bool serve(detail::io_state& state, std::vector<std::byte>& bytes, std::string& error);
        // The queued request to serve next, removed from the queue; null
        // when the thread should stop. Called with m_mutex held.
        std::shared_ptr<detail::io_state> next(std::unique_lock<std::mutex>& lock);

        vfs& m_files;
        mutable std::mutex m_mutex;
        std::condition_variable m_wake;
        std::condition_variable m_idle;
        std::vector<std::shared_ptr<detail::io_state>> m_queue;
        std::uint64_t m_sequence{0};
        bool m_busy{false};
        bool m_stopping{false};
        std::atomic<std::uint64_t> m_bytes_read{0};
        std::atomic<std::uint64_t> m_bytes_written{0};
        std::thread m_thread;
    };
} // namespace core
