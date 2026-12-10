// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/backend/d3d12/d3d12_deferred_releases.hpp>

#include <algorithm>
#include <limits>
#include <utility>

namespace rendering_engine::gpu::backend::d3d12
{
    uint64_t deferred_releases::list_opened()
    {
        const uint64_t serial = ++m_lists_opened;
        m_recording.insert(serial);
        return serial;
    }

    void deferred_releases::list_left(uint64_t serial, uint64_t fence_value)
    {
        m_recording.erase(serial);
        const uint64_t oldest = m_recording.empty() ? std::numeric_limits<uint64_t>::max() : *m_recording.begin();
        while (!m_held.empty() && m_held.front().opened < oldest)
        {
            std::function<void()> release = std::move(m_held.front().release);
            m_held.pop_front();
            wait_for(std::move(release), fence_value);
        }
    }

    void deferred_releases::defer(std::function<void()> release, uint64_t next_fence_value)
    {
        if (!release)
        {
            return;
        }
        if (m_recording.empty())
        {
            wait_for(std::move(release), next_fence_value);
            return;
        }
        m_held.push_back(held_release{m_lists_opened, std::move(release)});
    }

    void deferred_releases::release_completed(uint64_t completed)
    {
        while (!m_waiting.empty() && m_waiting.front().fence_value <= completed)
        {
            // Taken off the queue first: a release may defer another.
            std::function<void()> release = std::move(m_waiting.front().release);
            m_waiting.pop_front();
            release();
        }
    }

    void deferred_releases::release_all()
    {
        while (!m_waiting.empty() || !m_held.empty())
        {
            std::function<void()> release;
            if (!m_waiting.empty())
            {
                release = std::move(m_waiting.front().release);
                m_waiting.pop_front();
            }
            else
            {
                release = std::move(m_held.front().release);
                m_held.pop_front();
            }
            release();
        }
    }

    void deferred_releases::wait_for(std::function<void()> release, uint64_t fence_value)
    {
        // After every release of the same value, so equal values run in
        // the order they were made.
        const auto at =
            std::upper_bound(m_waiting.begin(),
                             m_waiting.end(),
                             fence_value,
                             [](uint64_t value, const waiting_release& entry) { return value < entry.fence_value; });
        m_waiting.insert(at, waiting_release{fence_value, std::move(release)});
    }
} // namespace rendering_engine::gpu::backend::d3d12
