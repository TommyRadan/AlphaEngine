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
    } // namespace

    audio::audio(std::unique_ptr<audio_output> output, std::unique_ptr<audio_decoder> decoder)
        : m_output{std::move(output)}, m_decoder{std::move(decoder)}, m_commands{k_command_capacity}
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

        std::string error;
        if (!m_output->open(
                k_mixer_sample_rate,
                k_mixer_channels,
                [this](float* samples, std::size_t frame_count) { render(samples, frame_count); },
                error))
        {
            LOG_WRN("core::audio: %s; audio is disabled", error.c_str());
            return;
        }

        m_available = true;
        LOG_INF("core::audio: opened '%s' (%u Hz, %u ch), mixing on the device's thread",
                m_output->name().c_str(),
                k_mixer_sample_rate,
                k_mixer_channels);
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
        for (bus_record& bus : m_buses)
        {
            bus.blending = false;
        }
        reset_mixer_buses();
        for (std::size_t index = 0; index < m_slots.size(); ++index)
        {
            if (m_slots[index].active)
            {
                free_slot(index, true);
            }
            m_finished[index].store(0, std::memory_order_relaxed);
        }
        m_retired_clips.clear();
        m_retired_effects.clear();
        m_commands_posted = 0;
        m_commands_applied.store(0, std::memory_order_relaxed);
        m_posted_listener = listener_pose{};
        m_time_scale = 1.0f;
        m_listeners.clear();
        m_clips.clear();
    }

    std::shared_ptr<audio_clip> audio::decode_wav(const std::vector<std::byte>& bytes, const std::string& label)
    {
        if (m_decoder == nullptr)
        {
            LOG_ERR("core::audio: no decoder for '%s'", label.c_str());
            return nullptr;
        }

        auto clip = std::make_shared<audio_clip>();
        std::string error;
        if (!m_decoder->decode_wav(bytes, k_mixer_sample_rate, k_mixer_channels, clip->samples, error))
        {
            LOG_ERR("core::audio: could not decode '%s': %s", label.c_str(), error.c_str());
            return nullptr;
        }

        clip->frame_count = static_cast<std::uint32_t>(clip->samples.size() / k_mixer_channels);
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

    std::shared_ptr<audio_clip> audio::decode_ogg(const std::vector<std::byte>& bytes, const std::string& label)
    {
        const std::optional<ogg_audio_info> info =
            read_ogg_audio_info(bytes.data(), bytes.size(), bytes.data(), bytes.size());
        ogg_audio_decoder decoder;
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
            clip->samples.reserve(static_cast<std::size_t>(frames) * k_mixer_channels);
        }
        constexpr std::size_t k_block_frames = 4096;
        for (;;)
        {
            const std::size_t at = clip->samples.size();
            clip->samples.resize(at + k_block_frames * k_mixer_channels);
            const std::size_t frames = decoder.decode(clip->samples.data() + at, k_block_frames);
            clip->samples.resize(at + frames * k_mixer_channels);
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
        if (clip->samples.size() / k_mixer_channels > UINT32_MAX)
        {
            LOG_ERR("core::audio: '%s' is too long to decode whole", label.c_str());
            return nullptr;
        }
        clip->frame_count = static_cast<std::uint32_t>(clip->samples.size() / k_mixer_channels);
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

    std::shared_ptr<audio_clip> audio::open_streamed(const std::filesystem::path& path, const std::string& label)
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
            return open_streamed_ogg(path, label, header, *size);
        }
        std::optional<wav_layout> layout = read_wav_layout(header.data(), header.size());
        if (!layout.has_value() || !wav_streamable(*layout) || layout->data_offset >= *size)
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
                                                         std::uint64_t size)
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
        if (!info.has_value())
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
        std::filesystem::path file = path;
        if (m_resolver)
        {
            if (std::filesystem::path resolved = m_resolver(path); !resolved.empty())
            {
                file = std::move(resolved);
            }
        }
        if (std::shared_ptr<audio_clip> streamed = open_streamed(file, core::os::path_to_utf8(path)))
        {
            streamed->key = key;
            m_clips[key] = streamed;
            return streamed;
        }

        std::vector<std::byte> bytes;
        std::string error;
        if (!core::default_vfs().read_file(file, bytes, &error))
        {
            LOG_ERR("core::audio: could not read '%s': %s", core::os::path_to_utf8(file).c_str(), error.c_str());
            return nullptr;
        }

        const std::string label = core::os::path_to_utf8(path);
        std::shared_ptr<audio_clip> clip =
            is_ogg(bytes.data(), bytes.size()) ? decode_ogg(bytes, label) : decode_wav(bytes, label);
        if (clip == nullptr)
        {
            return nullptr;
        }

        clip->key = key;
        m_clips[key] = clip;
        return clip;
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

    const audio::voice_slot* audio::resolve(audio_voice_id id) const noexcept
    {
        if (!id.valid() || id.index >= m_slots.size())
        {
            return nullptr;
        }
        const voice_slot& slot = m_slots[id.index];
        if (!slot.active || slot.generation != id.generation ||
            m_finished[id.index].load(std::memory_order_acquire) == slot.generation)
        {
            return nullptr;
        }
        return &slot;
    }

    std::size_t audio::find_free_slot() const noexcept
    {
        for (std::size_t i = 0; i < m_slots.size(); ++i)
        {
            if (!m_slots[i].active)
            {
                return i;
            }
        }
        return m_slots.size();
    }

    void audio::free_slot(std::size_t index, bool mixer_released) noexcept
    {
        voice_slot& slot = m_slots[index];
        slot.active = false;
        if (mixer_released)
        {
            slot.clip.reset();
            slot.stream.reset();
        }
        else
        {
            m_retired_clips.push_back({m_commands_posted, std::move(slot.clip), std::move(slot.stream)});
            slot.clip = nullptr;
            slot.stream = nullptr;
        }
        if (++slot.generation == 0)
        {
            // Skip the invalid handle value on wrap, exactly like core::pool.
            slot.generation = 1;
        }
    }

    void audio::reap_finished_voices() noexcept
    {
        for (std::size_t index = 0; index < m_slots.size(); ++index)
        {
            // The mix drops its pointer to the clip before it reports the
            // voice finished (a release store), so the clip can go at once.
            if (m_slots[index].active && m_finished[index].load(std::memory_order_acquire) == m_slots[index].generation)
            {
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

    audio_voice_id audio::play(const audio_play_params& params)
    {
        if (params.clip == nullptr || params.clip->frame_count == 0)
        {
            return {};
        }

        reap_finished_voices();
        const std::size_t index = find_free_slot();
        if (index == m_slots.size())
        {
            if (!m_voice_cap_warned)
            {
                LOG_WRN("core::audio: voice cap (%zu) reached; dropping a playback request", k_max_voices);
                m_voice_cap_warned = true;
            }
            return {};
        }

        voice_slot& slot = m_slots[index];
        slot.active = true;
        slot.clip = params.clip;
        slot.stream = nullptr;
        if (params.clip->stream.has_value())
        {
            // A ring of two seconds at the file's rate, its first chunk read
            // now so the voice starts with it.
            const audio_clip::stream_source& source = *params.clip->stream;
            slot.stream =
                source.ogg.has_value()
                    ? std::make_shared<audio_stream>(
                          source.path, *source.ogg, source.file_bytes, params.loop, source.ogg->sample_rate * 2)
                    : std::make_shared<audio_stream>(
                          source.path, source.layout, params.loop, source.layout.sample_rate * 2);
            slot.stream->prime();
            slot.stream->pump(m_io);
        }

        command change;
        change.kind = command_kind::play;
        change.index = static_cast<std::uint32_t>(index);
        change.generation = slot.generation;
        change.clip = params.clip.get();
        change.stream = slot.stream.get();
        change.gain = params.gain;
        change.pitch = sanitized_pitch(params.pitch);
        change.pan = params.pan;
        change.loop = params.loop;
        change.spatial = params.spatial;
        change.position = params.position;
        audio_attenuation attenuation;
        attenuation.curve = params.curve;
        attenuation.min_distance = params.min_distance;
        attenuation.max_distance = params.max_distance;
        attenuation.rolloff = params.rolloff;
        attenuation.point_count =
            static_cast<std::uint32_t>(std::min(params.curve_points.size(), k_max_audio_curve_points));
        std::copy_n(params.curve_points.begin(), attenuation.point_count, attenuation.points.begin());
        change.attenuation = sanitize(attenuation);
        change.bus = valid_bus(params.bus) ? params.bus : audio_buses::master;
        post(change);
        return audio_voice_id{change.index, change.generation};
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
        if (resolve(id) == nullptr)
        {
            return;
        }
        command change;
        change.kind = command_kind::stop;
        change.index = id.index;
        change.generation = id.generation;
        post(change);
        // The mix may be playing the voice until it applies the stop, so the
        // clip is retired rather than dropped.
        free_slot(id.index, false);
    }

    void audio::set_paused(audio_voice_id id, bool paused)
    {
        if (resolve(id) != nullptr)
        {
            command change;
            change.kind = command_kind::set_paused;
            change.index = id.index;
            change.generation = id.generation;
            change.paused = paused;
            post(change);
        }
    }

    bool audio::is_playing(audio_voice_id id) const
    {
        return resolve(id) != nullptr;
    }

    void audio::set_gain(audio_voice_id id, float gain)
    {
        if (resolve(id) != nullptr)
        {
            command change;
            change.kind = command_kind::set_gain;
            change.index = id.index;
            change.generation = id.generation;
            change.gain = gain;
            post(change);
        }
    }

    void audio::set_pitch(audio_voice_id id, float pitch)
    {
        if (resolve(id) != nullptr)
        {
            command change;
            change.kind = command_kind::set_pitch;
            change.index = id.index;
            change.generation = id.generation;
            change.pitch = sanitized_pitch(pitch);
            post(change);
        }
    }

    void audio::set_pan(audio_voice_id id, float pan)
    {
        if (resolve(id) != nullptr)
        {
            command change;
            change.kind = command_kind::set_pan;
            change.index = id.index;
            change.generation = id.generation;
            change.pan = pan;
            post(change);
        }
    }

    void audio::set_position(audio_voice_id id, const core::math::vec3& position)
    {
        if (resolve(id) != nullptr)
        {
            command change;
            change.kind = command_kind::set_position;
            change.index = id.index;
            change.generation = id.generation;
            change.position = position;
            post(change);
        }
    }

    void audio::set_attenuation(audio_voice_id id, float min_distance, float max_distance, float rolloff)
    {
        if (resolve(id) != nullptr)
        {
            command change;
            change.kind = command_kind::set_attenuation;
            change.index = id.index;
            change.generation = id.generation;
            audio_attenuation attenuation;
            attenuation.min_distance = min_distance;
            attenuation.max_distance = max_distance;
            attenuation.rolloff = rolloff;
            change.attenuation = sanitize(attenuation);
            post(change);
        }
    }

    void audio::set_occlusion(audio_voice_id id, float gain, float cutoff_hz)
    {
        if (resolve(id) != nullptr)
        {
            command change;
            change.kind = command_kind::set_occlusion;
            change.index = id.index;
            change.generation = id.generation;
            change.occlusion_gain = std::isfinite(gain) ? std::clamp(gain, 0.0f, 1.0f) : 1.0f;
            change.occlusion_cutoff =
                std::isfinite(cutoff_hz) ? std::clamp(cutoff_hz, 10.0f, k_open_cutoff) : k_open_cutoff;
            post(change);
        }
    }

    void audio::set_attenuation(audio_voice_id id, const audio_attenuation& attenuation)
    {
        if (resolve(id) != nullptr)
        {
            command change;
            change.kind = command_kind::set_attenuation;
            change.index = id.index;
            change.generation = id.generation;
            change.attenuation = sanitize(attenuation);
            post(change);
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
        record.effect = std::make_unique<audio_effect>(params, k_mixer_sample_rate);
        record.params = record.effect->params();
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
            effects.erase(found);
            post_bus_effects(static_cast<audio_bus_id>(bus));
            // The mix may run the effect until it has applied the chain without it.
            m_retired_effects.push_back({m_commands_posted, std::move(effect)});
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
        record->params = sanitize(params, k_mixer_sample_rate);
        record->params.type = type;
        command change;
        change.kind = command_kind::set_effect_params;
        change.effect = record->effect.get();
        change.effect_params = record->params;
        post(change);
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
        if (resolve(id) == nullptr || !valid_bus(bus))
        {
            return;
        }
        command change;
        change.kind = command_kind::set_voice_bus;
        change.index = id.index;
        change.generation = id.generation;
        change.bus = bus;
        post(change);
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
            pose.right = listener->right;
            pose.up = listener->up;
        }
        if (pose.present == m_posted_listener.present && same_pose(pose.position, m_posted_listener.position) &&
            same_pose(pose.right, m_posted_listener.right) && same_pose(pose.up, m_posted_listener.up))
        {
            return;
        }
        m_posted_listener = pose;
        command change;
        change.kind = command_kind::set_listener;
        change.has_listener = pose.present;
        change.position = pose.position;
        change.right = pose.right;
        change.up = pose.up;
        post(change);
    }

    void audio::pump_streams()
    {
        for (const voice_slot& slot : m_slots)
        {
            if (slot.active && slot.stream != nullptr)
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
                m_mixer.scratch.assign(frames * k_mixer_channels, 0.0f);
                mix_frames(m_mixer.scratch.data(), frames);
            }
        }

        reap_finished_voices();
        release_retired_clips();
    }

    // --- The mix ------------------------------------------------------------

    void audio::apply(const command& change) noexcept
    {
        if (change.kind == command_kind::set_time_scale)
        {
            m_mixer.time_scale = change.time_scale;
            return;
        }
        if (change.kind == command_kind::set_listener)
        {
            listener_pose& listener = m_mixer.listener;
            listener.present = change.has_listener;
            listener.position = change.position;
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
                change.effect->set_params(change.effect_params);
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
            v.cursor = 0.0;
            v.paused = false;
            v.gain = change.gain;
            v.pitch = change.pitch;
            v.pan = change.pan;
            v.loop = change.loop;
            v.spatial = change.spatial;
            v.position = change.position;
            v.attenuation = change.attenuation;
            v.bus = change.bus;
            v.occlusion_gain_target = 1.0f;
            v.occlusion_cutoff_target = k_open_cutoff;
            v.occlusion_gain = 1.0f;
            v.occlusion_log_cutoff = std::log(k_open_cutoff);
            v.filter_state = {};
            // A voice that starts through the head model starts in it, from
            // silence; one that moves into it later fades in.
            v.binaural.reset();
            v.binaural_wanted = m_mixer.spatialization == audio_spatialization::hrtf && v.spatial &&
                                v.clip != nullptr && v.clip->source_channels == 1;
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
        case command_kind::play:
        case command_kind::set_time_scale:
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
        m_finished[index].store(v.generation, std::memory_order_release);
    }

    void audio::mix_stream(voice& v,
                           std::size_t index,
                           double rate,
                           float left_gain,
                           float right_gain,
                           bool binaural,
                           float* out,
                           std::size_t frame_count) noexcept
    {
        audio_stream& stream = *v.stream;
        // The file plays at its own rate, resampled to the mixer's.
        const double step = rate * static_cast<double>(stream.sample_rate()) / static_cast<double>(k_mixer_sample_rate);
        const std::uint64_t file_frames = stream.file_frames();
        for (std::size_t i = 0; i < frame_count; ++i)
        {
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
            if (binaural)
            {
                v.place_binaurally(left, right, i, left_gain, right_gain, out + i * 2);
            }
            else
            {
                out[i * 2 + 0] += left * left_gain;
                out[i * 2 + 1] += right * right_gain;
            }
            v.cursor += step;
        }
        stream.release(static_cast<std::uint64_t>(v.cursor));
    }

    void audio::ease_occlusion(voice& v, std::size_t frame_count) noexcept
    {
        const float block_seconds = static_cast<float>(frame_count) / static_cast<float>(k_mixer_sample_rate);
        const float step = 1.0f - std::exp(-block_seconds / k_occlusion_ease_seconds);
        v.shaping_from = v.occlusion_gain;
        v.occlusion_gain += (v.occlusion_gain_target - v.occlusion_gain) * step;
        v.shaping_to = v.occlusion_gain;
        v.shaping_frames = std::max<std::size_t>(frame_count, 1);
        // The cutoff eases evenly in octaves, through its logarithm.
        v.occlusion_log_cutoff += (std::log(v.occlusion_cutoff_target) - v.occlusion_log_cutoff) * step;
        const float cutoff = std::exp(v.occlusion_log_cutoff);
        // A one-pole low-pass, -3 dB at the cutoff; open at and above k_open_cutoff.
        v.filter_coefficient =
            cutoff >= k_open_cutoff * 0.999f
                ? 1.0f
                : 1.0f - std::exp(-core::math::two_pi * cutoff / static_cast<float>(k_mixer_sample_rate));
    }

    void audio::mix_frames(float* out, std::size_t frame_count) noexcept
    {
        for (std::size_t done = 0; done < frame_count;)
        {
            const std::size_t block = std::min(k_block_frames, frame_count - done);
            mix_block(out + done * k_mixer_channels, block);
            done += block;
        }
    }

    void audio::mix_voice(voice& v, std::size_t index, float* out, std::size_t frame_count) noexcept
    {
        const listener_pose& listener = m_mixer.listener;
        // The voice's playback rate: its pitch at the game's time scale. At 0
        // it holds its place and contributes nothing.
        const double rate = static_cast<double>(v.pitch) * static_cast<double>(m_mixer.time_scale);
        if (!v.active || v.paused || v.clip == nullptr || !(rate > 0.0))
        {
            return;
        }
        float left_gain = 0.0f;
        float right_gain = 0.0f;
        // The head model's cues and gain for the voice in this block, should
        // it place the voice: straight ahead and silent without a listener.
        hrtf_direction direction;
        float binaural_gain = 0.0f;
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

                const float attenuation = attenuation_gain(v.attenuation, distance);
                pan_gains(v.gain * attenuation, pan, left_gain, right_gain);
                binaural_gain = v.gain * attenuation;
            }
        }
        else
        {
            pan_gains(v.gain, v.pan, left_gain, right_gain);
        }

        ease_occlusion(v, frame_count);
        const bool binaural = begin_binaural(v, direction, binaural_gain, frame_count);
        if (binaural && v.binaural_wanted && listener.present)
        {
            ++m_mixer.binaural_voices;
        }
        if (v.stream != nullptr)
        {
            mix_stream(v, index, rate, left_gain, right_gain, binaural, out, frame_count);
            return;
        }

        const std::vector<float>& samples = v.clip->samples;
        const std::size_t clip_frames = v.clip->frame_count;
        // The clip plays at its own rate, resampled to the mixer's.
        const double step = rate * static_cast<double>(v.clip->sample_rate) / static_cast<double>(k_mixer_sample_rate);

        for (std::size_t i = 0; i < frame_count; ++i)
        {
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

            if (binaural)
            {
                v.place_binaurally(l, r, i, left_gain, right_gain, out + i * 2);
            }
            else
            {
                out[i * 2 + 0] += l * left_gain;
                out[i * 2 + 1] += r * right_gain;
            }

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
    }

    bool audio::begin_binaural(voice& v, const hrtf_direction& direction, float gain, std::size_t frame_count) noexcept
    {
        v.binaural_wanted =
            m_mixer.spatialization == audio_spatialization::hrtf && v.spatial && v.clip->source_channels == 1;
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
        const std::size_t samples = frame_count * k_mixer_channels;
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
                for (std::size_t channel = 0; channel < k_mixer_channels; ++channel)
                {
                    const float sample = bus.buffer[frame * k_mixer_channels + channel] * gain;
                    if (destination != nullptr)
                    {
                        destination[frame * k_mixer_channels + channel] += sample;
                    }
                    else
                    {
                        // A hard clip guards against many overlapping voices
                        // summing past full scale.
                        out[frame * k_mixer_channels + channel] = std::clamp(sample, -1.0f, 1.0f);
                    }
                }
            }
            bus.gain = target;
        }
    }
} // namespace core
