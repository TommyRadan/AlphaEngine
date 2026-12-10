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
#include <memory>
#include <string>
#include <vector>

#include <core/audio/ogg_audio.hpp>
#include <core/audio/wav.hpp>
#include <core/memory_tracking.hpp>
#include <core/vfs/async_io.hpp>

namespace core
{
    /**
     * @brief Plays a WAV, Ogg Vorbis or Ogg Opus file from disk through a
     *        ring of @ref capacity frames, instead of decoding it whole.
     *
     * Frames are numbered from 0 in playback order: past the file's end a
     * looping stream starts the file again, so playback frame @c p is file
     * frame @c p modulo the file's length. The main thread (@ref pump)
     * fills the ring after the last frame queued and publishes what it
     * wrote; the mix (@ref read, @ref release) reads the published frames
     * it needs and tells how far it has played, which is what frees ring
     * space. Single producer, single consumer: the two threads share only
     * two atomic counters. A frame the mix asks for before it is published
     * is an underrun, which the mix plays as silence, holding its place.
     *
     * A WAV file's frames are read a chunk at a time, by range reads
     * through @c core::async_io (or at once without it), and converted to
     * stereo float. An Ogg file's bytes are read in pieces of about a
     * chunk's worth of audio, one read ahead of the decoder, and the main
     * thread decodes them straight into the ring (@ref ogg_audio_decoder),
     * at most a chunk per @ref pump, so a frame's decoding is about the
     * audio it played; at the file's end a looping stream takes the decoder
     * back to the file's first audio page, keeping the headers it read, so
     * however large the headers are (a cover picture, say) the loop reads
     * only audio. Its memory is the ring, the decoder's state and at most
     * two reads' bytes.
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
        audio_stream(std::filesystem::path path,
                     const wav_layout& layout,
                     bool loop,
                     std::uint32_t capacity,
                     std::uint32_t channels = 2);

        /**
         * @brief A stream of the Ogg file @p path, of @p file_bytes bytes,
         *        that @p info describes (@ref read_ogg_audio_info), playing it
         *        once or, with @p loop, over and over, through a ring of
         *        @p capacity frames (at least two chunks).
         */
        audio_stream(std::filesystem::path path,
                     const ogg_audio_info& info,
                     std::uint64_t file_bytes,
                     bool loop,
                     std::uint32_t capacity,
                     std::uint32_t channels = 2);

        /** @brief The channels of the ring's frames: 2, or an ambisonic clip's four, as it was made with. */
        std::uint32_t channels() const noexcept
        {
            return m_channels;
        }

        audio_stream(const audio_stream&) = delete;
        audio_stream& operator=(const audio_stream&) = delete;
        ~audio_stream();

        /**
         * @brief Main thread: publishes a read that finished and queues the
         *        next while the ring has room for a chunk. Reads on @p io, or
         *        at once on this thread when it is null.
         */
        void pump(async_io* io);

        /** @brief Main thread: reads (and decodes) the first chunk now, on this thread, so playback starts with it. */
        void prime();

        /**
         * @brief Main thread, before the first @ref prime or @ref pump: starts
         *        the stream at file frame @p frame (taken modulo the file's
         *        length when looping), which is the first playback frame it
         *        publishes.
         *
         * A WAV file's next range read starts there. For an Ogg file the
         * headers are read and decoded, and the page to decode from is found
         * by bisecting the file on its pages' granule positions, by range
         * reads on this thread (a few small ones), starting far enough back
         * for an Opus decoder to settle; the decoder then drops what it
         * decodes before @p frame (@ref ogg_audio_decoder::seek).
         */
        void start_at(std::uint64_t frame);

        /** @brief Main thread: cancels a queued read, or waits for the one running. */
        void cancel() noexcept;

        /**
         * @brief Mix: the stereo frame @p frame (a playback frame), into
         *        @p left and @p right; false, leaving them alone, when it is
         *        not published yet.
         */
        bool read(std::uint64_t frame, float& left, float& right) const noexcept;

        /** @brief Mix: frame @p frame, its @ref channels samples into @p out; false, leaving it alone, when not
         * published. */
        bool read(std::uint64_t frame, float* out) const noexcept;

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
            return m_sample_rate;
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

        // An Ogg file: lands a finished read in the decoder, decodes up to
        // @p budget frames into the ring, reading on @p io (or at once
        // without it) whenever the decoder runs dry, and keeps one read
        // ahead of it.
        void pump_ogg(async_io* io, std::uint64_t budget);
        void land_ogg_read();
        // Feeds the decoder @p bytes, the file's bytes from m_read_offset on.
        void feed_ogg(const std::vector<std::byte>& bytes);
        // Queues the next read of the Ogg file, on @p io or read and fed at
        // once without it; false when there is nothing to read.
        bool read_ogg(async_io* io);
        // Writes @p frames frames to the ring from m_queued on (silence when
        // @p silence) and publishes them; for a decode, the frames written.
        std::uint64_t fill_ogg(std::uint64_t frames, bool silence);
        // The file's frames are all queued: a looping stream takes the
        // decoder back to the first audio page, any other ends.
        void end_ogg_pass();
        // Reads the Ogg file's headers into the decoder and has it decode
        // from @p frame on; false (logged) when it cannot.
        bool seek_ogg(std::uint64_t frame);

        std::filesystem::path m_path;
        wav_layout m_layout;
        std::uint32_t m_sample_rate{0};
        std::uint32_t m_channels{2};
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

        // Main thread, an Ogg file's: its decoder, the file's size, the
        // bytes asked per read, the next byte to read, whether every byte of
        // this pass is read, the frames of this pass queued, and whether
        // the stream (not looping) has queued its last frame.
        std::unique_ptr<ogg_audio_decoder> m_decoder;
        std::uint64_t m_file_bytes{0};
        std::uint64_t m_read_bytes{0};
        std::uint64_t m_read_offset{0};
        bool m_input_end{false};
        std::uint64_t m_pass_frames{0};
        bool m_ended{false};

        // Main thread writes, mix reads.
        std::atomic<std::uint64_t> m_published{0};
        // Mix writes, main thread reads.
        std::atomic<std::uint64_t> m_released{0};
        // Main thread writes, mix reads.
        std::atomic<bool> m_failed{false};
    };
} // namespace core
