// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include <alpha/config.hpp>
#include <core/profiler.hpp>
#include <tests/support/test_support.hpp>

// The profiler is process-wide, so every case starts from core::profiler::clear() and finds its own threads by the
// names it gives them.

namespace
{
    // The capture of the thread named @p name, or null.
    const core::profiler::thread_capture* find_thread(const core::profiler::capture& from, std::string_view name)
    {
        const auto found =
            std::find_if(from.threads.begin(),
                         from.threads.end(),
                         [name](const core::profiler::thread_capture& thread) { return thread.name == name; });
        return found != from.threads.end() ? &*found : nullptr;
    }

    // Restores recording however a case ends, so a failed check cannot leave it off for the rest of the run.
    struct recording_guard
    {
        recording_guard() = default;
        ~recording_guard()
        {
            core::profiler::set_recording(true);
        }
        recording_guard(const recording_guard&) = delete;
        recording_guard& operator=(const recording_guard&) = delete;
    };
} // namespace

TEST_CASE("profiler: nested zones are recorded with their depth, inside their parent, ordered by begin")
{
    const recording_guard guard;
    core::profiler::set_recording(true);
    core::profiler::clear();
    core::profiler::set_thread_name("profiler test nested");
    {
        const core::profiler::scoped_zone outer{"outer"};
        {
            const core::profiler::scoped_zone first{"first"};
        }
        {
            const core::profiler::scoped_zone second{"second"};
            const core::profiler::scoped_zone inner{"inner"};
        }
    }

    const core::profiler::capture recorded = core::profiler::snapshot();
    const core::profiler::thread_capture* thread = find_thread(recorded, "profiler test nested");
    REQUIRE(thread != nullptr);
    REQUIRE(thread->zones.size() == 4);
    CHECK(thread->dropped == 0);

    const std::vector<core::profiler::zone_record>& zones = thread->zones;
    CHECK(std::string_view{zones[0].name} == "outer");
    CHECK(std::string_view{zones[1].name} == "first");
    CHECK(std::string_view{zones[2].name} == "second");
    CHECK(std::string_view{zones[3].name} == "inner");
    CHECK(zones[0].depth == 0);
    CHECK(zones[1].depth == 1);
    CHECK(zones[2].depth == 1);
    CHECK(zones[3].depth == 2);
    for (const core::profiler::zone_record& zone : zones)
    {
        CHECK(zone.begin_ns <= zone.end_ns);
        CHECK(zone.begin_ns >= zones[0].begin_ns);
        CHECK(zone.end_ns <= zones[0].end_ns);
    }
    CHECK(zones[1].end_ns <= zones[2].begin_ns);
    CHECK(zones[3].begin_ns >= zones[2].begin_ns);
    CHECK(zones[3].end_ns <= zones[2].end_ns);
}

TEST_CASE("profiler: nothing is recorded while recording is off, and a zone begun while off stays unrecorded")
{
    const recording_guard guard;
    core::profiler::clear();
    core::profiler::set_thread_name("profiler test paused");
    core::profiler::set_recording(false);
    CHECK_FALSE(core::profiler::recording());
    {
        const core::profiler::scoped_zone ignored{"ignored"};
        core::profiler::mark_frame();
        // Turned back on before it ends: it began unrecorded, so it stays so.
        core::profiler::set_recording(true);
    }
    {
        const core::profiler::scoped_zone kept{"kept"};
    }

    const core::profiler::capture recorded = core::profiler::snapshot();
    const core::profiler::thread_capture* thread = find_thread(recorded, "profiler test paused");
    REQUIRE(thread != nullptr);
    REQUIRE(thread->zones.size() == 1);
    CHECK(std::string_view{thread->zones[0].name} == "kept");
    // The zone begun while off left no depth behind.
    CHECK(thread->zones[0].depth == 0);
    CHECK(recorded.frames.empty());
}

TEST_CASE("profiler: a full ring overwrites its oldest zones and counts them as dropped")
{
    const recording_guard guard;
    core::profiler::set_recording(true);
    core::profiler::clear();
    core::profiler::set_thread_name("profiler test ring");
    constexpr std::size_t k_extra = 10;
    for (std::size_t i = 0; i < core::profiler::zones_per_thread + k_extra; ++i)
    {
        // Distinct, increasing times, so the order of the kept zones shows which were dropped.
        core::profiler::record_zone("zone", i * 10, i * 10 + 5, 0);
    }

    const core::profiler::capture recorded = core::profiler::snapshot();
    const core::profiler::thread_capture* thread = find_thread(recorded, "profiler test ring");
    REQUIRE(thread != nullptr);
    CHECK(thread->dropped == k_extra);
    REQUIRE(thread->zones.size() == core::profiler::zones_per_thread);
    CHECK(thread->zones.front().begin_ns == k_extra * 10);
    CHECK(thread->zones.back().begin_ns == (core::profiler::zones_per_thread + k_extra - 1) * 10);
}

TEST_CASE("profiler: each thread records on a timeline of its own, kept after the thread exits until clear" *
          doctest::skip(!alpha::config::threads))
{
    const recording_guard guard;
    core::profiler::set_recording(true);
    core::profiler::clear();
    std::thread worker{[]
                       {
                           core::profiler::set_thread_name("profiler test worker");
                           const core::profiler::scoped_zone zone{"worker zone"};
                       }};
    worker.join();
    core::profiler::set_thread_name("profiler test caller");
    {
        const core::profiler::scoped_zone zone{"caller zone"};
    }

    const core::profiler::capture recorded = core::profiler::snapshot();
    const core::profiler::thread_capture* worker_thread = find_thread(recorded, "profiler test worker");
    const core::profiler::thread_capture* caller_thread = find_thread(recorded, "profiler test caller");
    REQUIRE(worker_thread != nullptr);
    REQUIRE(caller_thread != nullptr);
    CHECK(worker_thread->id != caller_thread->id);
    REQUIRE(worker_thread->zones.size() == 1);
    CHECK(std::string_view{worker_thread->zones[0].name} == "worker zone");
    REQUIRE(caller_thread->zones.size() == 1);
    CHECK(std::string_view{caller_thread->zones[0].name} == "caller zone");

    // The worker has exited, so clear drops its timeline; the caller's stays, emptied.
    core::profiler::clear();
    const core::profiler::capture cleared = core::profiler::snapshot();
    CHECK(find_thread(cleared, "profiler test worker") == nullptr);
    const core::profiler::thread_capture* caller_after = find_thread(cleared, "profiler test caller");
    REQUIRE(caller_after != nullptr);
    CHECK(caller_after->zones.empty());
}

TEST_CASE("profiler: frame markers are numbered, and a snapshot since a time holds only what ended after it")
{
    const recording_guard guard;
    core::profiler::set_recording(true);
    core::profiler::clear();
    core::profiler::set_thread_name("profiler test frames");
    core::profiler::record_zone("before", 100, 200, 0);
    core::profiler::mark_frame();
    core::profiler::mark_frame();
    core::profiler::mark_frame();

    const std::vector<core::profiler::frame_marker> last_two = core::profiler::recent_frames(2);
    REQUIRE(last_two.size() == 2);
    CHECK(last_two[1].number == last_two[0].number + 1);
    CHECK(last_two[0].time_ns <= last_two[1].time_ns);
    CHECK(core::profiler::recent_frames(100).size() == 3);

    const std::uint64_t since = last_two[0].time_ns;
    const std::uint64_t now = core::profiler::now_ns();
    core::profiler::record_zone("after", now, now + 1, 0);
    const core::profiler::capture recent = core::profiler::snapshot(since);
    const core::profiler::thread_capture* thread = find_thread(recent, "profiler test frames");
    REQUIRE(thread != nullptr);
    REQUIRE(thread->zones.size() == 1);
    CHECK(std::string_view{thread->zones[0].name} == "after");
    REQUIRE(recent.frames.size() == 2);
    CHECK(recent.frames[0].number == last_two[0].number);
}

TEST_CASE("profiler: the Chrome trace holds every zone as a complete event in microseconds, the thread names and "
          "the frame markers")
{
    const recording_guard guard;
    core::profiler::capture recorded;
    core::profiler::thread_capture& thread = recorded.threads.emplace_back();
    thread.id = 3;
    thread.name = "worker \"3\"";
    thread.zones.push_back(core::profiler::zone_record{"job", 2'000, 5'500, 0});
    thread.zones.push_back(core::profiler::zone_record{"parallel_for chunk", 3'000, 4'000, 1});
    recorded.frames.push_back(core::profiler::frame_marker{7, 1'000});

    const tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "trace.json";
    REQUIRE(core::profiler::write_chrome_trace(recorded, path));
    const nlohmann::json trace = nlohmann::json::parse(tests::read_file(path));
    CHECK(trace.at("displayTimeUnit") == "ms");

    std::vector<nlohmann::json> zones;
    bool named = false;
    bool framed = false;
    for (const nlohmann::json& event : trace.at("traceEvents"))
    {
        const std::string phase = event.at("ph");
        if (phase == "X")
        {
            zones.push_back(event);
        }
        else if (phase == "M" && event.at("name") == "thread_name" && event.at("tid") == 3)
        {
            named = event.at("args").at("name") == "worker \"3\"";
        }
        else if (phase == "i")
        {
            framed = event.at("name") == "frame 7" && event.at("ts") == 1.0 && event.at("s") == "g";
        }
    }
    CHECK(named);
    CHECK(framed);
    REQUIRE(zones.size() == 2);
    CHECK(zones[0].at("name") == "job");
    CHECK(zones[0].at("tid") == 3);
    CHECK(zones[0].at("ts") == 2.0);
    CHECK(zones[0].at("dur") == 3.5);
    CHECK(zones[1].at("name") == "parallel_for chunk");
    CHECK(zones[1].at("ts") == 3.0);
    CHECK(zones[1].at("dur") == 1.0);
}

TEST_CASE("profiler: the zone macros record only in a build with the profiler's zones")
{
    const recording_guard guard;
    core::profiler::set_recording(true);
    core::profiler::clear();
    core::profiler::set_thread_name("profiler test macros");
    PROFILE_FRAME();
    {
        PROFILE_SCOPE("macro zone");
    }

    const core::profiler::capture recorded = core::profiler::snapshot();
    const core::profiler::thread_capture* thread = find_thread(recorded, "profiler test macros");
    REQUIRE(thread != nullptr);
#if defined(ALPHAENGINE_PROFILING)
    REQUIRE(thread->zones.size() == 1);
    CHECK(std::string_view{thread->zones[0].name} == "macro zone");
    CHECK(recorded.frames.size() == 1);
#else
    CHECK(thread->zones.empty());
    CHECK(recorded.frames.empty());
#endif
}

TEST_CASE("profiler: counters keep their samples in order, wrap their ring, stop while not recording and export as "
          "counter events")
{
    const recording_guard guard;
    core::profiler::set_recording(true);
    core::profiler::clear();
    core::profiler::record_counter("test bandwidth", 1.5);
    core::profiler::record_counter("test rtt", 40.0);
    core::profiler::record_counter("test bandwidth", 2.5);
    core::profiler::set_recording(false);
    core::profiler::record_counter("test bandwidth", 99.0);
    core::profiler::set_recording(true);

    core::profiler::capture recorded = core::profiler::snapshot();
    REQUIRE(recorded.counters.size() == 2);
    CHECK(std::string_view{recorded.counters[0].name} == "test bandwidth");
    REQUIRE(recorded.counters[0].samples.size() == 2);
    CHECK(recorded.counters[0].samples[0].value == doctest::Approx(1.5));
    CHECK(recorded.counters[0].samples[1].value == doctest::Approx(2.5));
    CHECK(recorded.counters[0].samples[0].time_ns <= recorded.counters[0].samples[1].time_ns);

    const nlohmann::json trace = nlohmann::json::parse(core::profiler::chrome_trace(recorded));
    int counter_events = 0;
    for (const nlohmann::json& event : trace["traceEvents"])
    {
        if (event["ph"] == "C")
        {
            ++counter_events;
            CHECK(event["args"].contains("value"));
        }
    }
    CHECK(counter_events == 3);

    // A full ring keeps the newest samples, oldest first; a snapshot since a time keeps the samples from then on.
    for (std::size_t index = 0; index < core::profiler::counter_samples_kept + 10; ++index)
    {
        core::profiler::record_counter("test rtt", static_cast<double>(index));
    }
    // A coarse clock (Windows') can give the last of those samples the same time as a read right after it, so the
    // time a snapshot is taken from is read once the clock has passed it.
    const std::uint64_t last_in_ring = core::profiler::snapshot().counters[1].samples.back().time_ns;
    std::uint64_t later = core::profiler::now_ns();
    while (later <= last_in_ring)
    {
        later = core::profiler::now_ns();
    }
    core::profiler::record_counter("test rtt", -1.0);
    recorded = core::profiler::snapshot();
    REQUIRE(recorded.counters[1].samples.size() == core::profiler::counter_samples_kept);
    CHECK(recorded.counters[1].samples.front().value == doctest::Approx(11.0));
    CHECK(recorded.counters[1].samples.back().value == doctest::Approx(-1.0));
    const core::profiler::capture since = core::profiler::snapshot(later);
    REQUIRE(since.counters[1].samples.size() == 1);
    CHECK(since.counters[1].samples[0].value == doctest::Approx(-1.0));

    core::profiler::clear();
    CHECK(core::profiler::snapshot().counters.empty());
}
