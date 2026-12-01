// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_stream.hpp
 * @brief One voice's stream of a long clip: a ring of stereo float frames
 *        the main thread keeps filled from the file, by range reads, and
 *        the mix plays from.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <core/audio/wav.hpp>
#include <core/memory_tracking.hpp>
#include <core/vfs/async_io.hpp>

namespace core
{
    /**
     * @brief Plays a WAV file from disk through a ring of @ref capacity
     *        frames, instead of decoding it whole.
     *
     * Frames are numbered from 0 in playback order: past the file's end a
     * looping stream starts the file again, so playback frame @c p is file
     * frame @c p modulo the file's length. The main thread (@ref pump) reads
     * the frames after the last one queued, a chunk at a time, through
     * @c core::async_io (or at once without it), converts them to stereo
     * float and publishes them; the mix (@ref read, @ref release) reads the
     * published frames it needs and tells how far it has played, which is
     * what frees ring space. Single producer, single consumer: the two
     * threads share only two atomic counters. A frame the mix asks for
     * before it is published is an underrun, which the mix plays as
     * silence, holding its place.
     */
    class audio_stream
    {
    public:
        /** @brief Frames read per request: a quarter of a second at 48 kHz. */
        static constexpr std::uint32_t chunk_frames = 12000;

        /**
         * @brief A stream of the file @p path (as the VFS names it), whose
         *        samples @p layout describes (@ref wav_streamable), playing
         *        it once or, with @p loop, over and over, through a ring of
         *        @p capacity frames (at least two chunks).
         */
        audio_stream(std::filesystem::path path, const wav_layout& layout, bool loop, std::uint32_t capacity);

        audio_stream(const audio_stream&) = delete;
        audio_stream& operator=(const audio_stream&) = delete;
        ~audio_stream();

        /**
         * @brief Main thread: publishes a read that finished and queues the
         *        next while the ring has room for a chunk. Reads on @p io, or
         *        at once on this thread when it is null.
         */
        void pump(async_io* io);

        /** @brief Main thread: reads the first chunk now, on this thread, so playback starts with it. */
        void prime();

        /** @brief Main thread: cancels a queued read, or waits for the one running. */
        void cancel() noexcept;

        /**
         * @brief Mix: the stereo frame @p frame (a playback frame), into
         *        @p left and @p right; false, leaving them alone, when it is
         *        not published yet.
         */
        bool read(std::uint64_t frame, float& left, float& right) const noexcept;

        /** @brief Mix: every frame before @p frame is played; its ring space may be reused. */
        void release(std::uint64_t frame) noexcept;

        /** @brief Whether a read failed: nothing more is published, and the voice ends where it runs out. */
        bool failed() const noexcept
        {
            return m_failed.load(std::memory_order_acquire);
        }

        /** @brief The file's frames. */
        std::uint64_t file_frames() const noexcept
        {
            return m_file_frames;
        }

        bool loop() const noexcept
        {
            return m_loop;
        }

        /** @brief The file's sample rate, which the mix resamples from. */
        std::uint32_t sample_rate() const noexcept
        {
            return m_layout.sample_rate;
        }

        std::uint32_t capacity() const noexcept
        {
            return m_capacity;
        }

        /** @brief Frames published so far (playback frames). */
        std::uint64_t published() const noexcept
        {
            return m_published.load(std::memory_order_acquire);
        }

    private:
        // Converts @p bytes, playback frames from @p first on, into the ring
        // and publishes them.
        void publish(std::uint64_t first, const std::vector<std::byte>& bytes);
        // Queues the next chunk, on @p io or read at once without it; false
        // when the ring has no room, the file is done or a read is in flight.
        bool queue_chunk(async_io* io);
        void fail(const std::string& reason);

        std::filesystem::path m_path;
        wav_layout m_layout;
        std::uint64_t m_file_frames{0};
        bool m_loop{false};
        std::uint32_t m_capacity{0};
        std::vector<float> m_ring;
        memory::tracked_block m_accounted;

        // Main thread: frames queued (published, or in the read in flight),
        // and the read in flight with its first playback frame.
        std::uint64_t m_queued{0};
        io_ticket m_ticket;
        std::uint64_t m_ticket_first{0};

        // Main thread writes, mix reads.
        std::atomic<std::uint64_t> m_published{0};
        // Mix writes, main thread reads.
        std::atomic<std::uint64_t> m_released{0};
        // Main thread writes, mix reads.
        std::atomic<bool> m_failed{false};
    };
} // namespace core
