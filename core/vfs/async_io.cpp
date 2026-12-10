// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "vfs"

#include <core/vfs/async_io.hpp>

#include <algorithm>
#include <utility>

#include <core/log.hpp>
#include <core/profiler.hpp>
#include <core/vfs/vfs.hpp>

namespace core
{
    io_status io_ticket::status() const noexcept
    {
        return m_state != nullptr ? m_state->status.load(std::memory_order_acquire) : io_status::cancelled;
    }

    bool io_ticket::ready() const noexcept
    {
        const io_status current = status();
        return current == io_status::done || current == io_status::failed || current == io_status::cancelled;
    }

    void io_ticket::wait() const
    {
        if (m_state == nullptr)
        {
            return;
        }
        async_io* server = nullptr;
        {
            std::lock_guard lock{m_state->mutex};
            server = m_state->server;
        }
        if (server != nullptr)
        {
            // No I/O thread to wait for: serve the queue here until this
            // request is ready.
            server->serve_until(*m_state);
            return;
        }
        std::unique_lock lock{m_state->mutex};
        m_state->finished.wait(lock, [this] { return ready(); });
    }

    std::vector<std::byte> io_ticket::take_bytes()
    {
        if (status() != io_status::done)
        {
            return {};
        }
        std::lock_guard lock{m_state->mutex};
        m_state->accounted.release();
        return std::exchange(m_state->bytes, {});
    }

    std::string io_ticket::error() const
    {
        if (status() != io_status::failed)
        {
            return {};
        }
        std::lock_guard lock{m_state->mutex};
        return m_state->error;
    }

    const io_request& io_ticket::request() const
    {
        static const io_request none{};
        if (m_state == nullptr)
        {
            return none;
        }
        return m_state->request;
    }

    bool io_ticket::is_write() const noexcept
    {
        return m_state != nullptr && m_state->write;
    }

    void io_ticket::set_priority(int priority) noexcept
    {
        if (m_state != nullptr)
        {
            m_state->priority.store(priority, std::memory_order_relaxed);
        }
    }

    bool io_ticket::cancel() noexcept
    {
        if (m_state == nullptr)
        {
            return false;
        }
        io_status expected = io_status::pending;
        if (!m_state->status.compare_exchange_strong(expected, io_status::cancelled, std::memory_order_acq_rel))
        {
            return false;
        }
        std::lock_guard lock{m_state->mutex};
        m_state->completion = nullptr;
        m_state->server = nullptr;
        m_state->finished.notify_all();
        return true;
    }

    async_io::async_io(vfs& files, bool threaded) : m_files{files}
    {
        if (threaded)
        {
            m_thread = std::thread{[this] { run(); }};
        }
    }

    async_io::~async_io()
    {
        {
            std::lock_guard lock{m_mutex};
            m_stopping = true;
        }
        m_wake.notify_all();
        if (m_thread.joinable())
        {
            m_thread.join();
        }
        for (const std::shared_ptr<detail::io_state>& state : m_queue)
        {
            io_ticket{state}.cancel();
        }
    }

    io_ticket async_io::read(io_request request, completion done)
    {
        auto state = std::make_shared<detail::io_state>();
        state->priority.store(request.priority, std::memory_order_relaxed);
        state->request = std::move(request);
        state->completion = std::move(done);
        return submit(std::move(state));
    }

    io_ticket async_io::write(io_write_request request, completion done)
    {
        auto state = std::make_shared<detail::io_state>();
        state->priority.store(request.priority, std::memory_order_relaxed);
        state->request = io_request{.path = std::move(request.path), .priority = request.priority};
        state->write = true;
        state->accounted = memory::tracked_block{memory::tag::io, request.bytes.size()};
        state->bytes = std::move(request.bytes);
        state->completion = std::move(done);
        return submit(std::move(state));
    }

    io_ticket async_io::submit(std::shared_ptr<detail::io_state> state)
    {
        {
            std::lock_guard lock{m_mutex};
            state->sequence = m_sequence++;
            if (!threaded())
            {
                state->server = this;
            }
            m_queue.push_back(state);
        }
        m_wake.notify_one();
        return io_ticket{std::move(state)};
    }

    std::size_t async_io::pending() const
    {
        std::lock_guard lock{m_mutex};
        return static_cast<std::size_t>(
            std::count_if(m_queue.begin(),
                          m_queue.end(),
                          [](const std::shared_ptr<detail::io_state>& state)
                          { return state->status.load(std::memory_order_acquire) == io_status::pending; }));
    }

    void async_io::wait_idle()
    {
        if (!threaded())
        {
            serve_pending();
            return;
        }
        std::unique_lock lock{m_mutex};
        m_idle.wait(lock, [this] { return m_queue.empty() && !m_busy; });
    }

    std::shared_ptr<detail::io_state> async_io::take_next()
    {
        for (;;)
        {
            // Cancelled requests leave the queue without being served.
            std::erase_if(m_queue,
                          [](const std::shared_ptr<detail::io_state>& state)
                          { return state->status.load(std::memory_order_acquire) == io_status::cancelled; });
            if (m_queue.empty())
            {
                return nullptr;
            }
            // The highest priority first, the oldest among equals.
            auto best = m_queue.begin();
            for (auto it = std::next(best); it != m_queue.end(); ++it)
            {
                const int priority = (*it)->priority.load(std::memory_order_relaxed);
                const int best_priority = (*best)->priority.load(std::memory_order_relaxed);
                if (priority > best_priority || (priority == best_priority && (*it)->sequence < (*best)->sequence))
                {
                    best = it;
                }
            }
            std::shared_ptr<detail::io_state> state = *best;
            m_queue.erase(best);
            io_status expected = io_status::pending;
            if (state->status.compare_exchange_strong(expected, io_status::reading, std::memory_order_acq_rel))
            {
                return state;
            }
        }
    }

    bool async_io::serve(detail::io_state& state, std::vector<std::byte>& bytes, std::string& error)
    {
        const io_request& request = state.request;
        if (state.write)
        {
            PROFILE_SCOPE("io write");
            // The owner handed the bytes over before queueing, and nothing
            // touches them until the status leaves reading.
            const bool written = m_files.write_file(request.path, state.bytes.data(), state.bytes.size(), &error);
            if (written)
            {
                m_bytes_written.fetch_add(state.bytes.size(), std::memory_order_relaxed);
            }
            return written;
        }
        PROFILE_SCOPE("io read");
        bool ok = false;
        if (request.size.has_value())
        {
            ok = m_files.read_file_range(request.path, request.offset, *request.size, bytes, &error);
        }
        else if (request.offset == 0)
        {
            ok = m_files.read_file(request.path, bytes, &error);
        }
        else if (const std::optional<std::uint64_t> size = m_files.file_size(request.path);
                 size.has_value() && *size >= request.offset)
        {
            ok = m_files.read_file_range(request.path, request.offset, *size - request.offset, bytes, &error);
        }
        else
        {
            error = "no such file, or the offset is past its end";
        }
        m_bytes_read.fetch_add(bytes.size(), std::memory_order_relaxed);
        return ok;
    }

    void async_io::finish(const std::shared_ptr<detail::io_state>& state)
    {
        std::vector<std::byte> bytes;
        std::string error;
        const bool ok = serve(*state, bytes, error);
        std::function<void(io_ticket&)> completion;
        {
            std::lock_guard state_lock{state->mutex};
            if (state->write)
            {
                // The bytes were the write's; they go once written.
                state->accounted.release();
                state->bytes = {};
            }
            else if (ok)
            {
                state->accounted = memory::tracked_block{memory::tag::io, bytes.size()};
                state->bytes = std::move(bytes);
            }
            if (!ok)
            {
                state->error = error.empty() ? (state->write ? "write failed" : "read failed") : error;
            }
            completion = std::move(state->completion);
            state->server = nullptr;
            state->status.store(ok ? io_status::done : io_status::failed, std::memory_order_release);
            state->finished.notify_all();
        }
        if (completion)
        {
            io_ticket ticket{state};
            completion(ticket);
        }
    }

    void async_io::run()
    {
        PROFILE_THREAD("io");
        std::unique_lock lock{m_mutex};
        for (;;)
        {
            if (m_stopping)
            {
                break;
            }
            std::shared_ptr<detail::io_state> state = take_next();
            if (state == nullptr)
            {
                m_idle.notify_all();
                m_wake.wait(lock);
                continue;
            }
            m_busy = true;
            lock.unlock();
            finish(state);
            lock.lock();
            m_busy = false;
        }
        m_idle.notify_all();
    }

    void async_io::serve_pending()
    {
        if (threaded())
        {
            return;
        }
        for (;;)
        {
            std::shared_ptr<detail::io_state> state;
            {
                std::lock_guard lock{m_mutex};
                state = take_next();
            }
            if (state == nullptr)
            {
                return;
            }
            finish(state);
        }
    }

    void async_io::serve_until(const detail::io_state& target)
    {
        while (target.status.load(std::memory_order_acquire) == io_status::pending)
        {
            std::shared_ptr<detail::io_state> state;
            {
                std::lock_guard lock{m_mutex};
                state = take_next();
            }
            if (state == nullptr)
            {
                return;
            }
            finish(state);
        }
    }
} // namespace core
