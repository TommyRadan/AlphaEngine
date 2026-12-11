// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "audio"
#include <core/audio/audio.hpp>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_convolution.hpp>
#include <core/audio/audio_graph_voice.hpp>
#include <core/audio/audio_stream.hpp>
#include <core/audio/ogg_audio.hpp>
#include <core/audio/wav.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

namespace core
{
    namespace
    {
        // A source shorter than this carries no direction; treat the
        // listener and the voice as coincident rather than divide by ~0.
        constexpr float degenerate_length = 1e-6f;

        // Commands the queue holds before the main thread holds further ones
        // back: many frames' worth of voice changes and poses.
        constexpr std::size_t k_command_capacity = 4096;

        // Simple linear pan law: full signal to one side at |pan| == 1,
        // equal signal to both at pan == 0. Not equal-power, but this
        // subsystem keeps its DSP deliberately minimal.
        void pan_gains(float gain, float pan, float& left, float& right) noexcept
        {
            const float p = std::clamp(pan, -1.0f, 1.0f);
            left = gain * std::clamp(1.0f - p, 0.0f, 1.0f);
            right = gain * std::clamp(1.0f + p, 0.0f, 1.0f);
        }

        float sanitized_pitch(float pitch) noexcept
        {
            return pitch > 0.0f ? pitch : 1.0f;
        }

        core::math::vec3 finite_or_zero(const core::math::vec3& value) noexcept
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) ? value
                                                                                              : core::math::vec3{};
        }

        float finite_or(float value, float fallback) noexcept
        {
            return std::isfinite(value) ? value : fallback;
        }

        // @p shape with its values made usable: no negative or non-finite factor, radius or gain, the cones within a
        // full turn, the outer one no narrower than the inner, and the air's curve sanitized.
        audio_spatial_shape sanitized_shape(const audio_spatial_shape& shape) noexcept
        {
            audio_spatial_shape sane = shape;
            sane.doppler = std::max(finite_or(shape.doppler, 1.0f), 0.0f);
            sane.spread = std::max(finite_or(shape.spread, 0.0f), 0.0f);
            sane.cone.inner_angle =
                std::clamp(finite_or(shape.cone.inner_angle, core::math::two_pi), 0.0f, core::math::two_pi);
            sane.cone.outer_angle = std::clamp(
                finite_or(shape.cone.outer_angle, core::math::two_pi), sane.cone.inner_angle, core::math::two_pi);
            sane.cone.outer_gain = std::clamp(finite_or(shape.cone.outer_gain, 1.0f), 0.0f, 1.0f);
            sane.cone.outer_cutoff =
                std::clamp(finite_or(shape.cone.outer_cutoff, k_audio_open_cutoff), 10.0f, k_audio_open_cutoff);
            sane.air.cutoff = std::clamp(finite_or(shape.air.cutoff, k_audio_open_cutoff), 10.0f, k_audio_open_cutoff);
            sane.air.curve = sanitize(shape.air.curve);
            return sane;
        }

        // The Doppler ratio of frame @p frame of a block of @p frames of a
        // voice, ramping from its block's start to its end.
        template<typename Voice>
        double doppler_at(const Voice& v, std::size_t frame, std::size_t frames) noexcept
        {
            const float along = static_cast<float>(frame + 1) / static_cast<float>(std::max<std::size_t>(frames, 1));
            return static_cast<double>(v.doppler_from + (v.doppler_to - v.doppler_from) * along);
        }

        // Whether a voice of the mix plays one channel, which the head model may place: a mono clip's, or a mono
        // graph's.
        template<typename Voice>
        bool is_mono(const Voice& v) noexcept
        {
            if (v.graph != nullptr)
            {
                return !v.graph->program().stereo;
            }
            return v.clip != nullptr && v.clip->source_channels == 1;
        }

        bool same_pose(const core::math::vec3& a, const core::math::vec3& b) noexcept
        {
            return a.x == b.x && a.y == b.y && a.z == b.z;
        }

        // @p axis less its part along the unit @p along, made of unit length;
        // @p fallback when nothing is left of it.
        core::math::vec3 square_to(const core::math::vec3& axis,
                                   const core::math::vec3& along,
                                   const core::math::vec3& fallback) noexcept
        {
            const core::math::vec3 rest = axis - along * core::math::dot(axis, along);
            const float length = core::math::length(rest);
            return length > degenerate_length ? rest / length : fallback;
        }

        // The channels of the source a WAV file's bytes hold: 1 for mono, 2
        // for stereo or more, and for a header that cannot be read.
        std::uint32_t wav_source_channels(const std::vector<std::byte>& bytes) noexcept
        {
            const std::optional<wav_layout> layout = read_wav_layout(bytes.data(), bytes.size());
            return layout.has_value() && layout->channels == 1 ? 1 : 2;
        }

        // Whether a mix of @p mixer's places a spatial voice through the head
        // model: on headphones, or on two speakers with the hrtf spatialization.
        template<typename Mixer>
        bool binaural_layout(const Mixer& mixer) noexcept
        {
            return mixer.channels == 2 &&
                   (mixer.speakers == audio_speakers::headphones || mixer.spatialization == audio_spatialization::hrtf);
        }

        // The azimuth, in degrees to the left of straight ahead, of @p direction in the listener's head.
        float azimuth_of(const hrtf_direction& direction) noexcept
        {
            if (std::abs(direction.right) < 1e-6f && std::abs(direction.forward) < 1e-6f)
            {
                return 0.0f;
            }
            return std::atan2(-direction.right, direction.forward) * 180.0f / core::math::pi;
        }
    } // namespace

    audio::audio(std::unique_ptr<audio_output> output, std::unique_ptr<audio_decoder> decoder)
        : m_output{std::move(output)}, m_decoder{std::move(decoder)}, m_voices(k_max_logical_voices),
          m_commands{k_command_capacity}
    {
        for (const auto& [name, parent] : {std::pair{"master", audio_buses::none},
                                           std::pair{"music", audio_buses::master},
                                           std::pair{"effects", audio_buses::master},
                                           std::pair{"voice", audio_buses::master},
                                           std::pair{"ui", audio_buses::master}})
        {
            bus_record& bus = m_buses.emplace_back();
            bus.name = name;
            bus.parent = parent;
        }
        reset_mixer_buses();
    }

    audio::~audio()
    {
        quit();
    }

    void audio::init()
    {
        LOG_INF("Init core::audio");

        if (m_output == nullptr)
        {
            // Handed no output on purpose (a headless engine's), not for want
            // of a device.
            LOG_INF("core::audio: no audio output; audio is disabled");
            return;
        }

        configure_speakers(m_speakers);
        m_available = open_output();
    }

    bool audio::open_output()
    {
        m_output_channels = core::output_channels(m_speakers, m_output->device_channels());
        m_mixer.output_channels = m_output_channels;
        if (m_output_channels < m_mixer.channels)
        {
            m_mixer.downmix = downmix_matrix(m_speakers, m_output_channels);
            LOG_INF("core::audio: the device plays %u channels; the %.*s mix is folded into them",
                    m_output_channels,
                    static_cast<int>(to_string(m_speakers).size()),
                    to_string(m_speakers).data());
        }
        std::string error;
        if (!m_output->open(
                k_mixer_sample_rate,
                m_output_channels,
                [this](float* samples, std::size_t frame_count) { render(samples, frame_count); },
                error))
        {
            LOG_WRN("core::audio: %s; audio is disabled", error.c_str());
            m_mixer.output_channels = m_mixer.channels;
            return false;
        }
        LOG_INF("core::audio: opened '%s' (%u Hz, %u ch, %.*s), mixing on the device's thread",
                m_output->name().c_str(),
                k_mixer_sample_rate,
                m_output_channels,
                static_cast<int>(to_string(m_speakers).size()),
                to_string(m_speakers).data());
        return true;
    }

    std::unique_ptr<audio_effect> audio::make_effect(const audio_effect_params& params) const
    {
        // The record holds a convolution's responses, which it retires as
        // the mix lets go of them; the effect plays them without holding them.
        audio_effect_params unheld = params;
        unheld.response = nullptr;
        unheld.second_response = nullptr;
        auto effect = std::make_unique<audio_effect>(unheld, k_mixer_sample_rate, channels(), lfe_channel(m_speakers));
        if (params.type == audio_effect_type::convolution)
        {
            const audio_effect_params made = effect->params();
            effect->set_mix_params(made, params.response.get(), params.second_response.get());
        }
        return effect;
    }

    void audio::configure_speakers(audio_speakers speakers)
    {
        // No device runs: every change posted so far reaches the mix first.
        do
        {
            apply_commands();
            pump_overflow();
        } while (!m_overflow.empty());
        const std::uint32_t before = m_mixer.channels;
        m_speakers = speakers;
        m_mixer.speakers = speakers;
        m_mixer.channels = channel_count(speakers);
        m_mixer.lfe = lfe_channel(speakers);
        m_mixer.output_channels = m_mixer.channels;
        m_output_channels = m_mixer.channels;
        if (m_mixer.channels == before)
        {
            return;
        }
        // Every effect made anew for the new count of channels, the mix
        // holding none of the old ones.
        for (std::size_t bus = 0; bus < m_buses.size(); ++bus)
        {
            for (effect_record& record : m_buses[bus].effects)
            {
                audio_effect_params params = record.params;
                record.effect = make_effect(params);
            }
            m_mixer.buses[bus].effects = {};
            for (std::size_t slot = 0; slot < m_buses[bus].effects.size(); ++slot)
            {
                m_mixer.buses[bus].effects[slot] = m_buses[bus].effects[slot].effect.get();
            }
        }
    }

    void audio::set_speakers(audio_speakers speakers)
    {
#if defined(__EMSCRIPTEN__)
        if (channel_count(speakers) > 2)
        {
            LOG_WRN("core::audio: a browser plays two channels; %.*s falls back to stereo",
                    static_cast<int>(to_string(speakers).size()),
                    to_string(speakers).data());
            speakers = audio_speakers::stereo;
        }
#endif
        if (speakers == m_speakers)
        {
            return;
        }
        const bool reopen = m_available;
        if (reopen)
        {
            // The mix is the main thread's again while the layout changes.
            m_output->close();
            m_available = false;
        }
        configure_speakers(speakers);
        if (reopen)
        {
            m_available = open_output();
        }
    }

    void audio::quit()
    {
        // engine::quit() calls this explicitly and the destructor calls it
        // again as a safety net (see ~audio); only log once there is
        // something left to close, so the ordinary shutdown path prints one
        // line rather than two.
        if (m_available)
        {
            LOG_INF("Quit core::audio");
            // No render call runs once this returns: the mix is the main
            // thread's again.
            m_output->close();
        }
        m_available = false;

        command discarded;
        while (m_commands.try_pop(discarded))
        {
        }
        m_overflow.clear();
        m_mixer = mixer_state{};
        m_mixer.spatialization = m_spatialization;
        m_binaural_voices.store(0, std::memory_order_relaxed);
        m_mix_frame.store(0, std::memory_order_relaxed);
        for (bus_record& bus : m_buses)
        {
            bus.blending = false;
        }
        reset_mixer_buses();
        for (std::size_t index = 0; index < m_slots.size(); ++index)
        {
            if (m_slots[index].taken())
            {
                free_slot(index, true);
            }
            m_finished[index].store(0, std::memory_order_relaxed);
            m_cursor_generations[index].store(0, std::memory_order_relaxed);
        }
        for (std::size_t index = 0; index < m_voices.size(); ++index)
        {
            if (m_voices[index].active)
            {
                free_voice(index);
            }
        }
        m_retired_clips.clear();
        m_retired_effects.clear();
        m_commands_posted = 0;
        m_commands_applied.store(0, std::memory_order_relaxed);
        m_posted_listener = listener_pose{};
        m_time_scale = 1.0f;
        m_suspended = false;
        m_listeners.clear();
        m_clips.clear();
    }

    std::shared_ptr<audio_clip>
    audio::decode_wav(const std::vector<std::byte>& bytes, const std::string& label, std::uint32_t channels)
    {
        if (m_decoder == nullptr)
        {
            LOG_ERR("core::audio: no decoder for '%s'", label.c_str());
            return nullptr;
        }
        if (channels != k_mixer_channels)
        {
            // A sound field keeps the file's channels, which must be as many.
            const std::optional<wav_layout> layout = read_wav_layout(bytes.data(), bytes.size());
            if (!layout.has_value() || layout->channels != channels)
            {
                LOG_ERR("core::audio: '%s' is ambisonic but does not hold %u channels", label.c_str(), channels);
                return nullptr;
            }
        }

        auto clip = std::make_shared<audio_clip>();
        std::string error;
        if (!m_decoder->decode_wav(bytes, k_mixer_sample_rate, channels, clip->samples, error))
        {
            LOG_ERR("core::audio: could not decode '%s': %s", label.c_str(), error.c_str());
            return nullptr;
        }

        clip->channels = channels;
        clip->ambisonic = channels != k_mixer_channels;
        clip->frame_count = static_cast<std::uint32_t>(clip->samples.size() / channels);
        if (clip->frame_count == 0)
        {
            LOG_ERR("core::audio: '%s' decoded to no audio data", label.c_str());
            return nullptr;
        }

        clip->source_channels = wav_source_channels(bytes);
        clip->accounted = memory::tracked_block{memory::tag::audio, clip->samples.size() * sizeof(float)};
        LOG_DBG("core::audio: loaded '%s' (%u frames @ %u Hz)", label.c_str(), clip->frame_count, k_mixer_sample_rate);
        return clip;
    }

    void audio::set_stream_threshold(double seconds) noexcept
    {
        m_stream_threshold = std::max(seconds, 0.0);
    }

    void audio::set_io(async_io* io) noexcept
    {
        m_io = io;
    }

    void audio::set_path_resolver(std::function<std::filesystem::path(const std::filesystem::path&)> resolver)
    {
        m_resolver = std::move(resolver);
    }

    void audio::set_clip_settings_resolver(std::function<audio_clip_settings(const std::filesystem::path&)> resolver)
    {
        m_clip_settings = std::move(resolver);
    }

    std::shared_ptr<audio_clip>
    audio::decode_ogg(const std::vector<std::byte>& bytes, const std::string& label, std::uint32_t channels)
    {
        const std::optional<ogg_audio_info> info =
            read_ogg_audio_info(bytes.data(), bytes.size(), bytes.data(), bytes.size());
        ogg_audio_decoder decoder{channels};
        decoder.feed(bytes.data(), bytes.size());
        auto clip = std::make_shared<audio_clip>();
        // The length the last page states sizes the samples at once, as far
        // as the file's bytes could hold it: 64 frames a byte is Opus at its
        // lowest bitrate, so a length a corrupt page overstates reserves no
        // more than that, and the samples grow with what really decodes.
        constexpr std::uint64_t k_max_frames_per_byte = 64;
        if (info.has_value())
        {
            const std::uint64_t frames = std::min<std::uint64_t>(
                {info->frames, std::uint64_t{bytes.size()} * k_max_frames_per_byte, UINT32_MAX});
            clip->samples.reserve(static_cast<std::size_t>(frames) * channels);
        }
        constexpr std::size_t k_block_frames = 4096;
        for (;;)
        {
            const std::size_t at = clip->samples.size();
            clip->samples.resize(at + k_block_frames * channels);
            const std::size_t frames = decoder.decode(clip->samples.data() + at, k_block_frames);
            clip->samples.resize(at + frames * channels);
            if (frames == 0)
            {
                break;
            }
        }
        if (decoder.failed())
        {
            LOG_ERR("core::audio: could not decode '%s': %s", label.c_str(), decoder.error().c_str());
            return nullptr;
        }
        if (clip->samples.size() / channels > UINT32_MAX)
        {
            LOG_ERR("core::audio: '%s' is too long to decode whole", label.c_str());
            return nullptr;
        }
        clip->channels = channels;
        clip->ambisonic = channels != k_mixer_channels;
        clip->frame_count = static_cast<std::uint32_t>(clip->samples.size() / channels);
        if (clip->frame_count == 0)
        {
            LOG_ERR("core::audio: '%s' decoded to no audio data", label.c_str());
            return nullptr;
        }
        clip->samples.shrink_to_fit();
        clip->sample_rate = decoder.sample_rate();
        clip->source_channels = info.has_value() && info->channels == 1 ? 1 : 2;
        clip->accounted = memory::tracked_block{memory::tag::audio, clip->samples.size() * sizeof(float)};
        LOG_DBG("core::audio: loaded '%s' (%u frames @ %u Hz)", label.c_str(), clip->frame_count, clip->sample_rate);
        return clip;
    }

    std::shared_ptr<audio_clip>
    audio::open_streamed(const std::filesystem::path& path, const std::string& label, std::uint32_t channels)
    {
        if (m_stream_threshold <= 0.0)
        {
            return nullptr;
        }
        // The header, up to the data chunk, lies in the first few KiB.
        constexpr std::uint64_t k_header_bytes = 4096;
        const std::optional<std::uint64_t> size = core::default_vfs().file_size(path);
        if (!size.has_value())
        {
            return nullptr;
        }
        std::vector<std::byte> header;
        if (!core::default_vfs().read_file_range(path, 0, std::min(*size, k_header_bytes), header))
        {
            return nullptr;
        }
        if (is_ogg(header.data(), header.size()))
        {
            return open_streamed_ogg(path, label, header, *size, channels);
        }
        std::optional<wav_layout> layout = read_wav_layout(header.data(), header.size());
        if (!layout.has_value() || !wav_streamable(*layout, channels) || layout->data_offset >= *size)
        {
            return nullptr;
        }
        // A data chunk that claims more than the file holds keeps what is there.
        layout->data_bytes = std::min(layout->data_bytes, *size - layout->data_offset);
        const std::uint64_t frames = layout->frame_count();
        const double seconds = static_cast<double>(frames) / static_cast<double>(layout->sample_rate);
        if (seconds < m_stream_threshold || frames > UINT32_MAX)
        {
            return nullptr;
        }
        auto clip = std::make_shared<audio_clip>();
        clip->frame_count = static_cast<std::uint32_t>(frames);
        clip->sample_rate = layout->sample_rate;
        clip->source_channels = layout->channels == 1 ? 1 : 2;
        clip->channels = channels;
        clip->ambisonic = channels != k_mixer_channels;
        clip->stream = audio_clip::stream_source{path, *layout};
        LOG_DBG("core::audio: '%s' streams (%.1f s @ %u Hz, %u channels)",
                label.c_str(),
                seconds,
                layout->sample_rate,
                static_cast<unsigned>(layout->channels));
        return clip;
    }

    std::shared_ptr<audio_clip> audio::open_streamed_ogg(const std::filesystem::path& path,
                                                         const std::string& label,
                                                         const std::vector<std::byte>& header,
                                                         std::uint64_t size,
                                                         std::uint32_t channels)
    {
        // The last page, which states the length, lies in the last 64 KiB
        // (a page is at most 65307 bytes).
        constexpr std::uint64_t k_tail_bytes = 65536 + 27;
        const std::uint64_t tail_offset = size > k_tail_bytes ? size - k_tail_bytes : 0;
        std::vector<std::byte> tail;
        if (!core::default_vfs().read_file_range(path, tail_offset, size - tail_offset, tail))
        {
            return nullptr;
        }
        std::string error;
        const std::optional<ogg_audio_info> info =
            read_ogg_audio_info(header.data(), header.size(), tail.data(), tail.size(), &error);
        if (!info.has_value() ||
            (channels == k_mixer_channels ? info->channels > k_mixer_channels : info->channels != channels))
        {
            // Decoding it whole reports why it cannot play.
            return nullptr;
        }
        const double seconds = static_cast<double>(info->frames) / static_cast<double>(info->sample_rate);
        if (seconds < m_stream_threshold || info->frames > UINT32_MAX)
        {
            return nullptr;
        }
        auto clip = std::make_shared<audio_clip>();
        clip->frame_count = static_cast<std::uint32_t>(info->frames);
        clip->sample_rate = info->sample_rate;
        clip->source_channels = info->channels == 1 ? 1 : 2;
        clip->channels = channels;
        clip->ambisonic = channels != k_mixer_channels;
        clip->stream = audio_clip::stream_source{.path = path, .layout = {}, .ogg = info, .file_bytes = size};
        LOG_DBG("core::audio: '%s' streams (%s, %.1f s @ %u Hz, %u channels)",
                label.c_str(),
                info->codec == ogg_codec::opus ? "Opus" : "Vorbis",
                seconds,
                info->sample_rate,
                info->channels);
        return clip;
    }

    std::shared_ptr<audio_clip> audio::load_clip(const std::filesystem::path& path)
    {
        const std::string key = core::default_vfs().canonical_key(path);
        if (auto it = m_clips.find(key); it != m_clips.end())
        {
            if (std::shared_ptr<audio_clip> existing = it->second.lock())
            {
                return existing;
            }
        }

        // The clip is known by the path it is asked for; its bytes may come
        // from the file the resolver maps it to.
        const std::filesystem::path file = resolve_path(path);
        // A sound field keeps its four channels.
        const std::uint32_t channels = m_clip_settings && m_clip_settings(path).ambisonic ? 4 : k_mixer_channels;
        if (std::shared_ptr<audio_clip> streamed = open_streamed(file, core::os::path_to_utf8(path), channels))
        {
            streamed->key = key;
            m_clips[key] = streamed;
            return streamed;
        }

        std::shared_ptr<audio_clip> clip = decode_whole(file, core::os::path_to_utf8(path), channels);
        if (clip == nullptr)
        {
            return nullptr;
        }

        clip->key = key;
        m_clips[key] = clip;
        return clip;
    }

    std::filesystem::path audio::resolve_path(const std::filesystem::path& path) const
    {
        if (m_resolver)
        {
            if (std::filesystem::path resolved = m_resolver(path); !resolved.empty())
            {
                return resolved;
            }
        }
        return path;
    }

    std::shared_ptr<audio_clip>
    audio::decode_whole(const std::filesystem::path& file, const std::string& label, std::uint32_t channels)
    {
        std::vector<std::byte> bytes;
        std::string error;
        if (!core::default_vfs().read_file(file, bytes, &error))
        {
            LOG_ERR("core::audio: could not read '%s': %s", core::os::path_to_utf8(file).c_str(), error.c_str());
            return nullptr;
        }
        return is_ogg(bytes.data(), bytes.size()) ? decode_ogg(bytes, label, channels)
                                                  : decode_wav(bytes, label, channels);
    }

    std::shared_ptr<const audio_impulse_response> audio::load_impulse_response(const std::filesystem::path& path)
    {
        static_assert(audio_impulse_response::k_partition_frames == k_block_frames,
                      "a convolution's partitions are the mix's blocks");
        const std::string key = core::default_vfs().canonical_key(path);
        if (auto it = m_responses.find(key); it != m_responses.end())
        {
            if (std::shared_ptr<const audio_impulse_response> existing = it->second.lock())
            {
                return existing;
            }
        }
        const std::string label = core::os::path_to_utf8(path);
        const std::shared_ptr<audio_clip> clip = decode_whole(resolve_path(path), label);
        if (clip == nullptr)
        {
            return nullptr;
        }
        std::shared_ptr<audio_impulse_response> response = make_impulse_response(*clip, k_mixer_sample_rate);
        if (response == nullptr)
        {
            LOG_ERR("core::audio: the impulse response '%s' is silent", label.c_str());
            return nullptr;
        }
        response->key = key;
        m_responses[key] = response;
        return response;
    }

    // --- Main thread --------------------------------------------------------

    void audio::post(const command& change)
    {
        ++m_commands_posted;
        if (m_overflow.empty() && m_commands.try_push(change))
        {
            return;
        }
        // The mix has not drained the queue for a long while (a device that
        // stopped pulling); hold the change back rather than drop or reorder
        // it, and hand it over as the queue frees up.
        if (!m_overflow_warned)
        {
            LOG_WRN("core::audio: the command queue is full; holding changes until the mix catches up");
            m_overflow_warned = true;
        }
        m_overflow.push_back(change);
        pump_overflow();
    }

    void audio::pump_overflow()
    {
        std::size_t handed = 0;
        while (handed < m_overflow.size() && m_commands.try_push(m_overflow[handed]))
        {
            ++handed;
        }
        m_overflow.erase(m_overflow.begin(), m_overflow.begin() + static_cast<std::ptrdiff_t>(handed));
    }

    const audio::voice_record* audio::resolve(audio_voice_id id) const noexcept
    {
        if (!id.valid() || id.index >= m_voices.size())
        {
            return nullptr;
        }
        const voice_record& record = m_voices[id.index];
        if (!record.active || record.generation != id.generation)
        {
            return nullptr;
        }
        if (record.slot != k_no_voice &&
            m_finished[record.slot].load(std::memory_order_acquire) == m_slots[record.slot].generation)
        {
            return nullptr;
        }
        return &record;
    }

    audio::voice_record* audio::resolve(audio_voice_id id) noexcept
    {
        return const_cast<voice_record*>(std::as_const(*this).resolve(id));
    }

    std::size_t audio::find_free_slot() const noexcept
    {
        for (std::size_t i = 0; i < m_slots.size(); ++i)
        {
            if (!m_slots[i].taken())
            {
                return i;
            }
        }
        return m_slots.size();
    }

    void audio::free_slot(std::size_t index, bool mixer_released) noexcept
    {
        voice_slot& slot = m_slots[index];
        slot.owner = k_no_voice;
        slot.draining = false;
        if (mixer_released)
        {
            slot.clip.reset();
            slot.stream.reset();
            slot.graph.reset();
        }
        else
        {
            m_retired_clips.push_back(
                {m_commands_posted, std::move(slot.clip), std::move(slot.stream), std::move(slot.graph)});
            slot.clip = nullptr;
            slot.stream = nullptr;
            slot.graph = nullptr;
        }
        if (++slot.generation == 0)
        {
            // Skip the invalid handle value on wrap, exactly like core::pool.
            slot.generation = 1;
        }
    }

    void audio::free_voice(std::size_t index) noexcept
    {
        voice_record& record = m_voices[index];
        const std::uint32_t generation = record.generation + 1;
        record = voice_record{};
        // Skip the invalid handle value on wrap.
        record.generation = generation == 0 ? 1 : generation;
    }

    void audio::post_voice(const voice_record& record, command change)
    {
        if (record.slot == k_no_voice)
        {
            return;
        }
        change.index = record.slot;
        change.generation = m_slots[record.slot].generation;
        post(change);
    }

    void audio::reap_finished_voices() noexcept
    {
        for (std::size_t index = 0; index < m_slots.size(); ++index)
        {
            // The mix drops its pointer to the clip before it reports the
            // voice finished (a release store), so the clip can go at once.
            voice_slot& slot = m_slots[index];
            if (slot.taken() && m_finished[index].load(std::memory_order_acquire) == slot.generation)
            {
                if (slot.owner != k_no_voice)
                {
                    free_voice(slot.owner);
                }
                free_slot(index, true);
            }
        }
    }

    void audio::release_retired_clips()
    {
        const std::uint64_t applied = m_commands_applied.load(std::memory_order_acquire);
        std::erase_if(m_retired_clips, [applied](const retired_voice& retired) { return retired.after <= applied; });
        std::erase_if(m_retired_effects, [applied](const retired_effect& retired) { return retired.after <= applied; });
    }

    std::size_t audio::real_voice_count() const noexcept
    {
        return static_cast<std::size_t>(std::count_if(
            m_slots.begin(), m_slots.end(), [](const voice_slot& slot) { return slot.owner != k_no_voice; }));
    }

    float audio::distance_of(const voice_record& record) const noexcept
    {
        const listener_record* listener = active_listener();
        if (!record.spatial || listener == nullptr)
        {
            return 0.0f;
        }
        return core::math::length(record.position - listener->position);
    }

    float audio::audibility_of(const voice_record& record) const noexcept
    {
        if (record.paused)
        {
            return 0.0f;
        }
        float gain = record.gain;
        if (record.spatial)
        {
            if (active_listener() == nullptr)
            {
                return 0.0f;
            }
            gain *= attenuation_gain(record.attenuation, distance_of(record)) * record.occlusion_gain;
            gain *=
                cone_filtering(record.shape.cone, record.direction, active_listener()->position - record.position).gain;
        }
        // The buses it passes through on the way to the device.
        for (audio_bus_id bus = record.bus; bus < m_buses.size(); bus = m_buses[bus].parent)
        {
            gain *= m_buses[bus].muted ? 0.0f : m_buses[bus].volume;
        }
        return std::max(gain, 0.0f);
    }

    float audio::importance_of(const voice_record& record) noexcept
    {
        return record.audibility * (static_cast<float>(record.priority) + 1.0f) / 256.0f;
    }

    bool audio::make_real(std::size_t index, bool fade_in)
    {
        const std::size_t slot_index = find_free_slot();
        if (slot_index == m_slots.size())
        {
            return false;
        }
        voice_record& record = m_voices[index];
        voice_slot& slot = m_slots[slot_index];
        record.slot = static_cast<std::uint32_t>(slot_index);
        record.stream = nullptr;
        if (record.clip != nullptr && record.clip->stream.has_value())
        {
            // A ring of two seconds at the file's rate, starting at the
            // voice's place, its first chunk read now so the voice starts
            // with it.
            const audio_clip::stream_source& source = *record.clip->stream;
            record.stream = source.ogg.has_value() ? std::make_shared<audio_stream>(source.path,
                                                                                    *source.ogg,
                                                                                    source.file_bytes,
                                                                                    record.loop,
                                                                                    source.ogg->sample_rate * 2,
                                                                                    record.clip->channels)
                                                   : std::make_shared<audio_stream>(source.path,
                                                                                    source.layout,
                                                                                    record.loop,
                                                                                    source.layout.sample_rate * 2,
                                                                                    record.clip->channels);
            record.stream->start_at(static_cast<std::uint64_t>(record.cursor));
            record.stream->prime();
            record.stream->pump(m_io);
        }
        slot.owner = static_cast<std::uint32_t>(index);
        slot.clip = record.clip;
        slot.stream = record.stream;
        slot.graph = record.graph;

        command change;
        change.kind = command_kind::play;
        change.clip = record.clip.get();
        change.stream = record.stream.get();
        change.graph = record.graph.get();
        change.cursor = record.stream != nullptr ? std::floor(record.cursor) : record.cursor;
        change.fade_in = fade_in;
        change.start_frame = record.start_frame;
        change.stop_frame = record.stop_frame;
        change.gain = record.gain;
        change.pitch = record.pitch;
        change.unscaled = record.unscaled;
        change.pan = record.pan;
        change.lfe_send = record.lfe_send;
        change.loop = record.loop;
        change.spatial = record.spatial;
        change.paused = record.paused;
        change.position = record.position;
        change.velocity = record.velocity;
        change.direction = record.direction;
        change.shape = record.shape;
        change.attenuation = record.attenuation;
        change.occlusion_gain = record.occlusion_gain;
        change.occlusion_cutoff = record.occlusion_cutoff;
        change.bus = record.bus;
        post_voice(record, change);
        // A graph voice takes up its parameters where they were set.
        for (std::size_t parameter = 0; parameter < record.graph_parameters.size(); ++parameter)
        {
            command value;
            value.kind = command_kind::set_graph_parameter;
            value.graph_index = static_cast<std::uint32_t>(parameter);
            value.graph_value = record.graph_parameters[parameter];
            post_voice(record, value);
        }
        return true;
    }

    void audio::make_virtual(std::size_t index)
    {
        voice_record& record = m_voices[index];
        const std::uint32_t slot_index = record.slot;
        if (slot_index == k_no_voice)
        {
            return;
        }
        voice_slot& slot = m_slots[slot_index];
        // Its place as of the mix's last block; the one it started at when
        // the mix has not rendered it yet.
        if (m_cursor_generations[slot_index].load(std::memory_order_acquire) == slot.generation)
        {
            record.cursor = m_cursors[slot_index].load(std::memory_order_relaxed);
        }
        const double frames = record.clip != nullptr ? static_cast<double>(record.clip->frame_count) : 0.0;
        if (record.loop && frames > 0.0)
        {
            record.cursor = std::fmod(record.cursor, frames);
        }
        command change;
        change.kind = command_kind::fade_out;
        post_voice(record, change);
        // The slot keeps the clip and the stream the mix reads until the fade
        // ends; the voice lets its stream go.
        slot.owner = k_no_voice;
        slot.draining = true;
        record.slot = k_no_voice;
        record.stream = nullptr;
    }

    void audio::steal(std::size_t index)
    {
        make_virtual(index);
        free_voice(index);
    }

    template<typename Member>
    bool audio::hold_limit(std::size_t limit, audio_limit_rule rule, const voice_record& incoming, Member member)
    {
        limit = std::max<std::size_t>(limit, 1);
        for (;;)
        {
            std::size_t count = 0;
            std::size_t victim = m_voices.size();
            for (std::size_t index = 0; index < m_voices.size(); ++index)
            {
                const voice_record& record = m_voices[index];
                if (!record.active || resolve({static_cast<std::uint32_t>(index), record.generation}) == nullptr ||
                    !member(record))
                {
                    continue;
                }
                ++count;
                if (victim == m_voices.size())
                {
                    victim = index;
                    continue;
                }
                const voice_record& chosen = m_voices[victim];
                bool better = false;
                switch (rule)
                {
                case audio_limit_rule::steal_oldest:
                case audio_limit_rule::refuse:
                    better = record.serial < chosen.serial;
                    break;
                case audio_limit_rule::steal_quietest:
                    better = audibility_of(record) < audibility_of(chosen);
                    break;
                case audio_limit_rule::steal_farthest:
                    better = distance_of(record) > distance_of(chosen);
                    break;
                case audio_limit_rule::steal_lowest_priority:
                    better = record.priority < chosen.priority ||
                             (record.priority == chosen.priority && record.serial < chosen.serial);
                    break;
                }
                if (better)
                {
                    victim = index;
                }
            }
            if (count < limit)
            {
                return true;
            }
            const voice_record& chosen = m_voices[victim];
            // A new voice that would itself be the one chosen is refused.
            const bool refused =
                rule == audio_limit_rule::refuse ||
                (rule == audio_limit_rule::steal_quietest && audibility_of(incoming) < audibility_of(chosen)) ||
                (rule == audio_limit_rule::steal_farthest && distance_of(incoming) > distance_of(chosen)) ||
                (rule == audio_limit_rule::steal_lowest_priority && incoming.priority < chosen.priority);
            if (refused)
            {
                return false;
            }
            steal(victim);
        }
    }

    audio_voice_id audio::play(const audio_play_params& params)
    {
        const bool graph = params.graph != nullptr;
        if (!graph && (params.clip == nullptr || params.clip->frame_count == 0))
        {
            return {};
        }

        reap_finished_voices();

        voice_record incoming;
        incoming.clip = graph ? nullptr : params.clip;
        incoming.graph = params.graph;
        if (graph)
        {
            for (std::size_t parameter = 0; parameter < params.graph->program().parameters.size(); ++parameter)
            {
                incoming.graph_parameters.push_back(params.graph->parameter(parameter));
            }
        }
        incoming.gain = params.gain;
        incoming.pitch = sanitized_pitch(params.pitch);
        incoming.unscaled = params.unscaled;
        incoming.pan = params.pan;
        incoming.lfe_send = std::isfinite(params.lfe_send) ? std::clamp(params.lfe_send, 0.0f, 1.0f) : 0.0f;
        incoming.loop = params.loop;
        incoming.spatial = params.spatial;
        incoming.position = params.position;
        incoming.velocity = finite_or_zero(params.velocity);
        incoming.direction = finite_or_zero(params.direction);
        incoming.shape = sanitized_shape(params.shape);
        audio_attenuation attenuation;
        attenuation.curve = params.curve;
        attenuation.min_distance = params.min_distance;
        attenuation.max_distance = params.max_distance;
        attenuation.rolloff = params.rolloff;
        attenuation.point_count =
            static_cast<std::uint32_t>(std::min(params.curve_points.size(), k_max_audio_curve_points));
        std::copy_n(params.curve_points.begin(), attenuation.point_count, attenuation.points.begin());
        incoming.attenuation = sanitize(attenuation);
        incoming.bus = valid_bus(params.bus) ? params.bus : audio_buses::master;
        incoming.priority = params.priority;
        incoming.concurrency = concurrency(params.concurrency) != nullptr ? params.concurrency : 0;
        incoming.audibility = audibility_of(incoming);

        // Where it starts, in source frames; a graph renders from its start.
        double cursor = 0.0;
        if (!graph)
        {
            const double frames = static_cast<double>(params.clip->frame_count);
            cursor = std::isfinite(params.start_offset) && params.start_offset > 0.0
                         ? params.start_offset * static_cast<double>(params.clip->sample_rate)
                         : 0.0;
            if (params.loop)
            {
                cursor = std::fmod(cursor, frames);
            }
            else if (cursor >= frames)
            {
                return {};
            }
        }
        incoming.cursor = cursor;
        incoming.start_frame = params.start_frame;
        incoming.stop_frame = params.stop_frame;

        const audio_clip* clip = params.clip.get();
        if (params.clip_limit > 0 &&
            !hold_limit(params.clip_limit,
                        params.clip_limit_rule,
                        incoming,
                        [clip](const voice_record& record) { return record.clip.get() == clip; }))
        {
            return {};
        }
        if (const audio_concurrency* group = concurrency(incoming.concurrency))
        {
            const audio_concurrency_id id = incoming.concurrency;
            if (!hold_limit(group->max_voices,
                            group->rule,
                            incoming,
                            [id](const voice_record& record) { return record.concurrency == id; }))
            {
                return {};
            }
        }

        auto free_record =
            std::find_if(m_voices.begin(), m_voices.end(), [](const voice_record& record) { return !record.active; });
        if (free_record == m_voices.end())
        {
            // Every voice is taken: the least important of no higher priority makes way.
            std::size_t victim = m_voices.size();
            for (std::size_t index = 0; index < m_voices.size(); ++index)
            {
                voice_record& record = m_voices[index];
                record.audibility = audibility_of(record);
                if (record.priority <= incoming.priority &&
                    (victim == m_voices.size() || importance_of(record) < importance_of(m_voices[victim])))
                {
                    victim = index;
                }
            }
            if (victim == m_voices.size())
            {
                if (!m_voice_cap_warned)
                {
                    LOG_WRN("core::audio: every one of the %zu voices plays something more important; dropping a "
                            "playback request",
                            k_max_logical_voices);
                    m_voice_cap_warned = true;
                }
                return {};
            }
            steal(victim);
            free_record = m_voices.begin() + static_cast<std::ptrdiff_t>(victim);
        }

        const auto index = static_cast<std::size_t>(free_record - m_voices.begin());
        incoming.generation = free_record->generation;
        incoming.active = true;
        incoming.serial = ++m_next_serial;
        *free_record = std::move(incoming);
        voice_record& record = *free_record;

        // Real at once within the budget, or in place of a real voice that
        // matters less; virtual otherwise, until it matters enough.
        if (real_voice_count() >= m_max_real)
        {
            std::size_t weakest = m_voices.size();
            for (std::size_t other = 0; other < m_voices.size(); ++other)
            {
                if (m_voices[other].active && m_voices[other].slot != k_no_voice &&
                    (weakest == m_voices.size() || importance_of(m_voices[other]) < importance_of(m_voices[weakest])))
                {
                    weakest = other;
                }
            }
            if (weakest != m_voices.size() && importance_of(record) > importance_of(m_voices[weakest]))
            {
                make_virtual(weakest);
            }
        }
        if (real_voice_count() < m_max_real)
        {
            make_real(index, false);
        }
        return audio_voice_id{static_cast<std::uint32_t>(index), record.generation};
    }

    void audio::play_one_shot(const std::shared_ptr<audio_clip>& clip, float gain, float pan)
    {
        audio_play_params params;
        params.clip = clip;
        params.gain = gain;
        params.pan = pan;
        play(params);
    }

    void audio::stop(audio_voice_id id)
    {
        const voice_record* record = resolve(id);
        if (record == nullptr)
        {
            return;
        }
        if (record->slot != k_no_voice)
        {
            command change;
            change.kind = command_kind::stop;
            post_voice(*record, change);
            // The mix may be playing the voice until it applies the stop, so
            // the clip is retired rather than dropped.
            free_slot(record->slot, false);
        }
        free_voice(id.index);
    }

    void audio::set_paused(audio_voice_id id, bool paused)
    {
        if (voice_record* record = resolve(id))
        {
            record->paused = paused;
            command change;
            change.kind = command_kind::set_paused;
            change.paused = paused;
            post_voice(*record, change);
        }
    }

    bool audio::is_playing(audio_voice_id id) const
    {
        return resolve(id) != nullptr;
    }

    bool audio::is_virtual(audio_voice_id id) const
    {
        const voice_record* record = resolve(id);
        return record != nullptr && record->slot == k_no_voice;
    }

    double audio::playback_position(audio_voice_id id) const
    {
        const voice_record* record = resolve(id);
        if (record == nullptr || record->clip == nullptr || record->clip->sample_rate == 0)
        {
            return 0.0;
        }
        // A real voice's place as of the mix's last block, once the mix has
        // rendered it; a virtual one's, or one not rendered yet, as the main
        // thread holds it.
        double cursor = record->cursor;
        if (record->slot != k_no_voice &&
            m_cursor_generations[record->slot].load(std::memory_order_acquire) == m_slots[record->slot].generation)
        {
            cursor = m_cursors[record->slot].load(std::memory_order_relaxed);
        }
        const auto frames = static_cast<double>(record->clip->frame_count);
        if (record->loop && frames > 0.0)
        {
            cursor = std::fmod(cursor, frames);
        }
        return std::max(cursor, 0.0) / static_cast<double>(record->clip->sample_rate);
    }

    void audio::set_priority(audio_voice_id id, std::uint8_t priority)
    {
        if (voice_record* record = resolve(id))
        {
            record->priority = priority;
        }
    }

    audio_voice_counts audio::voice_counts() const noexcept
    {
        audio_voice_counts counts;
        for (std::size_t index = 0; index < m_voices.size(); ++index)
        {
            const voice_record& record = m_voices[index];
            if (resolve({static_cast<std::uint32_t>(index), record.generation}) == nullptr)
            {
                continue;
            }
            if (record.slot != k_no_voice)
            {
                ++counts.real;
            }
            else
            {
                ++counts.virtualized;
            }
        }
        return counts;
    }

    std::uint64_t audio::mix_frame() const noexcept
    {
        return m_mix_frame.load(std::memory_order_acquire);
    }

    void audio::set_stop_frame(audio_voice_id id, std::uint64_t frame)
    {
        if (voice_record* record = resolve(id))
        {
            record->stop_frame = frame;
            command change;
            change.kind = command_kind::set_stop_frame;
            change.stop_frame = frame;
            post_voice(*record, change);
        }
    }

    void audio::set_max_voices(std::size_t count) noexcept
    {
        m_max_real = std::clamp<std::size_t>(count, 1, k_max_voices);
    }

    audio_concurrency_id audio::define_concurrency(std::string_view name, const audio_concurrency& rule)
    {
        if (name.empty())
        {
            LOG_WRN("core::audio: a concurrency group needs a name");
            return 0;
        }
        audio_concurrency sane = rule;
        sane.max_voices = std::max<std::uint32_t>(sane.max_voices, 1);
        if (const audio_concurrency_id id = find_concurrency(name); id != 0)
        {
            m_concurrency[id - 1].rule = sane;
            return id;
        }
        m_concurrency.push_back({std::string{name}, sane});
        return static_cast<audio_concurrency_id>(m_concurrency.size());
    }

    audio_concurrency_id audio::find_concurrency(std::string_view name) const noexcept
    {
        for (std::size_t index = 0; index < m_concurrency.size(); ++index)
        {
            if (m_concurrency[index].name == name)
            {
                return static_cast<audio_concurrency_id>(index + 1);
            }
        }
        return 0;
    }

    const audio_concurrency* audio::concurrency(audio_concurrency_id id) const noexcept
    {
        return id != 0 && id <= m_concurrency.size() ? &m_concurrency[id - 1].rule : nullptr;
    }

    void audio::advance_virtual_voices(double delta_seconds) noexcept
    {
        const double seconds = std::clamp(delta_seconds, 0.0, 1.0);
        const std::uint64_t now = mix_frame();
        for (std::size_t index = 0; index < m_voices.size(); ++index)
        {
            voice_record& record = m_voices[index];
            if (!record.active || record.slot != k_no_voice)
            {
                continue;
            }
            // Past its stop frame it ends; before its start frame it holds its place.
            if (record.stop_frame != 0 && now >= record.stop_frame)
            {
                free_voice(index);
                continue;
            }
            // A graph has no place to keep: it renders on from where it is once real again.
            if (record.paused || record.start_frame > now || record.graph != nullptr)
            {
                continue;
            }
            const double frames = static_cast<double>(record.clip->frame_count);
            const float scale = m_suspended ? 0.0f : (record.unscaled ? 1.0f : m_time_scale);
            record.cursor += seconds * static_cast<double>(record.pitch) * static_cast<double>(scale) *
                             static_cast<double>(record.clip->sample_rate);
            if (record.cursor >= frames)
            {
                if (record.loop)
                {
                    record.cursor = std::fmod(record.cursor, frames);
                }
                else
                {
                    free_voice(index);
                }
            }
        }
    }

    void audio::balance_voices()
    {
        std::vector<std::uint32_t> order;
        order.reserve(m_voices.size());
        for (std::size_t index = 0; index < m_voices.size(); ++index)
        {
            voice_record& record = m_voices[index];
            if (record.active)
            {
                record.audibility = audibility_of(record);
                order.push_back(static_cast<std::uint32_t>(index));
            }
        }
        // Most important first; a real voice is held a little above its
        // importance, so two of about the same do not trade places frame by
        // frame, and among equals the real ones and then the older ones come
        // first.
        constexpr float k_hold = 1.05f;
        const auto key = [this](std::uint32_t index)
        {
            const voice_record& record = m_voices[index];
            return importance_of(record) * (record.slot != k_no_voice ? k_hold : 1.0f);
        };
        std::sort(order.begin(),
                  order.end(),
                  [this, &key](std::uint32_t a, std::uint32_t b)
                  {
                      const float key_a = key(a);
                      const float key_b = key(b);
                      if (key_a != key_b)
                      {
                          return key_a > key_b;
                      }
                      const voice_record& first = m_voices[a];
                      const voice_record& second = m_voices[b];
                      if (first.priority != second.priority)
                      {
                          return first.priority > second.priority;
                      }
                      const bool real_a = first.slot != k_no_voice;
                      const bool real_b = second.slot != k_no_voice;
                      if (real_a != real_b)
                      {
                          return real_a;
                      }
                      return first.serial < second.serial;
                  });
        const std::size_t wanted = std::min(order.size(), m_max_real);
        for (std::size_t rank = wanted; rank < order.size(); ++rank)
        {
            make_virtual(order[rank]);
        }
        for (std::size_t rank = 0; rank < wanted; ++rank)
        {
            if (m_voices[order[rank]].slot == k_no_voice && !make_real(order[rank], true))
            {
                // No slot free until the fades out end; the next update tries again.
                break;
            }
        }
    }

    void audio::set_gain(audio_voice_id id, float gain)
    {
        if (voice_record* record = resolve(id))
        {
            record->gain = gain;
            command change;
            change.kind = command_kind::set_gain;
            change.gain = gain;
            post_voice(*record, change);
        }
    }

    void audio::set_pitch(audio_voice_id id, float pitch)
    {
        if (voice_record* record = resolve(id))
        {
            record->pitch = sanitized_pitch(pitch);
            command change;
            change.kind = command_kind::set_pitch;
            change.pitch = record->pitch;
            post_voice(*record, change);
        }
    }

    void audio::set_pan(audio_voice_id id, float pan)
    {
        if (voice_record* record = resolve(id))
        {
            record->pan = pan;
            command change;
            change.kind = command_kind::set_pan;
            change.pan = pan;
            post_voice(*record, change);
        }
    }

    void audio::set_lfe_send(audio_voice_id id, float send)
    {
        if (voice_record* record = resolve(id))
        {
            record->lfe_send = std::isfinite(send) ? std::clamp(send, 0.0f, 1.0f) : 0.0f;
            command change;
            change.kind = command_kind::set_lfe_send;
            change.lfe_send = record->lfe_send;
            post_voice(*record, change);
        }
    }

    void audio::set_position(audio_voice_id id, const core::math::vec3& position)
    {
        if (voice_record* record = resolve(id))
        {
            record->position = position;
            command change;
            change.kind = command_kind::set_position;
            change.position = position;
            post_voice(*record, change);
        }
    }

    void audio::set_motion(audio_voice_id id, const core::math::vec3& velocity, const core::math::vec3& direction)
    {
        if (voice_record* record = resolve(id))
        {
            record->velocity = finite_or_zero(velocity);
            record->direction = finite_or_zero(direction);
            command change;
            change.kind = command_kind::set_motion;
            change.velocity = record->velocity;
            change.direction = record->direction;
            post_voice(*record, change);
        }
    }

    void audio::set_shape(audio_voice_id id, const audio_spatial_shape& shape)
    {
        if (voice_record* record = resolve(id))
        {
            record->shape = sanitized_shape(shape);
            command change;
            change.kind = command_kind::set_shape;
            change.shape = record->shape;
            post_voice(*record, change);
        }
    }

    float audio::doppler_rate(audio_voice_id id) const
    {
        const voice_record* record = resolve(id);
        const listener_record* listener = active_listener();
        if (record == nullptr || !record->spatial || listener == nullptr)
        {
            return 1.0f;
        }
        return doppler_ratio(record->position,
                             record->velocity,
                             listener->position,
                             listener->velocity,
                             record->shape.doppler,
                             m_doppler);
    }

    void audio::set_doppler(const audio_doppler& doppler)
    {
        audio_doppler sane;
        sane.speed_of_sound =
            std::isfinite(doppler.speed_of_sound) && doppler.speed_of_sound > 1.0f ? doppler.speed_of_sound : 343.0f;
        sane.scale = std::isfinite(doppler.scale) ? std::max(doppler.scale, 0.0f) : 0.0f;
        m_doppler = sane;
        command change;
        change.kind = command_kind::set_doppler;
        change.doppler = sane;
        post(change);
    }

    void audio::set_graph_parameter(audio_voice_id id, std::size_t index, float value)
    {
        voice_record* record = resolve(id);
        if (record == nullptr || index >= record->graph_parameters.size() || !std::isfinite(value))
        {
            return;
        }
        record->graph_parameters[index] = value;
        command change;
        change.kind = command_kind::set_graph_parameter;
        change.graph_index = static_cast<std::uint32_t>(index);
        change.graph_value = value;
        post_voice(*record, change);
    }

    void audio::fire_graph_trigger(audio_voice_id id, std::size_t index)
    {
        voice_record* record = resolve(id);
        if (record == nullptr || record->graph == nullptr || index >= record->graph->program().triggers.size())
        {
            return;
        }
        command change;
        change.kind = command_kind::fire_graph_trigger;
        change.graph_index = static_cast<std::uint32_t>(index);
        post_voice(*record, change);
    }

    void audio::set_attenuation(audio_voice_id id, float min_distance, float max_distance, float rolloff)
    {
        audio_attenuation attenuation;
        attenuation.min_distance = min_distance;
        attenuation.max_distance = max_distance;
        attenuation.rolloff = rolloff;
        set_attenuation(id, attenuation);
    }

    void audio::set_occlusion(audio_voice_id id, float gain, float cutoff_hz)
    {
        if (voice_record* record = resolve(id))
        {
            record->occlusion_gain = std::isfinite(gain) ? std::clamp(gain, 0.0f, 1.0f) : 1.0f;
            record->occlusion_cutoff =
                std::isfinite(cutoff_hz) ? std::clamp(cutoff_hz, 10.0f, k_open_cutoff) : k_open_cutoff;
            command change;
            change.kind = command_kind::set_occlusion;
            change.occlusion_gain = record->occlusion_gain;
            change.occlusion_cutoff = record->occlusion_cutoff;
            post_voice(*record, change);
        }
    }

    void audio::set_attenuation(audio_voice_id id, const audio_attenuation& attenuation)
    {
        if (voice_record* record = resolve(id))
        {
            record->attenuation = sanitize(attenuation);
            command change;
            change.kind = command_kind::set_attenuation;
            change.attenuation = record->attenuation;
            post_voice(*record, change);
        }
    }

    // --- Buses ---------------------------------------------------------------

    void audio::reset_mixer_buses() noexcept
    {
        for (std::size_t index = 0; index < k_max_buses; ++index)
        {
            bus_mix& bus = m_mixer.buses[index];
            bus.active = index < m_buses.size();
            if (bus.active)
            {
                bus.parent = m_buses[index].parent;
                bus.volume = m_buses[index].volume;
                bus.muted = m_buses[index].muted;
                bus.gain = bus.muted ? 0.0f : bus.volume;
            }
            bus.effects = {};
            if (bus.active)
            {
                // A restarted mix starts every effect from silence.
                const std::vector<effect_record>& effects = m_buses[index].effects;
                for (std::size_t slot = 0; slot < effects.size(); ++slot)
                {
                    effects[slot].effect->reset();
                    bus.effects[slot] = effects[slot].effect.get();
                }
            }
            bus.level = 0.0f;
            bus.duck_gain = 1.0f;
            m_bus_levels[index].store(0.0f, std::memory_order_relaxed);
            m_bus_duck_gains[index].store(1.0f, std::memory_order_relaxed);
        }
        for (std::size_t index = 0; index < k_max_ducks; ++index)
        {
            m_mixer.ducks[index] = duck_mix{};
        }
        m_ducks.fill(false);
    }

    bool audio::valid_bus(audio_bus_id bus) const noexcept
    {
        return bus < m_buses.size();
    }

    audio_bus_id audio::add_bus(std::string_view name, audio_bus_id parent)
    {
        if (name.empty() || find_bus(name) != audio_buses::none || !valid_bus(parent) || m_buses.size() >= k_max_buses)
        {
            LOG_WRN("core::audio: cannot add the bus '%.*s' (an empty or taken name, an unknown parent or no bus left)",
                    static_cast<int>(name.size()),
                    name.data());
            return audio_buses::none;
        }
        const auto id = static_cast<audio_bus_id>(m_buses.size());
        m_buses.push_back(bus_record{std::string{name}, parent});
        command change;
        change.kind = command_kind::add_bus;
        change.bus = id;
        change.parent = parent;
        post(change);
        return id;
    }

    audio_bus_id audio::find_bus(std::string_view name) const noexcept
    {
        for (std::size_t index = 0; index < m_buses.size(); ++index)
        {
            if (m_buses[index].name == name)
            {
                return static_cast<audio_bus_id>(index);
            }
        }
        return audio_buses::none;
    }

    std::size_t audio::bus_count() const noexcept
    {
        return m_buses.size();
    }

    std::string_view audio::bus_name(audio_bus_id bus) const noexcept
    {
        return valid_bus(bus) ? std::string_view{m_buses[bus].name} : std::string_view{};
    }

    audio_bus_id audio::bus_parent(audio_bus_id bus) const noexcept
    {
        return valid_bus(bus) ? m_buses[bus].parent : audio_buses::none;
    }

    void audio::post_bus_volume(audio_bus_id bus)
    {
        command change;
        change.kind = command_kind::set_bus_volume;
        change.bus = bus;
        change.volume = m_buses[bus].volume;
        post(change);
    }

    void audio::post_bus_muted(audio_bus_id bus)
    {
        command change;
        change.kind = command_kind::set_bus_muted;
        change.bus = bus;
        change.muted = m_buses[bus].muted;
        post(change);
    }

    void audio::set_bus_volume(audio_bus_id bus, float volume)
    {
        if (!valid_bus(bus))
        {
            return;
        }
        m_buses[bus].blending = false;
        m_buses[bus].volume = std::max(volume, 0.0f);
        post_bus_volume(bus);
    }

    float audio::bus_volume(audio_bus_id bus) const noexcept
    {
        return valid_bus(bus) ? m_buses[bus].volume : 0.0f;
    }

    void audio::set_bus_muted(audio_bus_id bus, bool muted)
    {
        if (!valid_bus(bus))
        {
            return;
        }
        m_buses[bus].blending = false;
        m_buses[bus].muted = muted;
        post_bus_muted(bus);
    }

    bool audio::bus_muted(audio_bus_id bus) const noexcept
    {
        return valid_bus(bus) && m_buses[bus].muted;
    }

    float audio::bus_level(audio_bus_id bus) const noexcept
    {
        return bus < k_max_buses ? m_bus_levels[bus].load(std::memory_order_relaxed) : 0.0f;
    }

    audio_duck_id audio::add_duck(const audio_duck_params& params)
    {
        const auto slot = static_cast<std::size_t>(std::find(m_ducks.begin(), m_ducks.end(), false) - m_ducks.begin());
        if (!valid_bus(params.target) || !valid_bus(params.trigger) || params.target == params.trigger ||
            slot >= k_max_ducks)
        {
            LOG_WRN("core::audio: cannot add a ducking rule (an unknown or the same bus, or no rule left)");
            return 0;
        }
        m_ducks[slot] = true;
        command change;
        change.kind = command_kind::set_duck;
        change.index = static_cast<std::uint32_t>(slot);
        change.duck = params;
        change.duck.amount_db = std::min(params.amount_db, 0.0f);
        change.duck.attack = std::max(params.attack, 0.0f);
        change.duck.release = std::max(params.release, 0.0f);
        change.duck_active = true;
        post(change);
        return static_cast<audio_duck_id>(slot + 1);
    }

    void audio::remove_duck(audio_duck_id id)
    {
        if (id == 0 || id > k_max_ducks || !m_ducks[id - 1])
        {
            return;
        }
        m_ducks[id - 1] = false;
        command change;
        change.kind = command_kind::set_duck;
        change.index = id - 1;
        change.duck_active = false;
        post(change);
    }

    float audio::bus_duck_gain(audio_bus_id bus) const noexcept
    {
        return bus < k_max_buses ? m_bus_duck_gains[bus].load(std::memory_order_relaxed) : 1.0f;
    }

    // --- Effects -------------------------------------------------------------

    namespace
    {
        // The record of effect @p id among @p buses' (a const or mutable
        // list of bus records), or null.
        template<typename Buses>
        auto* find_effect_in(Buses& buses, audio_effect_id id) noexcept
        {
            decltype(&buses.front().effects.front()) found = nullptr;
            for (auto& bus : buses)
            {
                for (auto& effect : bus.effects)
                {
                    if (effect.id == id)
                    {
                        found = &effect;
                    }
                }
            }
            return found;
        }
    } // namespace

    void audio::post_bus_effects(audio_bus_id bus)
    {
        command change;
        change.kind = command_kind::set_bus_effects;
        change.bus = bus;
        const std::vector<effect_record>& effects = m_buses[bus].effects;
        for (std::size_t slot = 0; slot < effects.size(); ++slot)
        {
            change.effects[slot] = effects[slot].effect.get();
        }
        post(change);
    }

    audio::effect_record* audio::find_effect(audio_effect_id id) noexcept
    {
        return find_effect_in(m_buses, id);
    }

    const audio::effect_record* audio::find_effect(audio_effect_id id) const noexcept
    {
        return find_effect_in(m_buses, id);
    }

    audio_effect_id audio::add_effect(audio_bus_id bus, const audio_effect_params& params)
    {
        if (!valid_bus(bus) || m_buses[bus].effects.size() >= k_max_bus_effects)
        {
            LOG_WRN("core::audio: cannot add a %.*s effect (an unknown bus, or its chain is full)",
                    static_cast<int>(to_string(params.type).size()),
                    to_string(params.type).data());
            return 0;
        }
        effect_record record;
        record.id = m_next_effect_id++;
        record.effect = make_effect(params);
        record.params = record.effect->params();
        if (params.type == audio_effect_type::convolution)
        {
            record.params.response = params.response;
            record.params.second_response = params.second_response;
        }
        const audio_effect_id id = record.id;
        m_buses[bus].effects.push_back(std::move(record));
        post_bus_effects(bus);
        return id;
    }

    void audio::remove_effect(audio_effect_id id)
    {
        for (std::size_t bus = 0; bus < m_buses.size(); ++bus)
        {
            std::vector<effect_record>& effects = m_buses[bus].effects;
            const auto found = std::find_if(
                effects.begin(), effects.end(), [id](const effect_record& effect) { return effect.id == id; });
            if (found == effects.end())
            {
                continue;
            }
            std::unique_ptr<audio_effect> effect = std::move(found->effect);
            std::shared_ptr<const audio_impulse_response> response = std::move(found->params.response);
            std::shared_ptr<const audio_impulse_response> second_response = std::move(found->params.second_response);
            effects.erase(found);
            post_bus_effects(static_cast<audio_bus_id>(bus));
            // The mix may run the effect, and play its responses, until it has
            // applied the chain without it.
            m_retired_effects.push_back(
                {m_commands_posted, std::move(effect), std::move(response), std::move(second_response)});
            return;
        }
    }

    bool audio::set_effect_params(audio_effect_id id, const audio_effect_params& params)
    {
        effect_record* record = find_effect(id);
        if (record == nullptr)
        {
            return false;
        }
        const audio_effect_type type = record->params.type;
        audio_effect_params previous = std::move(record->params);
        record->params = sanitize(params, k_mixer_sample_rate);
        record->params.type = type;
        if (type != audio_effect_type::convolution)
        {
            record->params.response = nullptr;
            record->params.second_response = nullptr;
        }
        command change;
        change.kind = command_kind::set_effect_params;
        change.effect = record->effect.get();
        change.effect_params = record->params;
        // The mix plays the responses from the record's references, never
        // its own, so no reference count moves on its thread.
        change.effect_params.response = nullptr;
        change.effect_params.second_response = nullptr;
        change.responses = {record->params.response.get(), record->params.second_response.get()};
        post(change);
        if (previous.response != record->params.response || previous.second_response != record->params.second_response)
        {
            // The mix may play a replaced response until it has applied the change.
            m_retired_effects.push_back(
                {m_commands_posted, nullptr, std::move(previous.response), std::move(previous.second_response)});
        }
        return true;
    }

    const audio_effect_params* audio::effect_params(audio_effect_id id) const noexcept
    {
        const effect_record* record = find_effect(id);
        return record != nullptr ? &record->params : nullptr;
    }

    audio_bus_id audio::effect_bus(audio_effect_id id) const noexcept
    {
        for (std::size_t bus = 0; bus < m_buses.size(); ++bus)
        {
            for (const effect_record& effect : m_buses[bus].effects)
            {
                if (effect.id == id)
                {
                    return static_cast<audio_bus_id>(bus);
                }
            }
        }
        return audio_buses::none;
    }

    std::vector<audio_effect_id> audio::bus_effects(audio_bus_id bus) const
    {
        std::vector<audio_effect_id> ids;
        if (valid_bus(bus))
        {
            for (const effect_record& effect : m_buses[bus].effects)
            {
                ids.push_back(effect.id);
            }
        }
        return ids;
    }

    audio_snapshot audio::capture_snapshot() const
    {
        audio_snapshot snapshot;
        for (std::size_t index = 0; index < m_buses.size(); ++index)
        {
            snapshot.buses.push_back({static_cast<audio_bus_id>(index), m_buses[index].volume, m_buses[index].muted});
        }
        return snapshot;
    }

    void audio::apply_snapshot(const audio_snapshot& snapshot, double blend_seconds)
    {
        m_blend_seconds = std::max(blend_seconds, 0.0);
        m_blend_elapsed = 0.0;
        for (const audio_snapshot::bus_state& state : snapshot.buses)
        {
            if (!valid_bus(state.bus))
            {
                continue;
            }
            bus_record& bus = m_buses[state.bus];
            bus.blending = true;
            bus.blend_from = bus.volume;
            bus.blend_to = std::max(state.volume, 0.0f);
            bus.blend_mute = state.muted;
            // Unmuted as the blend starts, so it fades in; muted as it ends.
            if (!state.muted && bus.muted)
            {
                bus.muted = false;
                post_bus_muted(state.bus);
            }
        }
        step_snapshot_blend(0.0);
    }

    void audio::define_snapshot(std::string name, audio_snapshot snapshot)
    {
        m_snapshots[std::move(name)] = std::move(snapshot);
    }

    const audio_snapshot* audio::find_snapshot(std::string_view name) const noexcept
    {
        const auto it = m_snapshots.find(std::string{name});
        return it != m_snapshots.end() ? &it->second : nullptr;
    }

    bool audio::apply_snapshot(std::string_view name, double blend_seconds)
    {
        const audio_snapshot* snapshot = find_snapshot(name);
        if (snapshot == nullptr)
        {
            return false;
        }
        apply_snapshot(*snapshot, blend_seconds);
        return true;
    }

    bool audio::snapshot_blending() const noexcept
    {
        return std::any_of(m_buses.begin(), m_buses.end(), [](const bus_record& bus) { return bus.blending; });
    }

    void audio::step_snapshot_blend(double delta_seconds)
    {
        if (!snapshot_blending())
        {
            return;
        }
        m_blend_elapsed += std::max(delta_seconds, 0.0);
        const double t = m_blend_seconds > 0.0 ? std::min(m_blend_elapsed / m_blend_seconds, 1.0) : 1.0;
        for (std::size_t index = 0; index < m_buses.size(); ++index)
        {
            bus_record& bus = m_buses[index];
            if (!bus.blending)
            {
                continue;
            }
            bus.volume = bus.blend_from + (bus.blend_to - bus.blend_from) * static_cast<float>(t);
            post_bus_volume(static_cast<audio_bus_id>(index));
            if (t >= 1.0)
            {
                bus.blending = false;
                if (bus.blend_mute != bus.muted)
                {
                    bus.muted = bus.blend_mute;
                    post_bus_muted(static_cast<audio_bus_id>(index));
                }
            }
        }
    }

    void audio::set_bus(audio_voice_id id, audio_bus_id bus)
    {
        voice_record* record = resolve(id);
        if (record == nullptr || !valid_bus(bus))
        {
            return;
        }
        record->bus = bus;
        command change;
        change.kind = command_kind::set_voice_bus;
        change.bus = bus;
        post_voice(*record, change);
    }

    void audio::set_time_scale(float scale)
    {
        const float clamped = scale > 0.0f ? scale : 0.0f;
        if (clamped == m_time_scale)
        {
            return;
        }
        m_time_scale = clamped;
        command change;
        change.kind = command_kind::set_time_scale;
        change.time_scale = clamped;
        post(change);
    }

    float audio::time_scale() const noexcept
    {
        return m_time_scale;
    }

    void audio::set_suspended(bool suspended)
    {
        if (suspended == m_suspended)
        {
            return;
        }
        m_suspended = suspended;
        command change;
        change.kind = command_kind::set_suspended;
        change.suspended = suspended;
        post(change);
    }

    bool audio::suspended() const noexcept
    {
        return m_suspended;
    }

    audio::listener_token audio::attach_listener()
    {
        const listener_token token = m_next_listener_token++;
        listener_record record;
        record.token = token;
        m_listeners.push_back(record);
        return token;
    }

    void audio::detach_listener(listener_token token)
    {
        auto it = std::find_if(
            m_listeners.begin(), m_listeners.end(), [token](const listener_record& r) { return r.token == token; });
        if (it != m_listeners.end())
        {
            m_listeners.erase(it);
        }
    }

    void audio::set_listener_enabled(listener_token token, bool enabled)
    {
        for (listener_record& r : m_listeners)
        {
            if (r.token == token)
            {
                r.enabled = enabled;
                return;
            }
        }
    }

    void audio::set_listener_transform(listener_token token,
                                       const core::math::vec3& position,
                                       const core::math::vec3& right,
                                       const core::math::vec3& up)
    {
        for (listener_record& r : m_listeners)
        {
            if (r.token == token)
            {
                r.position = position;
                r.right = right;
                r.up = up;
                return;
            }
        }
    }

    void
    audio::set_listener_transform(listener_token token, const core::math::vec3& position, const core::math::vec3& right)
    {
        set_listener_transform(token, position, right, core::math::world_up);
    }

    void audio::set_listener_velocity(listener_token token, const core::math::vec3& velocity)
    {
        for (listener_record& r : m_listeners)
        {
            if (r.token == token)
            {
                r.velocity = finite_or_zero(velocity);
                return;
            }
        }
    }

    void audio::set_spatialization(audio_spatialization mode)
    {
        if (mode == m_spatialization)
        {
            return;
        }
        m_spatialization = mode;
        command change;
        change.kind = command_kind::set_spatialization;
        change.spatialization = mode;
        post(change);
    }

    audio_spatialization audio::spatialization() const noexcept
    {
        return m_spatialization;
    }

    std::size_t audio::binaural_voice_count() const noexcept
    {
        return m_binaural_voices.load(std::memory_order_relaxed);
    }

    const audio::listener_record* audio::active_listener() const noexcept
    {
        // "Most recently attached wins": walk back to front and take the
        // first enabled one, mirroring camera arbitration's spirit
        // (rendering_engine/render_world.cpp) without its priority ranking.
        for (auto it = m_listeners.rbegin(); it != m_listeners.rend(); ++it)
        {
            if (it->enabled)
            {
                return &*it;
            }
        }
        return nullptr;
    }

    audio::listener_token audio::active_listener_token() const noexcept
    {
        const listener_record* listener = active_listener();
        return listener != nullptr ? listener->token : 0;
    }

    void audio::post_listener_pose()
    {
        listener_pose pose;
        if (const listener_record* listener = active_listener())
        {
            pose.present = true;
            pose.position = listener->position;
            pose.velocity = listener->velocity;
            pose.right = listener->right;
            pose.up = listener->up;
        }
        if (pose.present == m_posted_listener.present && same_pose(pose.position, m_posted_listener.position) &&
            same_pose(pose.velocity, m_posted_listener.velocity) && same_pose(pose.right, m_posted_listener.right) &&
            same_pose(pose.up, m_posted_listener.up))
        {
            return;
        }
        m_posted_listener = pose;
        command change;
        change.kind = command_kind::set_listener;
        change.has_listener = pose.present;
        change.position = pose.position;
        change.velocity = pose.velocity;
        change.right = pose.right;
        change.up = pose.up;
        post(change);
    }

    void audio::pump_streams()
    {
        for (const voice_slot& slot : m_slots)
        {
            if (slot.taken() && slot.stream != nullptr)
            {
                slot.stream->pump(m_io);
            }
        }
    }

    void audio::update(double delta_seconds)
    {
        step_snapshot_blend(delta_seconds);
        pump_overflow();
        post_listener_pose();
        pump_streams();

        if (!m_available)
        {
            // No device thread, so this thread runs the mix: apply what was
            // posted, then advance the voices by wall-clock time, capped so
            // one catch-up call (a debugger pause) never mixes more than
            // half a second.
            do
            {
                apply_commands();
                pump_overflow();
            } while (!m_overflow.empty());

            constexpr std::size_t k_max_frames_per_update = k_mixer_sample_rate / 2;
            const auto frames = std::min(static_cast<std::size_t>(std::clamp(delta_seconds, 0.0, 1.0) *
                                                                  static_cast<double>(k_mixer_sample_rate)),
                                         k_max_frames_per_update);
            if (frames > 0)
            {
                m_mixer.scratch.assign(frames * m_mixer.output_channels, 0.0f);
                mix_frames(m_mixer.scratch.data(), frames);
            }
        }

        reap_finished_voices();
        release_retired_clips();
        advance_virtual_voices(delta_seconds);
        balance_voices();
    }

    // --- The mix ------------------------------------------------------------

    void audio::apply(const command& change) noexcept
    {
        if (change.kind == command_kind::set_time_scale)
        {
            m_mixer.time_scale = change.time_scale;
            return;
        }
        if (change.kind == command_kind::set_suspended)
        {
            m_mixer.suspended = change.suspended;
            return;
        }
        if (change.kind == command_kind::set_listener)
        {
            listener_pose& listener = m_mixer.listener;
            listener.present = change.has_listener;
            listener.position = change.position;
            listener.velocity = change.velocity;
            listener.right = change.right;
            listener.up = change.up;
            // The head model's frame: the right axis as it is, the up axis
            // square to it, and forward from the two (+X for the engine's
            // right, -Y, and up, +Z).
            const float right_length = core::math::length(change.right);
            listener.head_right =
                right_length > degenerate_length ? change.right / right_length : core::math::world_right;
            listener.head_up =
                square_to(change.up,
                          listener.head_right,
                          square_to(core::math::world_up, listener.head_right, core::math::world_forward));
            listener.head_forward = core::math::cross(listener.head_up, listener.head_right);
            return;
        }
        if (change.kind == command_kind::set_spatialization)
        {
            m_mixer.spatialization = change.spatialization;
            return;
        }
        if (change.kind == command_kind::set_doppler)
        {
            m_mixer.doppler = change.doppler;
            return;
        }
        if (change.kind == command_kind::set_duck)
        {
            if (change.index < k_max_ducks)
            {
                duck_mix& duck = m_mixer.ducks[change.index];
                duck.active = change.duck_active;
                duck.params = change.duck;
                duck.envelope = 0.0f;
            }
            return;
        }
        if (change.kind == command_kind::set_effect_params)
        {
            if (change.effect != nullptr)
            {
                change.effect->set_mix_params(change.effect_params, change.responses[0], change.responses[1]);
            }
            return;
        }
        if (change.kind == command_kind::set_bus_effects)
        {
            if (change.bus < k_max_buses)
            {
                m_mixer.buses[change.bus].effects = change.effects;
            }
            return;
        }
        if (change.kind == command_kind::add_bus || change.kind == command_kind::set_bus_volume ||
            change.kind == command_kind::set_bus_muted)
        {
            if (change.bus >= k_max_buses)
            {
                return;
            }
            bus_mix& bus = m_mixer.buses[change.bus];
            if (change.kind == command_kind::add_bus)
            {
                bus.active = true;
                bus.parent = change.parent;
                bus.volume = 1.0f;
                bus.muted = false;
                bus.gain = 1.0f;
            }
            else if (change.kind == command_kind::set_bus_volume)
            {
                bus.volume = change.volume;
            }
            else
            {
                bus.muted = change.muted;
            }
            return;
        }

        voice& v = m_mixer.voices[change.index];
        if (change.kind == command_kind::play)
        {
            v.active = true;
            v.generation = change.generation;
            v.clip = change.clip;
            v.stream = change.stream;
            v.graph = change.graph;
            v.cursor = change.cursor;
            v.start_frame = change.start_frame;
            v.stop_frame = change.stop_frame;
            v.paused = change.paused;
            v.gain = change.gain;
            v.pitch = change.pitch;
            v.unscaled = change.unscaled;
            v.pan = change.pan;
            v.lfe_send = change.lfe_send;
            v.loop = change.loop;
            v.spatial = change.spatial;
            v.position = change.position;
            v.velocity = change.velocity;
            v.direction = change.direction;
            v.spatial_shape = change.shape;
            v.spatial_gain = 1.0f;
            v.spatial_cutoff = k_open_cutoff;
            v.shaping_fresh = true;
            v.doppler = 1.0f;
            v.doppler_from = 1.0f;
            v.doppler_to = 1.0f;
            v.spread = 0.0f;
            v.attenuation = change.attenuation;
            v.bus = change.bus;
            v.occlusion_gain_target = change.occlusion_gain;
            v.occlusion_cutoff_target = change.occlusion_cutoff;
            v.occlusion_gain = change.occlusion_gain;
            v.occlusion_log_cutoff = std::log(change.occlusion_cutoff);
            v.filter_state = {};
            v.fade = change.fade_in ? 0.0f : 1.0f;
            v.fade_from = v.fade;
            v.fade_to = v.fade;
            v.fading_out = false;
            // A voice that starts through the head model starts in it, from
            // silence; one that moves into it later fades in.
            v.binaural.reset();
            v.binaural_wanted = binaural_layout(m_mixer) && v.spatial && is_mono(v);
            v.binaural_fed = v.binaural_wanted;
            v.binaural_share = v.binaural_wanted ? 1.0f : 0.0f;
            return;
        }

        // Every other change names a voice that may have finished or been
        // replaced since it was posted; the generation tells.
        if (!v.active || v.generation != change.generation)
        {
            return;
        }
        switch (change.kind)
        {
        case command_kind::stop:
            v.active = false;
            v.graph = nullptr;
            v.clip = nullptr;
            v.stream = nullptr;
            break;
        case command_kind::set_paused:
            v.paused = change.paused;
            break;
        case command_kind::set_gain:
            v.gain = change.gain;
            break;
        case command_kind::set_pitch:
            v.pitch = change.pitch;
            break;
        case command_kind::set_pan:
            v.pan = change.pan;
            break;
        case command_kind::set_lfe_send:
            v.lfe_send = change.lfe_send;
            break;
        case command_kind::set_position:
            v.position = change.position;
            break;
        case command_kind::set_attenuation:
            v.attenuation = change.attenuation;
            break;
        case command_kind::set_occlusion:
            v.occlusion_gain_target = change.occlusion_gain;
            v.occlusion_cutoff_target = change.occlusion_cutoff;
            break;
        case command_kind::set_voice_bus:
            v.bus = change.bus;
            break;
        case command_kind::fade_out:
            v.fading_out = true;
            break;
        case command_kind::set_stop_frame:
            v.stop_frame = change.stop_frame;
            break;
        case command_kind::set_motion:
            v.velocity = change.velocity;
            v.direction = change.direction;
            break;
        case command_kind::set_shape:
            v.spatial_shape = change.shape;
            break;
        case command_kind::set_graph_parameter:
            if (v.graph != nullptr)
            {
                v.graph->set_parameter(change.graph_index, change.graph_value);
            }
            break;
        case command_kind::fire_graph_trigger:
            if (v.graph != nullptr)
            {
                v.graph->fire(change.graph_index);
            }
            break;
        case command_kind::play:
        case command_kind::set_doppler:
        case command_kind::set_time_scale:
        case command_kind::set_suspended:
        case command_kind::set_listener:
        case command_kind::set_spatialization:
        case command_kind::add_bus:
        case command_kind::set_bus_volume:
        case command_kind::set_bus_muted:
        case command_kind::set_duck:
        case command_kind::set_bus_effects:
        case command_kind::set_effect_params:
            break;
        }
    }

    void audio::apply_commands() noexcept
    {
        std::uint64_t applied = 0;
        command change;
        while (m_commands.try_pop(change))
        {
            apply(change);
            ++applied;
        }
        if (applied > 0)
        {
            // Only the mix writes the count; the release store lets the main
            // thread drop the clips of the voices the commands stopped.
            m_commands_applied.store(m_commands_applied.load(std::memory_order_relaxed) + applied,
                                     std::memory_order_release);
        }
    }

    void audio::render(float* out, std::size_t frame_count) noexcept
    {
        apply_commands();
        mix_frames(out, frame_count);
    }

    void audio::finish(voice& v, std::size_t index) noexcept
    {
        // Let go of the clip before reporting the end: the main thread may
        // drop it as soon as it sees it.
        v.active = false;
        v.clip = nullptr;
        v.stream = nullptr;
        v.graph = nullptr;
        m_finished[index].store(v.generation, std::memory_order_release);
    }

    void audio::mix_stream(voice& v,
                           std::size_t index,
                           double rate,
                           float left_gain,
                           float right_gain,
                           bool binaural,
                           float centre_gain,
                           float* out,
                           std::size_t begin,
                           std::size_t end) noexcept
    {
        audio_stream& stream = *v.stream;
        // The file plays at its own rate, resampled to the mixer's, and shifted by Doppler.
        const double file_step =
            rate * static_cast<double>(stream.sample_rate()) / static_cast<double>(k_mixer_sample_rate);
        const std::uint64_t file_frames = stream.file_frames();
        for (std::size_t i = begin; i < end; ++i)
        {
            const double step = file_step * doppler_at(v, i, v.shaping_frames);
            const auto base = static_cast<std::uint64_t>(v.cursor);
            if (!stream.loop() && base >= file_frames)
            {
                finish(v, index);
                return;
            }
            float l0 = 0.0f;
            float r0 = 0.0f;
            if (!stream.read(base, l0, r0))
            {
                // Not read yet: the voice holds its place in silence, or ends
                // where a failed read left it.
                if (stream.failed())
                {
                    finish(v, index);
                    return;
                }
                break;
            }
            float l1 = l0;
            float r1 = r0;
            if (stream.loop() || base + 1 < file_frames)
            {
                stream.read(base + 1, l1, r1);
            }
            const float frac = static_cast<float>(v.cursor - static_cast<double>(base));
            float left = l0 + (l1 - l0) * frac;
            float right = r0 + (r1 - r0) * frac;
            v.shape(left, right, i);
            emit(v, left, right, i, left_gain, right_gain, centre_gain, binaural, out);
            v.cursor += step;
        }
        stream.release(static_cast<std::uint64_t>(v.cursor));
    }

    void audio::ease_occlusion(voice& v, std::size_t frame_count) noexcept
    {
        const float block_seconds = static_cast<float>(frame_count) / static_cast<float>(k_mixer_sample_rate);
        const float step = 1.0f - std::exp(-block_seconds / k_occlusion_ease_seconds);
        // The occlusion's gain and cutoff with the cone's and the air's: the
        // gains multiplied, the lowest cutoff; a voice's first block takes
        // them at once.
        const float gain_target = v.occlusion_gain_target * v.spatial_gain;
        const float cutoff_target = std::min(v.occlusion_cutoff_target, v.spatial_cutoff);
        if (v.shaping_fresh)
        {
            v.occlusion_gain = gain_target;
            v.occlusion_log_cutoff = std::log(cutoff_target);
            v.shaping_fresh = false;
        }
        v.shaping_from = v.occlusion_gain;
        v.occlusion_gain += (gain_target - v.occlusion_gain) * step;
        v.shaping_to = v.occlusion_gain;
        v.shaping_frames = std::max<std::size_t>(frame_count, 1);
        // The cutoff eases evenly in octaves, through its logarithm.
        v.occlusion_log_cutoff += (std::log(cutoff_target) - v.occlusion_log_cutoff) * step;
        const float cutoff = std::exp(v.occlusion_log_cutoff);
        // A one-pole low-pass, -3 dB at the cutoff; open at and above k_open_cutoff.
        v.filter_coefficient =
            cutoff >= k_open_cutoff * 0.999f
                ? 1.0f
                : 1.0f - std::exp(-core::math::two_pi * cutoff / static_cast<float>(k_mixer_sample_rate));
    }

    void audio::mix_frames(float* out, std::size_t frame_count) noexcept
    {
        const std::uint32_t channels = m_mixer.channels;
        const std::uint32_t outputs = m_mixer.output_channels;
        for (std::size_t done = 0; done < frame_count;)
        {
            const std::size_t block = std::min(k_block_frames, frame_count - done);
            float* target = out + done * outputs;
            if (outputs >= channels)
            {
                mix_block(target, block);
            }
            else
            {
                // The device plays fewer channels: the mix is folded into them.
                mix_block(m_mixer.unfolded.data(), block);
                for (std::size_t frame = 0; frame < block; ++frame)
                {
                    const float* in = m_mixer.unfolded.data() + frame * channels;
                    for (std::uint32_t output = 0; output < outputs; ++output)
                    {
                        float sum = 0.0f;
                        for (std::uint32_t channel = 0; channel < channels; ++channel)
                        {
                            sum += m_mixer.downmix[output][channel] * in[channel];
                        }
                        target[frame * outputs + output] = std::clamp(sum, -1.0f, 1.0f);
                    }
                }
            }
            done += block;
        }
    }

    void audio::mix_graph(voice& v,
                          std::size_t index,
                          float left_gain,
                          float right_gain,
                          bool binaural,
                          float centre_gain,
                          float* out,
                          std::size_t begin,
                          std::size_t end,
                          std::size_t frame_count) noexcept
    {
        (void)index;
        // The graph renders the whole block, its frames before the voice's start discarded. Doppler plays it as a
        // clip's would: a block rendered at the mixer's rate over the ratio, so its every frequency and time shift
        // by the ratio, taken at the block's middle since a graph's state does not resample within one.
        const float doppler = 0.5f * (v.doppler_from + v.doppler_to);
        const float sample_rate =
            static_cast<float>(k_mixer_sample_rate) / (std::isfinite(doppler) && doppler > 0.0f ? doppler : 1.0f);
        std::array<float, k_block_frames> left{};
        std::array<float, k_block_frames> right{};
        v.graph->render(left.data(), right.data(), frame_count, sample_rate);
        for (std::size_t i = begin; i < end; ++i)
        {
            float l = left[i];
            float r = right[i];
            v.shape(l, r, i);
            emit(v, l, r, i, left_gain, right_gain, centre_gain, binaural, out);
        }
    }

    void audio::mix_voice(voice& v, std::size_t index, float* out, std::size_t frame_count) noexcept
    {
        const listener_pose& listener = m_mixer.listener;
        // The voice's playback rate: its pitch at the game's time scale, unless
        // it plays at real time, and 0 while the mix is suspended. At 0 it
        // holds its place and contributes nothing.
        const float scale = m_mixer.suspended ? 0.0f : (v.unscaled ? 1.0f : m_mixer.time_scale);
        const double rate = static_cast<double>(v.pitch) * static_cast<double>(scale);
        if (!v.active || (v.clip == nullptr && v.graph == nullptr))
        {
            return;
        }
        if (v.paused || !(rate > 0.0))
        {
            // Silent where it is: a voice fading out has nothing left to fade.
            if (v.fading_out)
            {
                finish(v, index);
            }
            return;
        }
        // The frames of this block the voice plays: from its start frame, if
        // that falls in the block, to its stop frame, if that does. Before its
        // start it is silent and holds its place.
        const std::uint64_t block_start = m_mixer.frame;
        const std::uint64_t block_end = block_start + frame_count;
        if (v.start_frame >= block_end)
        {
            return;
        }
        const std::size_t begin =
            v.start_frame > block_start ? static_cast<std::size_t>(v.start_frame - block_start) : 0;
        std::size_t end = frame_count;
        const bool stopping = v.stop_frame != 0 && v.stop_frame < block_end;
        if (stopping)
        {
            if (v.stop_frame <= block_start + begin)
            {
                finish(v, index);
                return;
            }
            end = static_cast<std::size_t>(v.stop_frame - block_start);
        }
        if (v.clip != nullptr && v.clip->ambisonic)
        {
            mix_field(v, index, rate, out, begin, end, frame_count);
            if (stopping && v.active)
            {
                finish(v, index);
            }
            end_block(v, index);
            return;
        }
        float left_gain = 0.0f;
        float right_gain = 0.0f;
        // The head model's cues and gain for the voice in this block, should
        // it place the voice: straight ahead and silent without a listener;
        // and the gain of what of a spread voice plays around the head.
        hrtf_direction direction;
        float binaural_gain = 0.0f;
        float centre_gain = 0.0f;
        float doppler_target = 1.0f;
        v.spatial_gain = 1.0f;
        v.spatial_cutoff = k_open_cutoff;
        v.spread = 0.0f;
        v.surround_placed = false;
        // The voice's gain before its placement, which its LFE send takes.
        float placed_gain = v.spatial ? 0.0f : v.gain;
        if (v.spatial)
        {
            // No listener: keep the voice advancing (see the class docs
            // on update) but contribute nothing audible.
            if (listener.present)
            {
                const core::math::vec3 offset = v.position - listener.position;
                const float distance = core::math::length(offset);

                float pan = 0.0f;
                if (distance > degenerate_length)
                {
                    const core::math::vec3 unit = offset / distance;
                    pan = std::clamp(core::math::dot(unit, listener.right), -1.0f, 1.0f);
                    direction = {core::math::dot(unit, listener.head_right),
                                 core::math::dot(unit, listener.head_up),
                                 core::math::dot(unit, listener.head_forward)};
                }

                // Its cone and the air filter it with its occlusion; its size
                // widens it from a point towards all around the listener.
                const audio_filtering cone = cone_filtering(v.spatial_shape.cone, v.direction, -offset);
                v.spatial_gain = cone.gain;
                v.spatial_cutoff = std::min(cone.cutoff, air_cutoff(v.spatial_shape.air, distance));
                v.spread = spread_width(v.spatial_shape.spread, distance);
                const float attenuation = attenuation_gain(v.attenuation, distance);
                pan_gains(v.gain * attenuation, pan * (1.0f - v.spread), left_gain, right_gain);
                binaural_gain = v.gain * attenuation * (1.0f - v.spread);
                centre_gain = v.gain * attenuation * v.spread;
                placed_gain = v.gain * attenuation;
                if (m_mixer.channels > 2)
                {
                    // Over the layout's speakers by vector-base amplitude
                    // panning, its spread all around them at constant power.
                    const std::uint32_t ring = m_mixer.channels - (m_mixer.lfe != k_no_audio_channel ? 1 : 0);
                    const float around = 1.0f / std::sqrt(static_cast<float>(ring));
                    const float point = distance > degenerate_length ? 1.0f - v.spread : 0.0f;
                    const std::array<float, k_max_audio_channels> panned =
                        vbap_gains(m_mixer.speakers, azimuth_of(direction));
                    for (std::uint32_t channel = 0; channel < m_mixer.channels; ++channel)
                    {
                        v.speaker_gains[channel] =
                            channel == m_mixer.lfe ? 0.0f
                                                   : placed_gain * (point * panned[channel] + (1.0f - point) * around);
                    }
                    v.surround_placed = true;
                }
                doppler_target = doppler_ratio(v.position,
                                               v.velocity,
                                               listener.position,
                                               listener.velocity,
                                               v.spatial_shape.doppler,
                                               m_mixer.doppler);
            }
        }
        else
        {
            pan_gains(v.gain, v.pan, left_gain, right_gain);
        }

        v.lfe_gain = m_mixer.lfe != k_no_audio_channel ? placed_gain * v.lfe_send : 0.0f;

        // Doppler eases as the occlusion does, the block's rate ramping
        // across it, so a change of speed glides rather than clicks; a voice's
        // first block starts at its ratio.
        const float block_seconds = static_cast<float>(frame_count) / static_cast<float>(k_mixer_sample_rate);
        v.doppler_from = v.shaping_fresh ? doppler_target : v.doppler;
        v.doppler = v.doppler_from +
                    (doppler_target - v.doppler_from) * (1.0f - std::exp(-block_seconds / k_occlusion_ease_seconds));
        v.doppler_to = v.doppler;
        ease_occlusion(v, frame_count);
        // The fade of voice management: in or out across this block, by a
        // block's worth.
        v.fade_from = v.fade;
        v.fade = v.fading_out
                     ? 0.0f
                     : std::min(1.0f, v.fade + static_cast<float>(frame_count) / static_cast<float>(k_block_frames));
        v.fade_to = v.fade;
        const bool binaural = begin_binaural(v, direction, binaural_gain, frame_count);
        if (binaural && v.binaural_wanted && listener.present)
        {
            ++m_mixer.binaural_voices;
        }
        if (v.stream != nullptr)
        {
            mix_stream(v, index, rate, left_gain, right_gain, binaural, centre_gain, out, begin, end);
            if (stopping && v.active)
            {
                finish(v, index);
            }
            end_block(v, index);
            return;
        }

        if (v.graph != nullptr)
        {
            mix_graph(v, index, left_gain, right_gain, binaural, centre_gain, out, begin, end, frame_count);
            if (stopping && v.active)
            {
                finish(v, index);
            }
            end_block(v, index);
            return;
        }

        const std::vector<float>& samples = v.clip->samples;
        const std::size_t clip_frames = v.clip->frame_count;
        // The clip plays at its own rate, resampled to the mixer's, and
        // shifted by Doppler.
        const double clip_step =
            rate * static_cast<double>(v.clip->sample_rate) / static_cast<double>(k_mixer_sample_rate);

        for (std::size_t i = begin; i < end; ++i)
        {
            const double step = clip_step * doppler_at(v, i, v.shaping_frames);
            const auto base = static_cast<std::size_t>(v.cursor);
            if (base >= clip_frames)
            {
                break;
            }
            const float frac = static_cast<float>(v.cursor - static_cast<double>(base));
            const std::size_t next = base + 1 < clip_frames ? base + 1 : (v.loop ? 0 : base);

            float l = samples[base * 2 + 0] + (samples[next * 2 + 0] - samples[base * 2 + 0]) * frac;
            float r = samples[base * 2 + 1] + (samples[next * 2 + 1] - samples[base * 2 + 1]) * frac;
            v.shape(l, r, i);

            emit(v, l, r, i, left_gain, right_gain, centre_gain, binaural, out);

            v.cursor += step;
            if (v.cursor >= static_cast<double>(clip_frames))
            {
                if (v.loop)
                {
                    v.cursor = std::fmod(v.cursor, static_cast<double>(clip_frames));
                }
                else
                {
                    finish(v, index);
                    break;
                }
            }
        }
        if (stopping && v.active)
        {
            finish(v, index);
        }
        end_block(v, index);
    }

    void audio::mix_field(voice& v,
                          std::size_t index,
                          double rate,
                          float* out,
                          std::size_t begin,
                          std::size_t end,
                          std::size_t frame_count) noexcept
    {
        // Its envelope: the occlusion's gain (its filter does not apply to a
        // field) and voice management's fade.
        ease_occlusion(v, frame_count);
        v.fade_from = v.fade;
        v.fade = v.fading_out
                     ? 0.0f
                     : std::min(1.0f, v.fade + static_cast<float>(frame_count) / static_cast<float>(k_block_frames));
        v.fade_to = v.fade;

        // The field is in the mix's frame (X forward, Y left, Z up); a
        // direction of the listener's head, at an azimuth to its left in its
        // horizontal plane, is a direction of the field, and an in-phase
        // decoder gives what of the field arrives from it:
        // (W + X dx + Y dy + Z dz) / N over N outputs, never negative.
        const listener_pose& listener = m_mixer.listener;
        const core::math::vec3 forward = listener.present ? listener.head_forward : core::math::world_forward;
        const core::math::vec3 left = listener.present ? -listener.head_right : -core::math::world_right;
        const auto towards = [&](float azimuth_degrees, float outputs) -> std::array<float, 4>
        {
            const float radians = azimuth_degrees * core::math::pi / 180.0f;
            const core::math::vec3 d = forward * std::cos(radians) + left * std::sin(radians);
            return {1.0f / outputs, d.x / outputs, d.y / outputs, d.z / outputs};
        };
        const bool binaural = binaural_layout(m_mixer);
        std::size_t outputs = 0;
        if (binaural)
        {
            if (!v.field_ears_fed)
            {
                for (hrtf_renderer& ear : v.field_ears)
                {
                    ear.reset();
                }
                v.field_ears_fed = true;
            }
            outputs = k_field_speakers;
            for (std::size_t speaker = 0; speaker < k_field_speakers; ++speaker)
            {
                const float azimuth = 60.0f * static_cast<float>(speaker);
                v.field_decode[speaker] = towards(azimuth, static_cast<float>(k_field_speakers));
                const float radians = azimuth * core::math::pi / 180.0f;
                v.field_ears[speaker].begin_block(
                    compute_hrtf_cues(hrtf_direction{-std::sin(radians), 0.0f, std::cos(radians)},
                                      static_cast<float>(k_mixer_sample_rate)),
                    1.0f,
                    frame_count);
            }
        }
        else
        {
            v.field_ears_fed = false;
            outputs = m_mixer.channels;
            if (m_mixer.channels == 2)
            {
                // Two speakers hear it as two cardioids, to either side.
                v.field_decode[0] = towards(90.0f, 2.0f);
                v.field_decode[1] = towards(-90.0f, 2.0f);
            }
            else
            {
                const auto ring = static_cast<float>(m_mixer.channels - (m_mixer.lfe != k_no_audio_channel ? 1 : 0));
                for (std::uint32_t channel = 0; channel < m_mixer.channels; ++channel)
                {
                    v.field_decode[channel] = channel == m_mixer.lfe
                                                  ? std::array<float, 4>{}
                                                  : towards(speaker_azimuth(m_mixer.speakers, channel), ring);
                }
            }
        }

        const double step = rate * static_cast<double>(v.clip->sample_rate) / static_cast<double>(k_mixer_sample_rate);
        const std::size_t clip_frames = v.clip->frame_count;
        for (std::size_t i = begin; i < end; ++i)
        {
            // The frame at the cursor, W, Y, Z, X in the file's order.
            std::array<float, 4> field{};
            const auto base = static_cast<std::uint64_t>(v.cursor);
            const float frac = static_cast<float>(v.cursor - static_cast<double>(base));
            if (v.stream != nullptr)
            {
                if (!v.stream->loop() && base >= v.stream->file_frames())
                {
                    finish(v, index);
                    return;
                }
                std::array<float, 4> first{};
                std::array<float, 4> second{};
                if (!v.stream->read(base, first.data()))
                {
                    if (v.stream->failed())
                    {
                        finish(v, index);
                        return;
                    }
                    break;
                }
                second = first;
                if (v.stream->loop() || base + 1 < v.stream->file_frames())
                {
                    v.stream->read(base + 1, second.data());
                }
                for (std::size_t channel = 0; channel < 4; ++channel)
                {
                    field[channel] = first[channel] + (second[channel] - first[channel]) * frac;
                }
            }
            else
            {
                if (base >= clip_frames)
                {
                    break;
                }
                const std::size_t next = base + 1 < clip_frames ? base + 1 : (v.loop ? 0 : base);
                const float* a = v.clip->samples.data() + base * 4;
                const float* b = v.clip->samples.data() + next * 4;
                for (std::size_t channel = 0; channel < 4; ++channel)
                {
                    field[channel] = a[channel] + (b[channel] - a[channel]) * frac;
                }
            }
            const float gain = v.gain * v.envelope(i);
            const float w = field[0] * gain;
            const float y = field[1] * gain;
            const float z = field[2] * gain;
            const float x = field[3] * gain;
            float* channels = out + i * m_mixer.channels;
            if (binaural)
            {
                for (std::size_t speaker = 0; speaker < outputs; ++speaker)
                {
                    const std::array<float, 4>& c = v.field_decode[speaker];
                    v.field_ears[speaker].render(c[0] * w + c[1] * x + c[2] * y + c[3] * z, i, channels);
                }
            }
            else
            {
                for (std::size_t channel = 0; channel < outputs; ++channel)
                {
                    const std::array<float, 4>& c = v.field_decode[channel];
                    channels[channel] += c[0] * w + c[1] * x + c[2] * y + c[3] * z;
                }
            }
            if (m_mixer.lfe != k_no_audio_channel)
            {
                channels[m_mixer.lfe] += w * v.lfe_send;
            }

            v.cursor += step;
            if (v.stream == nullptr && v.cursor >= static_cast<double>(clip_frames))
            {
                if (v.loop)
                {
                    v.cursor = std::fmod(v.cursor, static_cast<double>(clip_frames));
                }
                else
                {
                    finish(v, index);
                    return;
                }
            }
        }
        if (v.stream != nullptr)
        {
            v.stream->release(static_cast<std::uint64_t>(v.cursor));
        }
    }

    void audio::emit(voice& v,
                     float left,
                     float right,
                     std::size_t frame,
                     float left_gain,
                     float right_gain,
                     float centre_gain,
                     bool binaural,
                     float* out) const noexcept
    {
        float* channels = out + frame * m_mixer.channels;
        if (v.surround_placed)
        {
            const float mono = 0.5f * (left + right);
            for (std::uint32_t channel = 0; channel < m_mixer.channels; ++channel)
            {
                channels[channel] += mono * v.speaker_gains[channel];
            }
        }
        else if (binaural)
        {
            v.place_binaurally(left, right, frame, left_gain, right_gain, centre_gain, channels);
        }
        else
        {
            // Panned between the front pair.
            channels[0] += left * left_gain;
            channels[1] += right * right_gain;
        }
        if (v.lfe_gain > 0.0f)
        {
            channels[m_mixer.lfe] += 0.5f * (left + right) * v.lfe_gain;
        }
    }

    void audio::end_block(voice& v, std::size_t index) noexcept
    {
        if (!v.active)
        {
            return;
        }
        if (v.fading_out)
        {
            // Faded out across the block: it ends here.
            finish(v, index);
            return;
        }
        // Where it is, for the main thread to take should it go virtual.
        m_cursors[index].store(v.cursor, std::memory_order_relaxed);
        m_cursor_generations[index].store(v.generation, std::memory_order_release);
    }

    bool audio::begin_binaural(voice& v, const hrtf_direction& direction, float gain, std::size_t frame_count) noexcept
    {
        v.binaural_wanted = binaural_layout(m_mixer) && v.spatial && is_mono(v);
        if (!v.binaural_wanted && v.binaural_share <= 0.0f)
        {
            // Panned alone: the head model rests, and starts from silence
            // should the voice move into it again.
            v.binaural_fed = false;
            return false;
        }
        if (!v.binaural_fed)
        {
            v.binaural.reset();
            v.binaural_fed = true;
        }
        v.binaural.begin_block(
            compute_hrtf_cues(direction, static_cast<float>(k_mixer_sample_rate)), gain, frame_count);
        return true;
    }

    void audio::update_ducks(std::size_t frame_count) noexcept
    {
        for (bus_mix& bus : m_mixer.buses)
        {
            bus.duck_gain = 1.0f;
        }
        const float block_seconds = static_cast<float>(frame_count) / static_cast<float>(k_mixer_sample_rate);
        for (duck_mix& duck : m_mixer.ducks)
        {
            const audio_duck_params& rule = duck.params;
            if (!duck.active || rule.target >= k_max_buses || rule.trigger >= k_max_buses)
            {
                continue;
            }
            // Ducks towards 1 while the trigger is above the threshold, comes
            // back towards 0 when it is not, each by a one-pole step whose
            // time constant is the attack or the release.
            const float threshold = std::pow(10.0f, rule.threshold_db / 20.0f);
            const bool loud = m_mixer.buses[rule.trigger].level > threshold;
            const float time = loud ? rule.attack : rule.release;
            const float step = time > 0.0f ? 1.0f - std::exp(-block_seconds / time) : 1.0f;
            duck.envelope += ((loud ? 1.0f : 0.0f) - duck.envelope) * step;
            m_mixer.buses[rule.target].duck_gain *= std::pow(10.0f, rule.amount_db * duck.envelope / 20.0f);
        }
        for (std::size_t index = 0; index < k_max_buses; ++index)
        {
            m_bus_duck_gains[index].store(m_mixer.buses[index].duck_gain, std::memory_order_relaxed);
        }
    }

    void audio::mix_block(float* out, std::size_t frame_count) noexcept
    {
        const std::uint32_t channels = m_mixer.channels;
        const std::size_t samples = frame_count * channels;
        for (bus_mix& bus : m_mixer.buses)
        {
            if (bus.active)
            {
                std::fill(bus.buffer.begin(), bus.buffer.begin() + static_cast<std::ptrdiff_t>(samples), 0.0f);
            }
        }

        update_ducks(frame_count);

        m_mixer.binaural_voices = 0;
        for (std::size_t index = 0; index < m_mixer.voices.size(); ++index)
        {
            voice& v = m_mixer.voices[index];
            const audio_bus_id target = v.bus < k_max_buses && m_mixer.buses[v.bus].active ? v.bus : 0;
            mix_voice(v, index, m_mixer.buses[target].buffer.data(), frame_count);
        }
        m_binaural_voices.store(m_mixer.binaural_voices, std::memory_order_relaxed);
        // The clock moves past the block its voices just played.
        m_mixer.frame += frame_count;
        m_mix_frame.store(m_mixer.frame, std::memory_order_release);

        // A bus's id is above its parent's, so walking the ids down sums
        // every child into its parent before the parent is passed on.
        for (std::size_t index = k_max_buses; index-- > 0;)
        {
            bus_mix& bus = m_mixer.buses[index];
            if (!bus.active)
            {
                continue;
            }
            for (audio_effect* effect : bus.effects)
            {
                if (effect != nullptr)
                {
                    effect->process(bus.buffer.data(), frame_count);
                }
            }
            float peak = 0.0f;
            for (std::size_t i = 0; i < samples; ++i)
            {
                peak = std::max(peak, std::abs(bus.buffer[i]));
            }
            bus.level = peak;
            m_bus_levels[index].store(peak, std::memory_order_relaxed);

            // The gain ramps from the last block's to this one's across the block.
            const float target = bus.muted ? 0.0f : bus.volume * bus.duck_gain;
            const float start = bus.gain;
            const float step = (target - start) / static_cast<float>(frame_count);
            float* destination = index == 0 || bus.parent >= k_max_buses || !m_mixer.buses[bus.parent].active
                                     ? nullptr
                                     : m_mixer.buses[bus.parent].buffer.data();
            for (std::size_t frame = 0; frame < frame_count; ++frame)
            {
                const float gain = start + step * static_cast<float>(frame + 1);
                for (std::size_t channel = 0; channel < channels; ++channel)
                {
                    const float sample = bus.buffer[frame * channels + channel] * gain;
                    if (destination != nullptr)
                    {
                        destination[frame * channels + channel] += sample;
                    }
                    else
                    {
                        // A hard clip guards against many overlapping voices
                        // summing past full scale.
                        out[frame * channels + channel] = std::clamp(sample, -1.0f, 1.0f);
                    }
                }
            }
            bus.gain = target;
        }
    }
} // namespace core
