// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/audio_encode.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <numeric>

#include <core/audio/ogg_audio.hpp>
#include <core/audio/wav.hpp>
#include <core/math/constants.hpp>

#include <ogg/ogg.h>
#include <opus.h>
#include <vorbis/codec.h>
#include <vorbis/vorbisenc.h>

namespace assets
{
    namespace
    {
        // The serial number of every logical stream the cook writes: one
        // stream per file, and a fixed one keeps the bytes reproducible.
        constexpr int k_stream_serial = 0x414c5048;
        constexpr std::uint32_t k_opus_rate = 48000;
        // 20 ms at 48 kHz.
        constexpr int k_opus_frame = 960;
        // Opus's recommended largest packet.
        constexpr int k_opus_max_packet = 4000;

        std::int32_t read_signed(const std::byte* at, std::uint32_t bytes)
        {
            std::uint32_t value = 0;
            for (std::uint32_t i = 0; i < bytes; ++i)
            {
                value |= static_cast<std::uint32_t>(at[i]) << (8 * i);
            }
            // Sign-extend from the sample's width.
            const std::uint32_t shift = 32 - bytes * 8;
            return static_cast<std::int32_t>(value << shift) >> shift;
        }

        std::optional<pcm_audio> decode_wav(const std::vector<std::byte>& bytes, std::string& error)
        {
            const std::optional<core::wav_layout> layout = core::read_wav_layout(bytes.data(), bytes.size());
            if (!layout.has_value() || layout->data_offset > bytes.size())
            {
                error = "neither a WAV nor an Ogg file";
                return std::nullopt;
            }
            const std::uint32_t width = layout->bits_per_sample / 8u;
            const bool integer = layout->format == 1 && width >= 1 && width <= 4;
            const bool floating = layout->format == 3 && (width == 4 || width == 8);
            if (!integer && !floating)
            {
                error = "a WAV sample format other than 8- to 32-bit integer or 32- or 64-bit float";
                return std::nullopt;
            }
            if (layout->channels < 1 || layout->channels > 8 || layout->sample_rate == 0)
            {
                error = "only audio of one to eight channels is encoded";
                return std::nullopt;
            }
            pcm_audio audio;
            audio.channels = layout->channels;
            audio.sample_rate = layout->sample_rate;
            const std::uint64_t available = bytes.size() - layout->data_offset;
            const std::uint64_t data = std::min(layout->data_bytes, available);
            const std::size_t samples = static_cast<std::size_t>(data / width);
            audio.samples.resize(samples - samples % audio.channels);
            const std::byte* at = bytes.data() + layout->data_offset;
            for (std::size_t i = 0; i < audio.samples.size(); ++i, at += width)
            {
                float value = 0.0f;
                if (floating && width == 4)
                {
                    std::memcpy(&value, at, sizeof(float));
                }
                else if (floating)
                {
                    double wide = 0.0;
                    std::memcpy(&wide, at, sizeof(double));
                    value = static_cast<float>(wide);
                }
                else if (width == 1)
                {
                    // 8-bit WAV is unsigned.
                    value = (static_cast<float>(static_cast<std::uint8_t>(*at)) - 128.0f) / 128.0f;
                }
                else
                {
                    const auto scale = static_cast<float>(1u << (width * 8 - 1));
                    value = static_cast<float>(read_signed(at, width)) / scale;
                }
                audio.samples[i] = std::clamp(value, -1.0f, 1.0f);
            }
            return audio;
        }

        std::optional<pcm_audio> decode_ogg(const std::vector<std::byte>& bytes, std::string& error)
        {
            const std::optional<core::ogg_audio_info> info =
                core::read_ogg_audio_info(bytes.data(), bytes.size(), bytes.data(), bytes.size(), &error);
            if (!info.has_value())
            {
                return std::nullopt;
            }
            // Mono and stereo decode to stereo; more channels (an ambisonic field's) as they are.
            const std::uint32_t decoded_channels = info->channels > 2 ? info->channels : 2;
            core::ogg_audio_decoder decoder{decoded_channels};
            decoder.feed(bytes.data(), bytes.size());
            std::vector<float> stereo;
            constexpr std::size_t k_block = 4096;
            for (;;)
            {
                const std::size_t at = stereo.size();
                stereo.resize(at + k_block * decoded_channels);
                const std::size_t frames = decoder.decode(stereo.data() + at, k_block);
                stereo.resize(at + frames * decoded_channels);
                if (frames == 0)
                {
                    break;
                }
            }
            if (decoder.failed())
            {
                error = decoder.error();
                return std::nullopt;
            }
            pcm_audio audio;
            audio.channels = info->channels;
            audio.sample_rate = info->sample_rate;
            if (audio.channels >= 2)
            {
                audio.samples = std::move(stereo);
            }
            else
            {
                // The decoder puts a mono stream on both channels.
                audio.samples.resize(stereo.size() / 2);
                for (std::size_t i = 0; i < audio.samples.size(); ++i)
                {
                    audio.samples[i] = stereo[i * 2];
                }
            }
            return audio;
        }

        void append_page(std::vector<std::byte>& out, const ogg_page& page)
        {
            const auto* header = reinterpret_cast<const std::byte*>(page.header);
            const auto* body = reinterpret_cast<const std::byte*>(page.body);
            out.insert(out.end(), header, header + page.header_len);
            out.insert(out.end(), body, body + page.body_len);
        }

        // Writes every page @p stream has ready, or with @p flush every page
        // it holds, even one not full.
        void drain_pages(ogg_stream_state& stream, std::vector<std::byte>& out, bool flush)
        {
            ogg_page page;
            while ((flush ? ogg_stream_flush(&stream, &page) : ogg_stream_pageout(&stream, &page)) != 0)
            {
                append_page(out, page);
            }
        }

        void put_u16(std::vector<unsigned char>& out, std::uint32_t value)
        {
            out.push_back(static_cast<unsigned char>(value & 0xffu));
            out.push_back(static_cast<unsigned char>((value >> 8) & 0xffu));
        }

        void put_u32(std::vector<unsigned char>& out, std::uint32_t value)
        {
            put_u16(out, value & 0xffffu);
            put_u16(out, value >> 16);
        }

        void put_text(std::vector<unsigned char>& out, const char* text)
        {
            out.insert(out.end(), text, text + std::strlen(text));
        }

        // A packet over @p bytes for ogg_stream_packetin, which copies them.
        ogg_packet packet_of(std::vector<unsigned char>& bytes, bool bos, std::int64_t granule, std::int64_t number)
        {
            ogg_packet packet{};
            packet.packet = bytes.data();
            packet.bytes = static_cast<long>(bytes.size());
            packet.b_o_s = bos ? 1 : 0;
            packet.granulepos = granule;
            packet.packetno = number;
            return packet;
        }

        // Releases libvorbis's encoder state, whichever stages it reached.
        struct vorbis_encoder
        {
            vorbis_info info{};
            vorbis_comment comment{};
            vorbis_dsp_state dsp{};
            vorbis_block block{};
            ogg_stream_state stream{};
            bool analysis{false};
            bool stream_open{false};

            vorbis_encoder()
            {
                vorbis_info_init(&info);
                vorbis_comment_init(&comment);
            }

            ~vorbis_encoder()
            {
                if (stream_open)
                {
                    ogg_stream_clear(&stream);
                }
                if (analysis)
                {
                    vorbis_block_clear(&block);
                    vorbis_dsp_clear(&dsp);
                }
                vorbis_comment_clear(&comment);
                vorbis_info_clear(&info);
            }

            vorbis_encoder(const vorbis_encoder&) = delete;
            vorbis_encoder& operator=(const vorbis_encoder&) = delete;
        };

        // The Vorbis encoder's ready blocks, as packets, into pages.
        void drain_vorbis(vorbis_encoder& encoder, std::vector<std::byte>& out)
        {
            while (vorbis_analysis_blockout(&encoder.dsp, &encoder.block) == 1)
            {
                vorbis_analysis(&encoder.block, nullptr);
                vorbis_bitrate_addblock(&encoder.block);
                ogg_packet packet;
                while (vorbis_bitrate_flushpacket(&encoder.dsp, &packet) != 0)
                {
                    ogg_stream_packetin(&encoder.stream, &packet);
                    drain_pages(encoder.stream, out, false);
                }
            }
        }

        struct opus_encoder_deleter
        {
            void operator()(OpusEncoder* encoder) const noexcept
            {
                opus_encoder_destroy(encoder);
            }
        };

        struct ogg_stream
        {
            ogg_stream_state state{};

            ogg_stream()
            {
                ogg_stream_init(&state, k_stream_serial);
            }

            ~ogg_stream()
            {
                ogg_stream_clear(&state);
            }

            ogg_stream(const ogg_stream&) = delete;
            ogg_stream& operator=(const ogg_stream&) = delete;
        };
    } // namespace

    std::optional<pcm_audio> decode_audio(const std::vector<std::byte>& bytes, std::string& error)
    {
        return core::is_ogg(bytes.data(), bytes.size()) ? decode_ogg(bytes, error) : decode_wav(bytes, error);
    }

    pcm_audio resample_audio(const pcm_audio& audio, std::uint32_t sample_rate, bool loop)
    {
        if (audio.sample_rate == sample_rate || audio.sample_rate == 0 || sample_rate == 0 || audio.channels == 0 ||
            audio.frames() == 0)
        {
            return audio;
        }
        // A Lanczos-windowed sinc of k_lobes zero crossings either side, its
        // cutoff at the lower rate's Nyquist frequency. Output frame f lies
        // at input position f * in / out, whose fraction takes one of
        // out / gcd(in, out) values, so the filter's weights are computed
        // once per fraction.
        constexpr int k_lobes = 16;
        const std::uint64_t in_rate = audio.sample_rate;
        const std::uint64_t out_rate = sample_rate;
        const std::uint64_t common = std::gcd(in_rate, out_rate);
        const std::uint64_t phases = out_rate / common;
        const double cutoff = std::min(1.0, static_cast<double>(out_rate) / static_cast<double>(in_rate));
        const auto reach = static_cast<std::int64_t>(std::ceil(k_lobes / cutoff));
        const auto taps = static_cast<std::size_t>(reach * 2);
        const auto sinc = [](double x)
        {
            if (std::abs(x) < 1e-9)
            {
                return 1.0;
            }
            const double px = static_cast<double>(core::math::pi) * x;
            return std::sin(px) / px;
        };
        // The weights of input frames base - reach + 1 .. base + reach for
        // an output frame at base + phase * common / out.
        std::vector<float> weights(static_cast<std::size_t>(phases) * taps);
        for (std::uint64_t phase = 0; phase < phases; ++phase)
        {
            const double fraction = static_cast<double>(phase * common) / static_cast<double>(out_rate);
            double total = 0.0;
            for (std::size_t k = 0; k < taps; ++k)
            {
                const double distance = (static_cast<double>(k) - static_cast<double>(reach) + 1.0 - fraction) * cutoff;
                const double weight = std::abs(distance) < k_lobes ? sinc(distance) * sinc(distance / k_lobes) : 0.0;
                weights[phase * taps + k] = static_cast<float>(weight);
                total += weight;
            }
            for (std::size_t k = 0; k < taps; ++k)
            {
                weights[phase * taps + k] = static_cast<float>(weights[phase * taps + k] / total);
            }
        }

        const std::size_t in_frames = audio.frames();
        const std::size_t out_frames = static_cast<std::size_t>((in_frames * out_rate + in_rate / 2) / in_rate);
        pcm_audio out;
        out.channels = audio.channels;
        out.sample_rate = sample_rate;
        out.samples.resize(out_frames * audio.channels);
        const auto frame_count = static_cast<std::int64_t>(in_frames);
        for (std::size_t frame = 0; frame < out_frames; ++frame)
        {
            const std::uint64_t position = frame * in_rate;
            const auto first = static_cast<std::int64_t>(position / out_rate) - reach + 1;
            const float* row = weights.data() + (position % out_rate) / common * taps;
            // Near an end the kernel reaches past the samples: a loop takes
            // them from its other end, anything else leaves them out and
            // weighs the rest to a sum of 1, so a constant stays constant.
            const bool inside = first >= 0 && first + static_cast<std::int64_t>(taps) <= frame_count;
            double used = 1.0;
            if (!inside && !loop)
            {
                used = 0.0;
                for (std::size_t k = 0; k < taps; ++k)
                {
                    const std::int64_t at = first + static_cast<std::int64_t>(k);
                    used += at >= 0 && at < frame_count ? static_cast<double>(row[k]) : 0.0;
                }
            }
            for (std::uint32_t channel = 0; channel < audio.channels; ++channel)
            {
                double sum = 0.0;
                for (std::size_t k = 0; k < taps; ++k)
                {
                    std::int64_t at = first + static_cast<std::int64_t>(k);
                    if (!inside)
                    {
                        if (loop)
                        {
                            at = ((at % frame_count) + frame_count) % frame_count;
                        }
                        else if (at < 0 || at >= frame_count)
                        {
                            continue;
                        }
                    }
                    sum += static_cast<double>(row[k]) *
                           audio.samples[static_cast<std::size_t>(at) * audio.channels + channel];
                }
                const double value = used != 0.0 ? sum / used : 0.0;
                out.samples[frame * audio.channels + channel] = static_cast<float>(std::clamp(value, -1.0, 1.0));
            }
        }
        return out;
    }

    std::vector<std::byte> encode_ogg_vorbis(const pcm_audio& audio, float quality, std::string& error)
    {
        if (audio.channels < 1 || audio.channels > 8 || audio.sample_rate == 0)
        {
            error = "only audio of one to eight channels is encoded";
            return {};
        }
        vorbis_encoder encoder;
        if (vorbis_encode_init_vbr(&encoder.info,
                                   static_cast<long>(audio.channels),
                                   static_cast<long>(audio.sample_rate),
                                   std::clamp(quality, -0.1f, 1.0f)) != 0)
        {
            error = "the Vorbis encoder does not take this rate, channel count and quality";
            return {};
        }
        vorbis_comment_add_tag(&encoder.comment, "ENCODER", "AlphaEngine cook");
        if (vorbis_analysis_init(&encoder.dsp, &encoder.info) != 0 ||
            vorbis_block_init(&encoder.dsp, &encoder.block) != 0)
        {
            error = "the Vorbis encoder could not start";
            return {};
        }
        encoder.analysis = true;
        ogg_stream_init(&encoder.stream, k_stream_serial);
        encoder.stream_open = true;

        std::vector<std::byte> out;
        ogg_packet identification;
        ogg_packet comment;
        ogg_packet setup;
        vorbis_analysis_headerout(&encoder.dsp, &encoder.comment, &identification, &comment, &setup);
        ogg_stream_packetin(&encoder.stream, &identification);
        ogg_stream_packetin(&encoder.stream, &comment);
        ogg_stream_packetin(&encoder.stream, &setup);
        // The headers end their own page, so the audio starts on a page of its own.
        drain_pages(encoder.stream, out, true);

        constexpr std::size_t k_block = 1024;
        const std::size_t frames = audio.frames();
        for (std::size_t first = 0; first < frames; first += k_block)
        {
            const std::size_t count = std::min(k_block, frames - first);
            float** buffer = vorbis_analysis_buffer(&encoder.dsp, static_cast<int>(count));
            for (std::size_t i = 0; i < count; ++i)
            {
                for (std::uint32_t channel = 0; channel < audio.channels; ++channel)
                {
                    buffer[channel][i] = audio.samples[(first + i) * audio.channels + channel];
                }
            }
            vorbis_analysis_wrote(&encoder.dsp, static_cast<int>(count));
            drain_vorbis(encoder, out);
        }
        vorbis_analysis_wrote(&encoder.dsp, 0);
        drain_vorbis(encoder, out);
        drain_pages(encoder.stream, out, true);
        return out;
    }

    std::vector<std::byte> encode_ogg_opus(const pcm_audio& audio, std::uint32_t bitrate, bool loop, std::string& error)
    {
        if (audio.channels < 1 || audio.channels > 2 || audio.sample_rate == 0)
        {
            error = "only mono and stereo audio is encoded";
            return {};
        }
        const pcm_audio input = resample_audio(audio, k_opus_rate, loop);
        const auto channels = static_cast<int>(input.channels);
        int result = OPUS_OK;
        const std::unique_ptr<OpusEncoder, opus_encoder_deleter> encoder{
            opus_encoder_create(static_cast<opus_int32>(k_opus_rate), channels, OPUS_APPLICATION_AUDIO, &result)};
        if (result != OPUS_OK || encoder == nullptr)
        {
            error = "the Opus encoder could not start";
            return {};
        }
        opus_encoder_ctl(encoder.get(), OPUS_SET_BITRATE(static_cast<opus_int32>(bitrate)));
        opus_int32 lookahead = 0;
        opus_encoder_ctl(encoder.get(), OPUS_GET_LOOKAHEAD(&lookahead));
        const auto pre_skip = static_cast<std::uint32_t>(lookahead);

        ogg_stream stream;
        std::vector<std::byte> out;
        std::int64_t packet_number = 0;

        std::vector<unsigned char> head;
        put_text(head, "OpusHead");
        head.push_back(1);
        head.push_back(static_cast<unsigned char>(channels));
        put_u16(head, pre_skip);
        put_u32(head, audio.sample_rate);
        put_u16(head, 0);
        head.push_back(0);
        ogg_packet head_packet = packet_of(head, true, 0, packet_number++);
        ogg_stream_packetin(&stream.state, &head_packet);
        drain_pages(stream.state, out, true);

        std::vector<unsigned char> tags;
        put_text(tags, "OpusTags");
        constexpr const char* k_vendor = "AlphaEngine cook";
        put_u32(tags, static_cast<std::uint32_t>(std::strlen(k_vendor)));
        put_text(tags, k_vendor);
        put_u32(tags, 0);
        ogg_packet tags_packet = packet_of(tags, false, 0, packet_number++);
        ogg_stream_packetin(&stream.state, &tags_packet);
        drain_pages(stream.state, out, true);

        // The encoder's look-ahead delays its output by the pre-skip, so it
        // is fed that much silence past the end; the last page's granule
        // position then trims the stream to the frames given.
        const std::size_t frames = input.frames();
        const std::size_t total = frames + pre_skip;
        std::vector<float> frame_samples(static_cast<std::size_t>(k_opus_frame) * input.channels);
        std::vector<unsigned char> packet(k_opus_max_packet);
        for (std::size_t first = 0; first < total; first += k_opus_frame)
        {
            std::fill(frame_samples.begin(), frame_samples.end(), 0.0f);
            if (first < frames)
            {
                const std::size_t count = std::min<std::size_t>(k_opus_frame, frames - first);
                std::copy_n(
                    input.samples.data() + first * input.channels, count * input.channels, frame_samples.data());
            }
            const opus_int32 bytes =
                opus_encode_float(encoder.get(), frame_samples.data(), k_opus_frame, packet.data(), k_opus_max_packet);
            if (bytes < 0)
            {
                error = std::string{"Opus encoding failed: "} + opus_strerror(bytes);
                return {};
            }
            const bool last = first + k_opus_frame >= total;
            const std::int64_t granule =
                last ? static_cast<std::int64_t>(total) : static_cast<std::int64_t>(first + k_opus_frame);
            std::vector<unsigned char> payload(packet.begin(), packet.begin() + bytes);
            ogg_packet audio_packet = packet_of(payload, false, granule, packet_number++);
            audio_packet.e_o_s = last ? 1 : 0;
            ogg_stream_packetin(&stream.state, &audio_packet);
            drain_pages(stream.state, out, false);
        }
        drain_pages(stream.state, out, true);
        return out;
    }
} // namespace assets
