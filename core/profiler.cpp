// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/profiler.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/log.hpp>
#include <core/os/os.hpp>

namespace
{
    // One thread's ring. The owning thread writes it, a snapshot reads it, both under the lock.
    struct thread_buffer
    {
        std::mutex mutex;
        std::vector<core::profiler::zone_record> ring;
        std::size_t next{0};
        std::size_t count{0};
        std::uint64_t dropped{0};
        std::uint32_t id{0};
        std::string name;
    };

    struct registry
    {
        std::mutex mutex;
        std::vector<std::shared_ptr<thread_buffer>> threads;
        std::uint32_t next_id{0};

        std::mutex frames_mutex;
        std::vector<core::profiler::frame_marker> frames;
        std::size_t frames_next{0};
        std::size_t frames_stored{0};
        std::uint64_t frame_count{0};

        // Each counter's ring, in the order the counters were first recorded.
        struct counter_ring
        {
            const char* name{nullptr};
            std::vector<core::profiler::counter_sample> samples;
            std::size_t next{0};
            std::size_t stored{0};
        };
        std::mutex counters_mutex;
        std::vector<counter_ring> counters;

        std::atomic<bool> recording{true};
        const std::chrono::steady_clock::time_point epoch{std::chrono::steady_clock::now()};
    };

    // Never destroyed: worker threads may still record while static destructors run at exit.
    registry& state()
    {
        static registry* const instance = new registry{};
        return *instance;
    }

    // The calling thread's ring; the registry keeps it alive after the thread exits.
    thread_local std::shared_ptr<thread_buffer> t_buffer;

    // Nesting depth of the calling thread's open zones.
    thread_local std::uint32_t t_depth = 0;

    thread_buffer& this_thread_buffer()
    {
        if (t_buffer == nullptr)
        {
            auto buffer = std::make_shared<thread_buffer>();
            registry& s = state();
            std::lock_guard<std::mutex> lock{s.mutex};
            buffer->id = s.next_id++;
            buffer->name = "thread " + std::to_string(buffer->id);
            s.threads.push_back(buffer);
            t_buffer = std::move(buffer);
        }
        return *t_buffer;
    }

    // Microseconds, the Trace Event Format's unit, from nanoseconds.
    double to_microseconds(std::uint64_t nanoseconds)
    {
        return static_cast<double>(nanoseconds) / 1000.0;
    }
} // namespace

std::uint64_t core::profiler::now_ns() noexcept
{
    const auto elapsed = std::chrono::steady_clock::now() - state().epoch;
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
}

void core::profiler::set_recording(bool recording) noexcept
{
    state().recording.store(recording, std::memory_order_relaxed);
}

bool core::profiler::recording() noexcept
{
    return state().recording.load(std::memory_order_relaxed);
}

void core::profiler::set_thread_name(std::string_view name)
{
    thread_buffer& buffer = this_thread_buffer();
    std::lock_guard<std::mutex> lock{buffer.mutex};
    buffer.name.assign(name);
}

void core::profiler::record_zone(const char* name,
                                 std::uint64_t begin_ns,
                                 std::uint64_t end_ns,
                                 std::uint32_t depth) noexcept
{
    if (!recording())
    {
        return;
    }
    try
    {
        thread_buffer& buffer = this_thread_buffer();
        std::lock_guard<std::mutex> lock{buffer.mutex};
        if (buffer.ring.empty())
        {
            buffer.ring.resize(zones_per_thread);
        }
        buffer.ring[buffer.next] = zone_record{name, begin_ns, end_ns, depth};
        buffer.next = (buffer.next + 1) % buffer.ring.size();
        if (buffer.count < buffer.ring.size())
        {
            ++buffer.count;
        }
        else
        {
            ++buffer.dropped;
        }
    }
    catch (...) // NOLINT(bugprone-empty-catch): dropping the zone is the handling.
    {
        // Out of memory for the ring: the zone is lost, the code it measured is not.
    }
}

void core::profiler::mark_frame() noexcept
{
    if (!recording())
    {
        return;
    }
    registry& s = state();
    const std::uint64_t time = now_ns();
    try
    {
        std::lock_guard<std::mutex> lock{s.frames_mutex};
        if (s.frames.empty())
        {
            s.frames.resize(frames_kept);
        }
        ++s.frame_count;
        s.frames[s.frames_next] = frame_marker{s.frame_count, time};
        s.frames_next = (s.frames_next + 1) % s.frames.size();
        s.frames_stored = std::min(s.frames_stored + 1, s.frames.size());
    }
    catch (...) // NOLINT(bugprone-empty-catch): dropping the marker is the handling.
    {
        // As in record_zone: a marker that cannot be stored is dropped.
    }
}

void core::profiler::record_counter(const char* name, double value) noexcept
{
    if (!recording() || name == nullptr)
    {
        return;
    }
    registry& s = state();
    const std::uint64_t time = now_ns();
    try
    {
        std::lock_guard<std::mutex> lock{s.counters_mutex};
        auto ring = std::find_if(s.counters.begin(),
                                 s.counters.end(),
                                 [name](const registry::counter_ring& each)
                                 { return each.name == name || std::strcmp(each.name, name) == 0; });
        if (ring == s.counters.end())
        {
            if (s.counters.size() >= counters_kept)
            {
                return;
            }
            ring = s.counters.insert(s.counters.end(), registry::counter_ring{name, {}, 0, 0});
            ring->samples.resize(counter_samples_kept);
        }
        ring->samples[ring->next] = counter_sample{time, value};
        ring->next = (ring->next + 1) % ring->samples.size();
        ring->stored = std::min(ring->stored + 1, ring->samples.size());
    }
    catch (...) // NOLINT(bugprone-empty-catch): dropping the sample is the handling.
    {
        // As in record_zone: a sample that cannot be stored is dropped.
    }
}

core::profiler::capture core::profiler::snapshot(std::uint64_t since_ns)
{
    registry& s = state();
    std::vector<std::shared_ptr<thread_buffer>> threads;
    {
        std::lock_guard<std::mutex> lock{s.mutex};
        threads = s.threads;
    }

    capture result;
    result.threads.reserve(threads.size());
    for (const std::shared_ptr<thread_buffer>& buffer : threads)
    {
        thread_capture& thread = result.threads.emplace_back();
        std::lock_guard<std::mutex> lock{buffer->mutex};
        thread.id = buffer->id;
        thread.name = buffer->name;
        thread.dropped = buffer->dropped;
        // A thread records its zones as they end, so the ring is in end order: walk back from the newest to the
        // first that ended before since_ns.
        std::size_t kept = 0;
        while (kept < buffer->count)
        {
            const std::size_t index = (buffer->next + buffer->ring.size() - 1 - kept) % buffer->ring.size();
            if (buffer->ring[index].end_ns < since_ns)
            {
                break;
            }
            ++kept;
        }
        thread.zones.reserve(kept);
        for (std::size_t i = kept; i > 0; --i)
        {
            thread.zones.push_back(buffer->ring[(buffer->next + buffer->ring.size() - i) % buffer->ring.size()]);
        }
        // The ring is in the order zones ended; a parent ends after its children but begins before them.
        std::stable_sort(thread.zones.begin(),
                         thread.zones.end(),
                         [](const zone_record& a, const zone_record& b)
                         { return a.begin_ns != b.begin_ns ? a.begin_ns < b.begin_ns : a.depth < b.depth; });
    }
    std::sort(result.threads.begin(),
              result.threads.end(),
              [](const thread_capture& a, const thread_capture& b) { return a.id < b.id; });

    {
        std::lock_guard<std::mutex> lock{s.frames_mutex};
        const std::size_t kept = s.frames_stored;
        const std::size_t start = kept < s.frames.size() ? 0 : s.frames_next;
        result.frames.reserve(kept);
        for (std::size_t i = 0; i < kept; ++i)
        {
            const frame_marker& marker = s.frames[(start + i) % s.frames.size()];
            if (marker.time_ns >= since_ns)
            {
                result.frames.push_back(marker);
            }
        }
    }
    {
        std::lock_guard<std::mutex> lock{s.counters_mutex};
        result.counters.reserve(s.counters.size());
        for (const registry::counter_ring& ring : s.counters)
        {
            counter_capture& counter = result.counters.emplace_back();
            counter.name = ring.name;
            const std::size_t start = ring.stored < ring.samples.size() ? 0 : ring.next;
            for (std::size_t i = 0; i < ring.stored; ++i)
            {
                const counter_sample& sample = ring.samples[(start + i) % ring.samples.size()];
                if (sample.time_ns >= since_ns)
                {
                    counter.samples.push_back(sample);
                }
            }
        }
    }
    return result;
}

std::vector<core::profiler::frame_marker> core::profiler::recent_frames(std::size_t count)
{
    registry& s = state();
    std::lock_guard<std::mutex> lock{s.frames_mutex};
    const std::size_t kept = s.frames_stored;
    const std::size_t wanted = std::min(count, kept);
    std::vector<frame_marker> result;
    result.reserve(wanted);
    for (std::size_t i = wanted; i > 0; --i)
    {
        result.push_back(s.frames[(s.frames_next + s.frames.size() - i) % s.frames.size()]);
    }
    return result;
}

void core::profiler::clear()
{
    registry& s = state();
    {
        std::lock_guard<std::mutex> lock{s.mutex};
        // A ring only the registry still holds belongs to a thread that has exited.
        std::erase_if(s.threads, [](const std::shared_ptr<thread_buffer>& buffer) { return buffer.use_count() == 1; });
        for (const std::shared_ptr<thread_buffer>& buffer : s.threads)
        {
            std::lock_guard<std::mutex> buffer_lock{buffer->mutex};
            buffer->next = 0;
            buffer->count = 0;
            buffer->dropped = 0;
        }
    }
    {
        std::lock_guard<std::mutex> lock{s.frames_mutex};
        s.frames.clear();
        s.frames_next = 0;
        s.frames_stored = 0;
    }
    std::lock_guard<std::mutex> lock{s.counters_mutex};
    s.counters.clear();
}

std::string core::profiler::chrome_trace(const capture& from)
{
    // Every event carries one process id: the trace describes this process alone.
    constexpr int k_process_id = 1;

    nlohmann::json events = nlohmann::json::array();
    events.push_back({{"name", "process_name"},
                      {"ph", "M"},
                      {"pid", k_process_id},
                      {"tid", 0},
                      {"args", {{"name", "AlphaEngine"}}}});
    for (const thread_capture& thread : from.threads)
    {
        events.push_back({{"name", "thread_name"},
                          {"ph", "M"},
                          {"pid", k_process_id},
                          {"tid", thread.id},
                          {"args", {{"name", thread.name}}}});
        // Sorting the timelines by id keeps the main thread, which records first, on top.
        events.push_back({{"name", "thread_sort_index"},
                          {"ph", "M"},
                          {"pid", k_process_id},
                          {"tid", thread.id},
                          {"args", {{"sort_index", thread.id}}}});
        for (const zone_record& zone : thread.zones)
        {
            events.push_back({{"name", zone.name != nullptr ? zone.name : "(unnamed)"},
                              {"cat", "cpu"},
                              {"ph", "X"},
                              {"pid", k_process_id},
                              {"tid", thread.id},
                              {"ts", to_microseconds(zone.begin_ns)},
                              {"dur", to_microseconds(zone.end_ns - zone.begin_ns)}});
        }
    }
    for (const frame_marker& frame : from.frames)
    {
        events.push_back({{"name", "frame " + std::to_string(frame.number)},
                          {"cat", "frame"},
                          {"ph", "i"},
                          {"s", "g"},
                          {"pid", k_process_id},
                          {"tid", 0},
                          {"ts", to_microseconds(frame.time_ns)}});
    }
    for (const counter_capture& counter : from.counters)
    {
        const char* name = counter.name != nullptr ? counter.name : "(unnamed)";
        for (const counter_sample& sample : counter.samples)
        {
            events.push_back({{"name", name},
                              {"cat", "counter"},
                              {"ph", "C"},
                              {"pid", k_process_id},
                              {"tid", 0},
                              {"ts", to_microseconds(sample.time_ns)},
                              {"args", {{"value", sample.value}}}});
        }
    }

    const nlohmann::json trace{{"traceEvents", std::move(events)}, {"displayTimeUnit", "ms"}};
    return trace.dump();
}

bool core::profiler::write_chrome_trace(const capture& from, const std::filesystem::path& path)
{
    const std::string text = chrome_trace(from);
    std::ofstream file{path, std::ios::out | std::ios::binary | std::ios::trunc};
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    if (!file)
    {
        LOG_ERR("profiler: cannot write the trace '%s'", core::os::path_to_utf8(path).c_str());
        return false;
    }
    return true;
}

core::profiler::scoped_zone::scoped_zone(const char* name) noexcept : m_name{name}
{
    if (recording())
    {
        m_active = true;
        m_depth = t_depth++;
        m_begin_ns = now_ns();
    }
}

core::profiler::scoped_zone::~scoped_zone()
{
    if (m_active)
    {
        const std::uint64_t end = now_ns();
        --t_depth;
        record_zone(m_name, m_begin_ns, end, m_depth);
    }
}
