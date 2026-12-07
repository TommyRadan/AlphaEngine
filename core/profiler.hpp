// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file profiler.hpp
 * @brief The CPU zone profiler: scoped zones recorded per thread into ring buffers, frame markers, and a Chrome
 *        trace export.
 *
 * Code marks what it wants measured with @ref PROFILE_SCOPE, which times the enclosing scope as a zone on the
 * calling thread; @ref PROFILE_FRAME marks the start of a frame and @ref PROFILE_THREAD names the calling thread's
 * timeline. The macros compile to nothing unless @c ALPHAENGINE_PROFILING is defined, which the
 * @c ALPHAENGINE_PROFILER CMake option controls (on in the tools configurations, Debug and Development, by default), so
 * a build without it pays nothing for them. The functions below are always compiled, for the tools and tests that call
 * them directly.
 *
 * Code also records named values over time with @ref record_counter (or @ref PROFILE_COUNTER): a sample of each
 * counter per call, such as the network's bandwidth once a frame, kept in a ring of @ref counter_samples_kept
 * samples per counter, up to @ref counters_kept counters, and exported as counter tracks.
 *
 * Each thread records into a ring of its own (@ref zones_per_thread zones), allocated the first time it records;
 * once full, the oldest zone is overwritten. A zone is written when it ends, under a lock only the owning thread and
 * a reader taking a @ref snapshot ever take, so threads never contend with one another. A thread's ring outlives the
 * thread until @ref clear, so a worker's last zones still appear in a snapshot.
 *
 * A zone's name is a pointer that is stored, not copied: it must stay valid for as long as the profiler may hold
 * the zone, which a string literal or a @c core::string_id's interned text does.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace core::profiler
{
    /** @brief Zones each thread's ring holds before the oldest is overwritten. */
    inline constexpr std::size_t zones_per_thread = std::size_t{1} << 15;

    /** @brief Frame markers kept before the oldest is overwritten. */
    inline constexpr std::size_t frames_kept = 1024;

    /** @brief Samples each counter keeps before the oldest is overwritten. */
    inline constexpr std::size_t counter_samples_kept = 1024;

    /** @brief Counters recorded at most; samples of a counter past them are dropped. */
    inline constexpr std::size_t counters_kept = 64;

    /** @brief One completed zone. Times are nanoseconds on @ref now_ns's clock. */
    struct zone_record
    {
        /** @brief The zone's name (see the file notes on its lifetime). */
        const char* name{nullptr};
        /** @brief When the zone began. */
        std::uint64_t begin_ns{0};
        /** @brief When the zone ended. */
        std::uint64_t end_ns{0};
        /** @brief Nesting depth on its thread: 0 for an outermost zone. */
        std::uint32_t depth{0};
    };

    /** @brief One thread's recorded zones, as a @ref snapshot copies them. */
    struct thread_capture
    {
        /** @brief Process-unique id of the thread's timeline, in the order threads first recorded. */
        std::uint32_t id{0};
        /** @brief The name @ref set_thread_name gave it, or @c "thread <id>". */
        std::string name;
        /** @brief The zones still in the thread's ring, ordered by their begin time. */
        std::vector<zone_record> zones;
        /** @brief Zones overwritten because the ring was full, since the last @ref clear. */
        std::uint64_t dropped{0};
    };

    /** @brief The start of one frame (see @ref mark_frame). */
    struct frame_marker
    {
        /** @brief 1-based count of @ref mark_frame calls since the process started. */
        std::uint64_t number{0};
        /** @brief When the frame began, on @ref now_ns's clock. */
        std::uint64_t time_ns{0};
    };

    /** @brief One sample of a counter (see @ref record_counter). */
    struct counter_sample
    {
        /** @brief When it was recorded, on @ref now_ns's clock. */
        std::uint64_t time_ns{0};
        double value{0.0};
    };

    /** @brief One counter's samples, as a @ref snapshot copies them. */
    struct counter_capture
    {
        /** @brief The counter's name (see the file notes on its lifetime). */
        const char* name{nullptr};
        /** @brief The samples still in its ring, oldest first. */
        std::vector<counter_sample> samples;
    };

    /** @brief A copy of everything the profiler holds, as @ref snapshot takes it. */
    struct capture
    {
        /** @brief Every thread that has recorded or been named, ordered by id. */
        std::vector<thread_capture> threads;
        /** @brief The frame markers still kept, oldest first. */
        std::vector<frame_marker> frames;
        /** @brief Every counter recorded, in the order each was first recorded. */
        std::vector<counter_capture> counters;
    };

    /** @brief Nanoseconds on the monotonic clock every zone and marker is stamped with. */
    ALPHA_API std::uint64_t now_ns() noexcept;

    /**
     * @brief Starts or stops recording. While stopped, zones and frame markers are not recorded and what was
     *        recorded stays as it is, so a tool can hold a moment still. On until stopped. Thread-safe.
     */
    ALPHA_API void set_recording(bool recording) noexcept;

    /** @brief Whether zones and frame markers are recorded (see @ref set_recording). */
    ALPHA_API bool recording() noexcept;

    /** @brief Names the calling thread's timeline in snapshots and exports. */
    ALPHA_API void set_thread_name(std::string_view name);

    /**
     * @brief Records a completed zone on the calling thread: what a @ref scoped_zone does when it ends. Does
     *        nothing while not recording.
     */
    ALPHA_API void
    record_zone(const char* name, std::uint64_t begin_ns, std::uint64_t end_ns, std::uint32_t depth) noexcept;

    /** @brief Marks the start of a frame. Does nothing while not recording. */
    ALPHA_API void mark_frame() noexcept;

    /**
     * @brief Records @p value as a sample of the counter @p name now. Does nothing while not recording, or for a
     *        counter past @ref counters_kept. Thread-safe.
     */
    ALPHA_API void record_counter(const char* name, double value) noexcept;

    /**
     * @brief Copies every thread's zones, the frame markers and the counters' samples. Thread-safe; recording goes
     *        on meanwhile.
     * @param since_ns Only the zones that ended at or after this time, and the frame markers and counter samples
     *                 from then on, are copied; 0 copies everything. A tool showing the last frames passes their start,
     * so it copies those frames' zones, not whole rings.
     */
    ALPHA_API capture snapshot(std::uint64_t since_ns = 0);

    /** @brief The newest @p count frame markers (fewer if fewer were kept), oldest first. Thread-safe. */
    ALPHA_API std::vector<frame_marker> recent_frames(std::size_t count);

    /**
     * @brief Drops every recorded zone, frame marker and counter sample, and the rings of threads that have exited. The
     * frame count goes on from where it was.
     */
    ALPHA_API void clear();

    /**
     * @brief The Chrome trace JSON (the Trace Event Format @c chrome://tracing and Perfetto open) of @p from: each
     *        zone as a complete event on its thread's timeline, each thread's name, each frame marker as a
     *        global instant event, and each counter sample as a counter event, one track per counter.
     */
    ALPHA_API std::string chrome_trace(const capture& from);

    /**
     * @brief Writes @ref chrome_trace of @p from to @p path, replacing the file.
     * @return Whether the whole file was written; a failure is logged as an error.
     */
    ALPHA_API bool write_chrome_trace(const capture& from, const std::filesystem::path& path);

    /**
     * @brief Times its own lifetime as one zone on the constructing thread. What @ref PROFILE_SCOPE declares;
     *        records nothing if recording was off when it began.
     */
    class ALPHA_API scoped_zone
    {
    public:
        /** @brief Begins the zone @p name (see the file notes on its lifetime). */
        explicit scoped_zone(const char* name) noexcept;

        /** @brief Ends the zone and records it. */
        ~scoped_zone();

        scoped_zone(const scoped_zone&) = delete;
        scoped_zone& operator=(const scoped_zone&) = delete;
        scoped_zone(scoped_zone&&) = delete;
        scoped_zone& operator=(scoped_zone&&) = delete;

    private:
        const char* m_name;
        std::uint64_t m_begin_ns{0};
        std::uint32_t m_depth{0};
        bool m_active{false};
    };
} // namespace core::profiler

#define ALPHA_PROFILE_CONCAT_INNER(a, b) a##b
#define ALPHA_PROFILE_CONCAT(a, b) ALPHA_PROFILE_CONCAT_INNER(a, b)

#if defined(ALPHAENGINE_PROFILING)
/** @brief Times the rest of the enclosing scope as the zone @p name (a string literal or interned text). */
#define PROFILE_SCOPE(name)                                                                                            \
    const ::core::profiler::scoped_zone ALPHA_PROFILE_CONCAT(alpha_profile_zone_, __LINE__)(name)
/** @brief Marks the start of a frame. */
#define PROFILE_FRAME() ::core::profiler::mark_frame()
/** @brief Names the calling thread's timeline. */
#define PROFILE_THREAD(name) ::core::profiler::set_thread_name(name)
#define PROFILE_COUNTER(name, value) ::core::profiler::record_counter(name, value)
#else
#define PROFILE_SCOPE(name) static_cast<void>(0)
#define PROFILE_FRAME() static_cast<void>(0)
#define PROFILE_THREAD(name) static_cast<void>(0)
#define PROFILE_COUNTER(name, value) static_cast<void>(0)
#endif
