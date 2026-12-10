// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/audio/ogg_audio.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#include <ogg/ogg.h>
#include <opus.h>
#include <opus_multistream.h>
#include <vorbis/codec.h>

namespace core
{
    namespace
    {
        // The longest Opus frame: 120 ms at 48 kHz.
        constexpr int k_max_opus_frames = 5760;
        constexpr std::uint32_t k_opus_rate = 48000;
        // An Ogg page header before its segment table.
        constexpr std::size_t k_page_header = 27;

        std::uint16_t read_u16(const std::byte* at)
        {
            return static_cast<std::uint16_t>(static_cast<std::uint32_t>(at[0]) |
                                              (static_cast<std::uint32_t>(at[1]) << 8));
        }

        std::uint32_t read_u32(const std::byte* at)
        {
            return static_cast<std::uint32_t>(at[0]) | (static_cast<std::uint32_t>(at[1]) << 8) |
                   (static_cast<std::uint32_t>(at[2]) << 16) | (static_cast<std::uint32_t>(at[3]) << 24);
        }

        std::int64_t read_i64(const std::byte* at)
        {
            std::uint64_t value = 0;
            for (int i = 7; i >= 0; --i)
            {
                value = (value << 8) | static_cast<std::uint64_t>(at[i]);
            }
            return static_cast<std::int64_t>(value);
        }

        bool starts_with(const std::byte* bytes, std::size_t size, const char* magic, std::size_t length)
        {
            return size >= length && std::memcmp(bytes, magic, length) == 0;
        }

        bool is_capture(const std::byte* at)
        {
            return std::memcmp(at, "OggS", 4) == 0 && at[4] == std::byte{0};
        }

        /** @brief An Opus identification header ("OpusHead"). */
        struct opus_head
        {
            std::uint32_t channels{0};
            std::uint32_t pre_skip{0};
            std::int16_t gain{0};
            std::uint32_t mapping{0};
            // The streams the packets hold, the coupled (stereo) ones among
            // them, and each output channel's stream channel: mapping 0's
            // one stream of the channels, or the header's table.
            std::uint32_t streams{1};
            std::uint32_t coupled{0};
            std::array<unsigned char, 8> table{};
        };

        std::optional<opus_head> parse_opus_head(const std::byte* packet, std::size_t size, std::string& error)
        {
            if (!starts_with(packet, size, "OpusHead", 8) || size < 19)
            {
                error = "not an Opus identification header";
                return std::nullopt;
            }
            // Version 0.x only: the major version is the high nibble.
            if ((static_cast<std::uint32_t>(packet[8]) & 0xf0u) != 0)
            {
                error = "an unknown Opus header version";
                return std::nullopt;
            }
            opus_head head;
            head.channels = static_cast<std::uint32_t>(packet[9]);
            head.pre_skip = read_u16(packet + 10);
            head.gain = static_cast<std::int16_t>(read_u16(packet + 16));
            head.mapping = static_cast<std::uint32_t>(packet[18]);
            if (head.mapping == 0)
            {
                if (head.channels < 1 || head.channels > 2)
                {
                    error = "Opus of channel mapping 0 is mono or stereo";
                    return std::nullopt;
                }
                head.streams = 1;
                head.coupled = head.channels - 1;
                head.table = {0, 1};
                return head;
            }
            // Mappings 1 (surround) and 2 (ambisonics) carry a table of the
            // streams and each channel's place in them.
            if ((head.mapping != 1 && head.mapping != 2) || head.channels < 1 || head.channels > 8 ||
                size < 21 + static_cast<std::size_t>(head.channels))
            {
                error = "only Opus of channel mapping 0, 1 or 2, up to eight channels, is decoded";
                return std::nullopt;
            }
            head.streams = static_cast<std::uint32_t>(packet[19]);
            head.coupled = static_cast<std::uint32_t>(packet[20]);
            for (std::size_t channel = 0; channel < head.channels; ++channel)
            {
                head.table[channel] = static_cast<unsigned char>(packet[21 + channel]);
            }
            if (head.streams == 0 || head.coupled > head.streams)
            {
                error = "an Opus channel mapping table is invalid";
                return std::nullopt;
            }
            return head;
        }
    } // namespace

    bool is_ogg(const std::byte* bytes, std::size_t size) noexcept
    {
        return bytes != nullptr && size >= 5 && is_capture(bytes);
    }

    std::optional<ogg_audio_info> read_ogg_audio_info(
        const std::byte* head, std::size_t head_size, const std::byte* tail, std::size_t tail_size, std::string* error)
    {
        std::string reason;
        const auto failed = [&](const char* why) -> std::optional<ogg_audio_info>
        {
            if (error != nullptr)
            {
                *error = reason.empty() ? why : reason;
            }
            return std::nullopt;
        };
        if (!is_ogg(head, head_size) || head_size < k_page_header)
        {
            return failed("not an Ogg file");
        }
        // The first page holds the identification header alone, its first packet.
        const std::size_t segments = static_cast<std::size_t>(head[26]);
        if (head_size < k_page_header + segments || (static_cast<std::uint32_t>(head[5]) & 0x02u) == 0)
        {
            return failed("the first Ogg page is cut short or does not begin a stream");
        }
        const std::uint32_t serial = read_u32(head + 14);
        std::size_t packet_size = 0;
        for (std::size_t i = 0; i < segments; ++i)
        {
            const auto lacing = static_cast<std::size_t>(head[k_page_header + i]);
            packet_size += lacing;
            if (lacing < 255)
            {
                break;
            }
        }
        const std::byte* packet = head + k_page_header + segments;
        if (head_size - k_page_header - segments < packet_size)
        {
            return failed("the identification header is cut short");
        }

        ogg_audio_info info;
        std::uint64_t pre_skip = 0;
        if (starts_with(packet, packet_size, "\x01vorbis", 7) && packet_size >= 16)
        {
            info.codec = ogg_codec::vorbis;
            info.channels = static_cast<std::uint32_t>(packet[11]);
            info.sample_rate = read_u32(packet + 12);
            if (info.channels < 1 || info.channels > 8 || info.sample_rate == 0)
            {
                return failed("only Vorbis of one to eight channels is decoded");
            }
        }
        else if (starts_with(packet, packet_size, "OpusHead", 8))
        {
            const std::optional<opus_head> parsed = parse_opus_head(packet, packet_size, reason);
            if (!parsed.has_value())
            {
                return failed("");
            }
            info.codec = ogg_codec::opus;
            info.channels = parsed->channels;
            info.sample_rate = k_opus_rate;
            pre_skip = parsed->pre_skip;
        }
        else
        {
            return failed("the Ogg stream is neither Vorbis nor Opus");
        }

        // The last page of the stream with a granule position gives its length.
        std::optional<std::int64_t> granule;
        if (tail != nullptr && tail_size >= k_page_header)
        {
            for (std::size_t at = tail_size - k_page_header + 1; at-- > 0;)
            {
                if (is_capture(tail + at) && read_u32(tail + at + 14) == serial)
                {
                    const std::int64_t position = read_i64(tail + at + 6);
                    if (position >= 0)
                    {
                        granule = position;
                        break;
                    }
                }
            }
        }
        if (!granule.has_value())
        {
            return failed("no Ogg page with a granule position in the file's last bytes");
        }
        info.frames =
            static_cast<std::uint64_t>(*granule) > pre_skip ? static_cast<std::uint64_t>(*granule) - pre_skip : 0;
        return info;
    }

    struct ogg_audio_decoder::state
    {
        ogg_sync_state sync{};
        ogg_stream_state stream{};
        std::int64_t end_granule{-1};
        std::string error;

        vorbis_info vorbis{};
        vorbis_comment comment{};
        vorbis_dsp_state dsp{};
        vorbis_block block{};

        OpusMSDecoder* opus{nullptr};
        std::vector<float> opus_output;

        // Frames of @c output_channels decoded and not yet returned, from
        // @c pending_at on.
        std::vector<float> pending;
        std::size_t pending_at{0};
        // Frames output so far, after the pre-skip.
        std::uint64_t produced{0};
        // The bytes of the pages taken from the sync buffer, from the
        // stream's first byte, and where its first audio page starts.
        std::uint64_t consumed{0};
        std::optional<std::uint64_t> audio_offset;
        // The frame a seek (ogg_audio_decoder::seek) looks for, in granule
        // units; see @c aligning.
        std::uint64_t seek_granule{0};
        // The granule position of the last page paged in.
        std::int64_t page_granule{-1};

        std::optional<ogg_codec> codec;
        // The channels the output frames hold: 2 (a mono stream on both), or
        // the stream's own count, which must then be this.
        std::uint32_t output_channels{2};
        std::uint32_t channels{0};
        std::uint32_t sample_rate{0};
        int headers{0};
        std::uint32_t pre_skip{0};
        std::uint32_t skip_left{0};

        bool stream_open{false};
        // The last page of the stream is in: once its packets are out, it is done.
        bool eos_page{false};
        bool done{false};
        bool failed{false};
        bool vorbis_ready{false};
        // A seek: until the first page whose packets are all decoded tells
        // where the output is, what is decoded is held back; then everything
        // before @c seek_granule is dropped.
        bool aligning{false};

        explicit state(std::uint32_t output) : output_channels{output}
        {
            ogg_sync_init(&sync);
            vorbis_info_init(&vorbis);
            vorbis_comment_init(&comment);
        }

        ~state()
        {
            if (vorbis_ready)
            {
                vorbis_block_clear(&block);
                vorbis_dsp_clear(&dsp);
            }
            vorbis_comment_clear(&comment);
            vorbis_info_clear(&vorbis);
            if (opus != nullptr)
            {
                opus_multistream_decoder_destroy(opus);
            }
            if (stream_open)
            {
                ogg_stream_clear(&stream);
            }
            ogg_sync_clear(&sync);
        }

        state(const state&) = delete;
        state& operator=(const state&) = delete;

        void fail(std::string reason)
        {
            if (!failed)
            {
                failed = true;
                error = std::move(reason);
            }
        }

        // After a seek, once every packet of a page of granule position
        // @c page_granule is decoded: the output held back ends there, so
        // what comes before the frame sought is dropped, the rest of it now
        // and the frames still to come through @c skip_left.
        void align()
        {
            aligning = false;
            const auto end = static_cast<std::uint64_t>(page_granule);
            const std::size_t held = (pending.size() - pending_at) / output_channels;
            if (seek_granule >= end)
            {
                pending_at = pending.size();
                skip_left = static_cast<std::uint32_t>(std::min<std::uint64_t>(seek_granule - end, UINT32_MAX));
            }
            else if (end - seek_granule < held)
            {
                pending_at += static_cast<std::size_t>(held - (end - seek_granule)) * output_channels;
            }
            const std::uint64_t at = std::max(end, seek_granule);
            produced = at > pre_skip ? at - pre_skip : 0;
        }

        // The next packet of the stream, paging in what the bytes fed hold;
        // false when they hold no more.
        bool next_packet(ogg_packet& packet)
        {
            for (;;)
            {
                if (stream_open)
                {
                    const int result = ogg_stream_packetout(&stream, &packet);
                    if (result == 1)
                    {
                        return true;
                    }
                    if (result < 0)
                    {
                        // A gap in the data: carry on from the next packet.
                        continue;
                    }
                }
                if (aligning && page_granule >= 0)
                {
                    align();
                }
                if (eos_page)
                {
                    return false;
                }
                ogg_page page;
                const int result = ogg_sync_pageout(&sync, &page);
                if (result == 0)
                {
                    return false;
                }
                if (result < 0)
                {
                    // Bytes skipped to find the next page.
                    consumed += static_cast<std::uint64_t>(-static_cast<std::int64_t>(result));
                    continue;
                }
                consumed += static_cast<std::uint64_t>(page.header_len) + static_cast<std::uint64_t>(page.body_len);
                if (!stream_open)
                {
                    if (ogg_page_bos(&page) == 0)
                    {
                        continue;
                    }
                    ogg_stream_init(&stream, ogg_page_serialno(&page));
                    stream_open = true;
                }
                if (ogg_stream_pagein(&stream, &page) != 0)
                {
                    // Another logical stream's page.
                    continue;
                }
                page_granule = ogg_page_granulepos(&page);
                if (ogg_page_eos(&page) != 0)
                {
                    eos_page = true;
                    end_granule = ogg_page_granulepos(&page);
                }
            }
        }

        // Appends @p frames frames, whose sample of a channel @p sample_of
        // reads (frame, channel), after the pre-skip and up to the end the
        // last page's granule position sets.
        template<typename SampleOf>
        void append(std::size_t frames, SampleOf sample_of)
        {
            std::size_t first = 0;
            if (skip_left > 0)
            {
                first = std::min<std::size_t>(skip_left, frames);
                skip_left -= static_cast<std::uint32_t>(first);
            }
            std::size_t count = frames - first;
            if (eos_page && end_granule >= 0 && !aligning)
            {
                const auto granule = static_cast<std::uint64_t>(end_granule);
                const std::uint64_t limit = granule > pre_skip ? granule - pre_skip : 0;
                count =
                    static_cast<std::size_t>(std::min<std::uint64_t>(count, limit > produced ? limit - produced : 0));
            }
            if (pending_at == pending.size())
            {
                pending.clear();
                pending_at = 0;
            }
            const std::size_t base = pending.size();
            pending.resize(base + count * output_channels);
            for (std::size_t i = 0; i < count; ++i)
            {
                const std::size_t frame = first + i;
                float* out = pending.data() + base + i * output_channels;
                if (output_channels == 2)
                {
                    const float left = sample_of(frame, 0);
                    out[0] = left;
                    out[1] = channels == 2 ? sample_of(frame, 1) : left;
                    continue;
                }
                for (std::size_t channel = 0; channel < output_channels; ++channel)
                {
                    out[channel] = sample_of(frame, channel);
                }
            }
            produced += count;
        }

        // Fails a stream whose channels the output cannot hold: two output
        // channels take a mono or stereo stream, any other count a stream of
        // as many.
        void check_channels()
        {
            if (output_channels == 2 ? channels < 1 || channels > 2 : channels != output_channels)
            {
                fail(output_channels == 2 ? "only mono and stereo Ogg audio is decoded to stereo"
                                          : "the Ogg stream has another channel count than the output asked for");
            }
        }

        void identify(const ogg_packet& packet)
        {
            const auto* bytes = reinterpret_cast<const std::byte*>(packet.packet);
            const auto size = static_cast<std::size_t>(packet.bytes);
            if (starts_with(bytes, size, "\x01vorbis", 7))
            {
                codec = ogg_codec::vorbis;
            }
            else if (starts_with(bytes, size, "OpusHead", 8))
            {
                codec = ogg_codec::opus;
            }
            else
            {
                fail("the Ogg stream is neither Vorbis nor Opus");
            }
        }

        void vorbis_packet(ogg_packet& packet)
        {
            if (headers < 3)
            {
                if (vorbis_synthesis_headerin(&vorbis, &comment, &packet) != 0)
                {
                    fail("a Vorbis header is invalid");
                    return;
                }
                if (++headers == 1)
                {
                    channels = static_cast<std::uint32_t>(vorbis.channels);
                    sample_rate = static_cast<std::uint32_t>(vorbis.rate);
                    check_channels();
                }
                else if (headers == 3)
                {
                    if (vorbis_synthesis_init(&dsp, &vorbis) != 0 || vorbis_block_init(&dsp, &block) != 0)
                    {
                        fail("the Vorbis decoder could not start");
                        return;
                    }
                    vorbis_ready = true;
                    // The headers end their page: the audio starts on the next.
                    audio_offset = consumed;
                }
                return;
            }
            if (vorbis_synthesis(&block, &packet) == 0)
            {
                vorbis_synthesis_blockin(&dsp, &block);
            }
            float** pcm = nullptr;
            int frames = 0;
            while ((frames = vorbis_synthesis_pcmout(&dsp, &pcm)) > 0)
            {
                append(static_cast<std::size_t>(frames),
                       [pcm](std::size_t frame, std::size_t channel) { return pcm[channel][frame]; });
                vorbis_synthesis_read(&dsp, frames);
            }
        }

        void opus_packet(const ogg_packet& packet)
        {
            const auto* bytes = reinterpret_cast<const std::byte*>(packet.packet);
            const auto size = static_cast<std::size_t>(packet.bytes);
            if (headers == 0)
            {
                const std::optional<opus_head> head = parse_opus_head(bytes, size, error);
                if (!head.has_value())
                {
                    failed = true;
                    return;
                }
                channels = head->channels;
                check_channels();
                if (failed)
                {
                    return;
                }
                int result = OPUS_OK;
                opus = opus_multistream_decoder_create(static_cast<opus_int32>(k_opus_rate),
                                                       static_cast<int>(head->channels),
                                                       static_cast<int>(head->streams),
                                                       static_cast<int>(head->coupled),
                                                       head->table.data(),
                                                       &result);
                if (result != OPUS_OK || opus == nullptr)
                {
                    fail("the Opus decoder could not start");
                    return;
                }
                opus_multistream_decoder_ctl(opus, OPUS_SET_GAIN(head->gain));
                sample_rate = k_opus_rate;
                pre_skip = head->pre_skip;
                skip_left = head->pre_skip;
                opus_output.resize(static_cast<std::size_t>(k_max_opus_frames) * channels);
                headers = 1;
                return;
            }
            if (headers == 1)
            {
                // The comment header, "OpusTags", carries nothing the decoder needs.
                headers = 2;
                // The headers end their page: the audio starts on the next.
                audio_offset = consumed;
                return;
            }
            const int frames = opus_multistream_decode_float(
                opus, packet.packet, static_cast<opus_int32>(packet.bytes), opus_output.data(), k_max_opus_frames, 0);
            if (frames < 0)
            {
                fail(std::string{"an Opus packet could not be decoded: "} + opus_strerror(frames));
                return;
            }
            const float* samples = opus_output.data();
            const std::size_t stride = channels;
            append(static_cast<std::size_t>(frames),
                   [samples, stride](std::size_t frame, std::size_t channel)
                   { return samples[frame * stride + channel]; });
        }

        void process(ogg_packet& packet)
        {
            if (!codec.has_value())
            {
                identify(packet);
            }
            if (failed)
            {
                return;
            }
            if (*codec == ogg_codec::vorbis)
            {
                vorbis_packet(packet);
            }
            else
            {
                opus_packet(packet);
            }
        }
    };

    ogg_audio_decoder::ogg_audio_decoder(std::uint32_t output_channels)
        : m_output_channels{std::clamp<std::uint32_t>(output_channels, 1, 8)},
          m_state{std::make_unique<state>(m_output_channels)}
    {
    }

    ogg_audio_decoder::~ogg_audio_decoder() = default;

    void ogg_audio_decoder::feed(const std::byte* bytes, std::size_t size)
    {
        if (size == 0 || m_state->failed)
        {
            return;
        }
        char* buffer = ogg_sync_buffer(&m_state->sync, static_cast<long>(size));
        if (buffer == nullptr)
        {
            m_state->fail("out of memory for the Ogg data");
            return;
        }
        std::memcpy(buffer, bytes, size);
        ogg_sync_wrote(&m_state->sync, static_cast<long>(size));
    }

    std::size_t ogg_audio_decoder::decode(float* out, std::size_t max_frames)
    {
        state& s = *m_state;
        std::size_t written = 0;
        while (written < max_frames)
        {
            const std::size_t stride = s.output_channels;
            const std::size_t pending = s.aligning ? 0 : (s.pending.size() - s.pending_at) / stride;
            if (pending > 0)
            {
                const std::size_t count = std::min(pending, max_frames - written);
                std::copy_n(s.pending.data() + s.pending_at, count * stride, out + written * stride);
                s.pending_at += count * stride;
                written += count;
                continue;
            }
            if (s.done || s.failed)
            {
                break;
            }
            ogg_packet packet;
            if (!s.next_packet(packet))
            {
                if (s.eos_page)
                {
                    s.done = true;
                    // A seek that reached the end before a page told where it
                    // was hands out what it decoded.
                    s.aligning = false;
                    continue;
                }
                break;
            }
            s.process(packet);
        }
        return written;
    }

    bool ogg_audio_decoder::finished() const noexcept
    {
        return m_state->done && m_state->pending_at == m_state->pending.size();
    }

    bool ogg_audio_decoder::failed() const noexcept
    {
        return m_state->failed;
    }

    const std::string& ogg_audio_decoder::error() const noexcept
    {
        return m_state->error;
    }

    std::size_t ogg_audio_decoder::buffered_bytes() const noexcept
    {
        return static_cast<std::size_t>(m_state->sync.fill - m_state->sync.returned);
    }

    std::uint32_t ogg_audio_decoder::sample_rate() const noexcept
    {
        return m_state->sample_rate;
    }

    std::optional<std::uint64_t> ogg_audio_decoder::audio_offset() const noexcept
    {
        return m_state->audio_offset;
    }

    bool ogg_audio_decoder::restart()
    {
        state& s = *m_state;
        if (!s.audio_offset.has_value() || s.failed)
        {
            return false;
        }
        ogg_sync_reset(&s.sync);
        if (s.stream_open)
        {
            ogg_stream_reset(&s.stream);
        }
        s.eos_page = false;
        s.end_granule = -1;
        s.done = false;
        s.pending.clear();
        s.pending_at = 0;
        s.produced = 0;
        s.consumed = *s.audio_offset;
        s.aligning = false;
        s.page_granule = -1;
        if (s.vorbis_ready)
        {
            vorbis_synthesis_restart(&s.dsp);
        }
        if (s.opus != nullptr)
        {
            opus_multistream_decoder_ctl(s.opus, OPUS_RESET_STATE);
            s.skip_left = s.pre_skip;
        }
        return true;
    }

    void ogg_audio_decoder::reset()
    {
        m_state = std::make_unique<state>(m_output_channels);
    }

    bool ogg_audio_decoder::read_headers()
    {
        state& s = *m_state;
        ogg_packet packet;
        while (!s.audio_offset.has_value() && !s.failed && s.next_packet(packet))
        {
            s.process(packet);
        }
        return s.audio_offset.has_value();
    }

    std::optional<std::uint32_t> ogg_audio_decoder::serial() const noexcept
    {
        if (!m_state->stream_open)
        {
            return std::nullopt;
        }
        return static_cast<std::uint32_t>(m_state->stream.serialno);
    }

    std::uint32_t ogg_audio_decoder::pre_skip() const noexcept
    {
        return m_state->pre_skip;
    }

    bool ogg_audio_decoder::seek(std::uint64_t byte_offset, std::uint64_t frame)
    {
        if (!restart())
        {
            return false;
        }
        state& s = *m_state;
        s.consumed = byte_offset;
        if (byte_offset == *s.audio_offset)
        {
            // From the first audio page the output's place is known: the
            // pre-skip and the frames before the one sought are dropped as
            // they come, and counted as given.
            s.skip_left = static_cast<std::uint32_t>(std::min<std::uint64_t>(frame + s.pre_skip, UINT32_MAX));
            s.produced = frame;
            return true;
        }
        s.skip_left = 0;
        s.aligning = true;
        s.seek_granule = frame + s.pre_skip;
        return true;
    }

    std::optional<ogg_page_position>
    find_ogg_page(const std::byte* bytes, std::size_t size, std::uint32_t serial) noexcept
    {
        ogg_sync_state sync{};
        ogg_sync_init(&sync);
        std::optional<ogg_page_position> found;
        char* buffer = size > 0 ? ogg_sync_buffer(&sync, static_cast<long>(size)) : nullptr;
        if (buffer != nullptr)
        {
            std::memcpy(buffer, bytes, size);
            ogg_sync_wrote(&sync, static_cast<long>(size));
            std::size_t at = 0;
            ogg_page page;
            for (;;)
            {
                const long result = ogg_sync_pageseek(&sync, &page);
                if (result == 0)
                {
                    break;
                }
                if (result < 0)
                {
                    // Bytes skipped to find the next page.
                    at += static_cast<std::size_t>(-result);
                    continue;
                }
                if (static_cast<std::uint32_t>(ogg_page_serialno(&page)) == serial && ogg_page_granulepos(&page) >= 0)
                {
                    found = ogg_page_position{at, ogg_page_granulepos(&page)};
                    break;
                }
                at += static_cast<std::size_t>(result);
            }
        }
        ogg_sync_clear(&sync);
        return found;
    }
} // namespace core
