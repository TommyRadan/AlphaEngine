// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "audio"

#include <core/audio/audio_stream.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

namespace core
{
    audio_stream::audio_stream(
        std::filesystem::path path, const wav_layout& layout, bool loop, std::uint32_t capacity, std::uint32_t channels)
        : m_path{std::move(path)}, m_layout{layout}, m_sample_rate{layout.sample_rate}, m_channels{channels},
          m_file_frames{layout.frame_count()}, m_loop{loop}, m_capacity{std::max(capacity, chunk_frames * 2)},
          m_ring(static_cast<std::size_t>(m_capacity) * channels, 0.0f),
          m_accounted{memory::tag::audio, m_ring.size() * sizeof(float)}
    {
    }

    audio_stream::audio_stream(std::filesystem::path path,
                               const ogg_audio_info& info,
                               std::uint64_t file_bytes,
                               bool loop,
                               std::uint32_t capacity,
                               std::uint32_t channels)
        : m_path{std::move(path)}, m_sample_rate{info.sample_rate}, m_channels{channels}, m_file_frames{info.frames},
          m_loop{loop}, m_capacity{std::max(capacity, chunk_frames * 2)},
          m_ring(static_cast<std::size_t>(m_capacity) * channels, 0.0f),
          m_accounted{memory::tag::audio, m_ring.size() * sizeof(float)},
          m_decoder{std::make_unique<ogg_audio_decoder>(channels)}, m_file_bytes{file_bytes}
    {
        // A read of about a chunk's worth of audio at the file's average
        // bitrate, within sensible bounds.
        constexpr std::uint64_t k_min_read = 4096;
        constexpr std::uint64_t k_max_read = 256 * 1024;
        const std::uint64_t per_chunk =
            m_file_frames == 0 ? file_bytes : file_bytes * chunk_frames / std::max<std::uint64_t>(m_file_frames, 1);
        m_read_bytes = std::clamp(per_chunk, k_min_read, k_max_read);
        m_ended = m_file_frames == 0;
    }

    audio_stream::~audio_stream()
    {
        cancel();
    }

    void audio_stream::cancel() noexcept
    {
        if (m_ticket.valid() && !m_ticket.cancel())
        {
            m_ticket.wait();
        }
        m_ticket = {};
    }

    void audio_stream::publish(std::uint64_t first, const std::vector<std::byte>& bytes)
    {
        const std::size_t frames = bytes.size() / m_layout.frame_bytes();
        std::size_t done = 0;
        while (done < frames)
        {
            // The run up to the ring's end, then the rest from its start.
            const auto at = static_cast<std::size_t>((first + done) % m_capacity);
            const std::size_t run = std::min(frames - done, static_cast<std::size_t>(m_capacity) - at);
            convert_wav_frames(bytes.data() + done * m_layout.frame_bytes(),
                               run,
                               m_layout,
                               m_ring.data() + at * m_channels,
                               m_channels);
            done += run;
        }
        m_published.store(first + frames, std::memory_order_release);
    }

    void audio_stream::fail(const std::string& reason)
    {
        LOG_WRN("audio stream: could not read '%s' (%s); it falls silent",
                os::path_to_utf8(m_path).c_str(),
                reason.c_str());
        m_failed.store(true, std::memory_order_release);
    }

    bool audio_stream::queue_chunk(async_io* io)
    {
        const std::uint64_t released = m_released.load(std::memory_order_acquire);
        if (m_ticket.valid() || failed() || m_file_frames == 0 || m_queued - released + chunk_frames > m_capacity ||
            (!m_loop && m_queued >= m_file_frames))
        {
            return false;
        }
        // One read stops at the file's end; the next starts it again.
        const std::uint64_t file_frame = m_queued % m_file_frames;
        const std::uint64_t frames = std::min<std::uint64_t>(chunk_frames, m_file_frames - file_frame);
        const std::uint64_t offset = m_layout.data_offset + file_frame * m_layout.frame_bytes();
        const std::uint64_t size = frames * m_layout.frame_bytes();
        const std::uint64_t first = m_queued;
        m_queued += frames;
        if (io != nullptr)
        {
            m_ticket_first = first;
            // Audio is heard at once, so its reads go ahead of streaming textures.
            m_ticket = io->read({.path = m_path, .offset = offset, .size = size, .priority = 1 << 24});
            return true;
        }
        std::vector<std::byte> bytes;
        std::string error;
        if (!default_vfs().read_file_range(m_path, offset, size, bytes, &error))
        {
            fail(error);
            return false;
        }
        publish(first, bytes);
        return true;
    }

    void audio_stream::prime()
    {
        if (m_decoder != nullptr)
        {
            pump_ogg(nullptr, chunk_frames);
            return;
        }
        queue_chunk(nullptr);
    }

    void audio_stream::start_at(std::uint64_t frame)
    {
        if (m_file_frames == 0 || frame == 0)
        {
            return;
        }
        frame = m_loop ? frame % m_file_frames : std::min(frame, m_file_frames);
        m_queued = frame;
        m_published.store(frame, std::memory_order_release);
        m_released.store(frame, std::memory_order_release);
        if (m_decoder == nullptr)
        {
            return;
        }
        m_pass_frames = frame;
        if (frame >= m_file_frames)
        {
            m_ended = true;
        }
        else if (!seek_ogg(frame))
        {
            fail("could not seek in it");
        }
    }

    bool audio_stream::seek_ogg(std::uint64_t frame)
    {
        // The headers first: the file's bytes from its start, a piece at a
        // time, until the decoder has every header.
        constexpr std::uint64_t k_header_read = 64 * 1024;
        std::uint64_t offset = 0;
        std::vector<std::byte> bytes;
        while (!m_decoder->read_headers())
        {
            if (m_decoder->failed() || offset >= m_file_bytes ||
                !default_vfs().read_file_range(
                    m_path, offset, std::min(k_header_read, m_file_bytes - offset), bytes, nullptr) ||
                bytes.empty())
            {
                return false;
            }
            m_decoder->feed(bytes.data(), bytes.size());
            offset += bytes.size();
        }
        const std::optional<std::uint32_t> serial = m_decoder->serial();
        const std::optional<std::uint64_t> audio_offset = m_decoder->audio_offset();
        if (!serial.has_value() || !audio_offset.has_value())
        {
            return false;
        }

        // The last page at or before the frame sought, less what an Opus
        // decoder needs to settle (80 ms), by bisection on the granule
        // positions of the pages in small reads; one before it is as good,
        // costing only the decoding of what lies between.
        constexpr std::uint64_t k_window = 16 * 1024;
        constexpr std::uint64_t k_opus_preroll = 3840;
        const std::uint64_t granule = frame + m_decoder->pre_skip();
        const std::uint64_t target = m_decoder->pre_skip() > 0 && granule > k_opus_preroll ? granule - k_opus_preroll
                                     : m_decoder->pre_skip() > 0                           ? 0
                                                                                           : granule;
        std::uint64_t low = *audio_offset;
        std::uint64_t high = m_file_bytes;
        std::uint64_t start = *audio_offset;
        while (high > low + k_window)
        {
            const std::uint64_t middle = low + (high - low) / 2;
            if (!default_vfs().read_file_range(
                    m_path, middle, std::min(k_window, m_file_bytes - middle), bytes, nullptr))
            {
                return false;
            }
            const std::optional<ogg_page_position> page = find_ogg_page(bytes.data(), bytes.size(), *serial);
            if (!page.has_value() || static_cast<std::uint64_t>(page->granule) > target)
            {
                high = middle;
                continue;
            }
            start = middle + page->offset;
            low = start + 1;
        }
        if (!m_decoder->seek(start, frame))
        {
            return false;
        }
        m_read_offset = start;
        m_input_end = start >= m_file_bytes;
        return true;
    }

    void audio_stream::feed_ogg(const std::vector<std::byte>& bytes)
    {
        m_decoder->feed(bytes.data(), bytes.size());
        m_read_offset += bytes.size();
        if (bytes.empty() || m_read_offset >= m_file_bytes)
        {
            m_input_end = true;
        }
    }

    void audio_stream::land_ogg_read()
    {
        if (!m_ticket.valid() || !m_ticket.ready())
        {
            return;
        }
        if (m_ticket.status() == io_status::done)
        {
            feed_ogg(m_ticket.take_bytes());
        }
        else if (m_ticket.status() == io_status::failed)
        {
            fail(m_ticket.error());
        }
        m_ticket = {};
    }

    bool audio_stream::read_ogg(async_io* io)
    {
        if (m_ticket.valid() || m_input_end || m_ended || failed())
        {
            return false;
        }
        const std::uint64_t size = std::min(m_read_bytes, m_file_bytes - m_read_offset);
        if (io != nullptr)
        {
            // Audio is heard at once, so its reads go ahead of streaming textures.
            m_ticket = io->read({.path = m_path, .offset = m_read_offset, .size = size, .priority = 1 << 24});
            return true;
        }
        std::vector<std::byte> bytes;
        std::string error;
        if (!default_vfs().read_file_range(m_path, m_read_offset, size, bytes, &error))
        {
            fail(error);
            return false;
        }
        feed_ogg(bytes);
        return true;
    }

    std::uint64_t audio_stream::fill_ogg(std::uint64_t frames, bool silence)
    {
        // The run up to the ring's end; the caller comes back for the rest.
        const auto at = static_cast<std::size_t>(m_queued % m_capacity);
        const std::size_t run = std::min(static_cast<std::size_t>(frames), static_cast<std::size_t>(m_capacity) - at);
        float* out = m_ring.data() + at * m_channels;
        std::size_t written = run;
        if (silence)
        {
            std::fill(out, out + run * m_channels, 0.0f);
        }
        else
        {
            written = m_decoder->decode(out, run);
        }
        m_queued += written;
        m_pass_frames += written;
        m_published.store(m_queued, std::memory_order_release);
        return written;
    }

    void audio_stream::end_ogg_pass()
    {
        if (!m_loop)
        {
            m_ended = true;
            return;
        }
        // A read of this pass still in flight (the stream ended before the
        // file did) has nothing more to give: it is cancelled if it has not
        // started, else left to finish on its own, unread.
        if (m_ticket.valid())
        {
            m_ticket.cancel();
            m_ticket = {};
        }
        // The decoder keeps the headers it read and goes back to the first
        // audio page; a stream whose headers it never read starts over.
        if (m_decoder->restart())
        {
            m_read_offset = *m_decoder->audio_offset();
        }
        else
        {
            m_decoder->reset();
            m_read_offset = 0;
        }
        m_input_end = m_read_offset >= m_file_bytes;
        m_pass_frames = 0;
    }

    void audio_stream::pump_ogg(async_io* io, std::uint64_t budget)
    {
        land_ogg_read();
        std::uint64_t done = 0;
        while (!m_ended && !failed() && done < budget)
        {
            if (m_pass_frames >= m_file_frames)
            {
                end_ogg_pass();
                continue;
            }
            const std::uint64_t released = m_released.load(std::memory_order_acquire);
            const std::uint64_t room = m_capacity - (m_queued - released);
            const std::uint64_t want = std::min({room, budget - done, m_file_frames - m_pass_frames});
            if (want == 0)
            {
                break;
            }
            // Past the stream's last frame the rest of the pass is silent.
            const std::uint64_t written = fill_ogg(want, m_decoder->finished());
            if (m_decoder->failed())
            {
                fail(m_decoder->error());
                break;
            }
            done += written;
            if (written > 0)
            {
                continue;
            }
            if (m_input_end && !m_ticket.valid())
            {
                // Bytes the decoder cannot make into frames: the file is cut short.
                fill_ogg(want, true);
                continue;
            }
            // The decoder needs bytes: read them at once without the I/O
            // thread, else wait for the read in flight or queue one.
            if (io == nullptr)
            {
                if (!read_ogg(nullptr))
                {
                    break;
                }
                continue;
            }
            read_ogg(io);
            break;
        }
        // One read ahead of the decoder.
        if (io != nullptr && m_decoder->buffered_bytes() < m_read_bytes)
        {
            read_ogg(io);
        }
    }

    void audio_stream::pump(async_io* io)
    {
        if (m_decoder != nullptr)
        {
            // On the I/O thread a chunk per call; without it, fill the ring.
            pump_ogg(io, io != nullptr ? chunk_frames : m_capacity);
            return;
        }
        if (m_ticket.valid())
        {
            if (!m_ticket.ready())
            {
                return;
            }
            if (m_ticket.status() == io_status::done)
            {
                publish(m_ticket_first, m_ticket.take_bytes());
            }
            else if (m_ticket.status() == io_status::failed)
            {
                fail(m_ticket.error());
            }
            m_ticket = {};
        }
        // The ring holds what the mix has not played; a chunk goes in once
        // there is room for all of it. On the I/O thread one read is in
        // flight at a time.
        while (queue_chunk(io) && io == nullptr)
        {
        }
    }

    bool audio_stream::read(std::uint64_t frame, float& left, float& right) const noexcept
    {
        if (frame >= m_published.load(std::memory_order_acquire))
        {
            return false;
        }
        const auto at = static_cast<std::size_t>(frame % m_capacity) * m_channels;
        left = m_ring[at];
        right = m_ring[at + 1];
        return true;
    }

    bool audio_stream::read(std::uint64_t frame, float* out) const noexcept
    {
        if (frame >= m_published.load(std::memory_order_acquire))
        {
            return false;
        }
        const auto at = static_cast<std::size_t>(frame % m_capacity) * m_channels;
        std::copy_n(m_ring.data() + at, m_channels, out);
        return true;
    }

    void audio_stream::release(std::uint64_t frame) noexcept
    {
        if (frame > m_released.load(std::memory_order_relaxed))
        {
            m_released.store(frame, std::memory_order_release);
        }
    }
} // namespace core
