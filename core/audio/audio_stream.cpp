// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "audio"

#include <core/audio/audio_stream.hpp>

#include <algorithm>
#include <string>
#include <utility>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

namespace core
{
    audio_stream::audio_stream(std::filesystem::path path, const wav_layout& layout, bool loop, std::uint32_t capacity)
        : m_path{std::move(path)}, m_layout{layout}, m_file_frames{layout.frame_count()}, m_loop{loop},
          m_capacity{std::max(capacity, chunk_frames * 2)}, m_ring(static_cast<std::size_t>(m_capacity) * 2, 0.0f),
          m_accounted{memory::tag::audio, m_ring.size() * sizeof(float)}
    {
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
            convert_wav_frames(bytes.data() + done * m_layout.frame_bytes(), run, m_layout, m_ring.data() + at * 2);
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
        queue_chunk(nullptr);
    }

    void audio_stream::pump(async_io* io)
    {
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
        const auto at = static_cast<std::size_t>(frame % m_capacity) * 2;
        left = m_ring[at];
        right = m_ring[at + 1];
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
