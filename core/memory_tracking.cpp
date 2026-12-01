// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/memory_tracking.hpp>

#include <atomic>

namespace core::memory
{
    namespace
    {
        struct counter
        {
            std::atomic<std::int64_t> bytes{0};
            std::atomic<std::int64_t> allocations{0};
            std::atomic<std::int64_t> peak_bytes{0};
        };

        std::array<counter, tag_count> g_counters{};

        counter& counter_for(tag t) noexcept
        {
            const auto index = static_cast<std::size_t>(t);
            return g_counters[index < tag_count ? index : static_cast<std::size_t>(tag::other)];
        }

        void raise_peak(counter& c, std::int64_t live) noexcept
        {
            std::int64_t peak = c.peak_bytes.load(std::memory_order_relaxed);
            while (live > peak && !c.peak_bytes.compare_exchange_weak(peak, live, std::memory_order_relaxed))
            {
            }
        }
    } // namespace

    std::string_view tag_name(tag t) noexcept
    {
        switch (t)
        {
        case tag::audio:
            return "audio";
        case tag::physics:
            return "physics";
        case tag::scripting:
            return "scripting";
        case tag::io:
            return "io";
        case tag::other:
        case tag::count:
            break;
        }
        return "other";
    }

    void record_allocation(tag t, std::size_t bytes) noexcept
    {
        counter& c = counter_for(t);
        const auto delta = static_cast<std::int64_t>(bytes);
        const std::int64_t live = c.bytes.fetch_add(delta, std::memory_order_relaxed) + delta;
        c.allocations.fetch_add(1, std::memory_order_relaxed);
        raise_peak(c, live);
    }

    void record_free(tag t, std::size_t bytes) noexcept
    {
        counter& c = counter_for(t);
        c.bytes.fetch_sub(static_cast<std::int64_t>(bytes), std::memory_order_relaxed);
        c.allocations.fetch_sub(1, std::memory_order_relaxed);
    }

    void record_resize(tag t, std::size_t old_bytes, std::size_t new_bytes) noexcept
    {
        counter& c = counter_for(t);
        const std::int64_t delta = static_cast<std::int64_t>(new_bytes) - static_cast<std::int64_t>(old_bytes);
        const std::int64_t live = c.bytes.fetch_add(delta, std::memory_order_relaxed) + delta;
        raise_peak(c, live);
    }

    tag_stats stats(tag t) noexcept
    {
        const counter& c = counter_for(t);
        tag_stats result;
        result.bytes = c.bytes.load(std::memory_order_relaxed);
        result.allocations = c.allocations.load(std::memory_order_relaxed);
        result.peak_bytes = c.peak_bytes.load(std::memory_order_relaxed);
        return result;
    }

    std::array<tag_stats, tag_count> all_stats() noexcept
    {
        std::array<tag_stats, tag_count> result{};
        for (std::size_t i = 0; i < tag_count; ++i)
        {
            result[i] = stats(static_cast<tag>(i));
        }
        return result;
    }

    void reset_peaks() noexcept
    {
        for (counter& c : g_counters)
        {
            c.peak_bytes.store(c.bytes.load(std::memory_order_relaxed), std::memory_order_relaxed);
        }
    }
} // namespace core::memory
