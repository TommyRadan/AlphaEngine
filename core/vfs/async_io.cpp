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
        m_state->finished.notify_all();
        return true;
    }

    async_io::async_io(vfs& files) : m_files{files}
    {
        m_thread = std::thread{[this] { run(); }};
    }

    async_io::~async_io()
    {
        {
            std::lock_guard lock{m_mutex};
            m_stopping = true;
        }
        m_wake.notify_all();
        m_thread.join();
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
        {
            std::lock_guard lock{m_mutex};
            state->sequence = m_sequence++;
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
        std::unique_lock lock{m_mutex};
        m_idle.wait(lock, [this] { return m_queue.empty() && !m_busy; });
    }

    std::shared_ptr<detail::io_state> async_io::next(std::unique_lock<std::mutex>& lock)
    {
        for (;;)
        {
            // Cancelled requests leave the queue as the thread comes to them.
            std::erase_if(m_queue,
                          [](const std::shared_ptr<detail::io_state>& state)
                          { return state->status.load(std::memory_order_acquire) == io_status::cancelled; });
            if (m_stopping)
            {
                return nullptr;
            }
            if (m_queue.empty())
            {
                m_idle.notify_all();
                m_wake.wait(lock);
                continue;
            }
            // Highest priority first, the oldest first among equals. The
            // priorities can change at any time, so the queue is scanned
            // rather than kept sorted.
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

    void async_io::run()
    {
        PROFILE_THREAD("io");
        std::unique_lock lock{m_mutex};
        for (;;)
        {
            std::shared_ptr<detail::io_state> state = next(lock);
            if (state == nullptr)
            {
                break;
            }
            m_busy = true;
            lock.unlock();
            {
                PROFILE_SCOPE("io read");
                const io_request& request = state->request;
                std::vector<std::byte> bytes;
                std::string error;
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
                std::function<void(io_ticket&)> completion;
                {
                    std::lock_guard state_lock{state->mutex};
                    if (ok)
                    {
                        state->accounted = memory::tracked_block{memory::tag::io, bytes.size()};
                        state->bytes = std::move(bytes);
                    }
                    else
                    {
                        state->error = error.empty() ? "read failed" : error;
                    }
                    completion = std::move(state->completion);
                    state->status.store(ok ? io_status::done : io_status::failed, std::memory_order_release);
                    state->finished.notify_all();
                }
                if (completion)
                {
                    io_ticket ticket{state};
                    completion(ticket);
                }
            }
            lock.lock();
            m_busy = false;
        }
        m_idle.notify_all();
    }
} // namespace core
