// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "audio"

#include <runtime/music_player.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include <assets/music.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

namespace runtime
{
    // A segment scheduled: what it is, the state it plays for, its first
    // downbeat and end, its stems' voices and its fades in mix frames.
    struct music_player::scheduled_segment
    {
        struct stem_voice
        {
            core::audio_voice_id voice;
            const assets::music_stem* stem{nullptr};
            float posted_gain{-1.0f};
        };

        // The music the segment and its stems belong to, held while a fade out outlives the player's hold on it.
        std::shared_ptr<const assets::music> music;
        const assets::music_segment* segment{nullptr};
        std::string state;
        std::uint64_t start{0};
        std::uint64_t end{0};
        std::vector<stem_voice> voices;
        std::uint64_t fade_in_start{0};
        std::uint64_t fade_in_frames{0};
        bool fading_out{false};
        std::uint64_t fade_out_start{0};
        std::uint64_t fade_out_frames{0};

        // The fades' gain at mix frame @p frame.
        float fade_at(std::uint64_t frame) const noexcept
        {
            float gain = 1.0f;
            if (fade_in_frames > 0 && frame < fade_in_start + fade_in_frames)
            {
                gain *= frame <= fade_in_start
                            ? 0.0f
                            : static_cast<float>(frame - fade_in_start) / static_cast<float>(fade_in_frames);
            }
            if (fading_out && frame >= fade_out_start)
            {
                gain *= fade_out_frames == 0 || frame >= fade_out_start + fade_out_frames
                            ? 0.0f
                            : 1.0f - static_cast<float>(frame - fade_out_start) / static_cast<float>(fade_out_frames);
            }
            return gain;
        }
    };

    music_player::music_player(core::audio& mixer,
                               core::event_bus* events,
                               reference_resolver resolve,
                               clip_loader load)
        : m_mixer{&mixer}, m_events{events}, m_resolve{std::move(resolve)}, m_load{std::move(load)}
    {
    }

    music_player::~music_player()
    {
        for (const core::audio_voice_id voice : voices())
        {
            m_mixer->stop(voice);
        }
    }

    std::shared_ptr<const assets::music> music_player::load(const std::string& reference)
    {
        const std::string path = m_resolve ? m_resolve(reference) : reference;
        if (path.empty())
        {
            LOG_WRN("music player: '%s' names no music", reference.c_str());
            return nullptr;
        }
        const std::string key = core::default_vfs().canonical_key(core::os::utf8_path(path));
        if (const auto cached = m_cache.find(key); cached != m_cache.end())
        {
            if (std::shared_ptr<const assets::music> held = cached->second.lock())
            {
                return held;
            }
        }
        std::string text;
        std::string error;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &error))
        {
            LOG_ERR("music player: cannot read the music '%s': %s", path.c_str(), error.c_str());
            return nullptr;
        }
        std::optional<assets::music> parsed = assets::parse_music(text, path, error);
        if (!parsed.has_value())
        {
            LOG_ERR("music player: %s", error.c_str());
            return nullptr;
        }
        parsed->key = key;
        auto music = std::make_shared<const assets::music>(std::move(*parsed));
        m_cache[key] = music;
        return music;
    }

    std::shared_ptr<core::audio_clip> music_player::clip_of(const std::string& reference)
    {
        std::shared_ptr<core::audio_clip>& clip = m_clips[reference];
        if (clip == nullptr)
        {
            const std::string path = m_resolve ? m_resolve(reference) : reference;
            clip = m_load ? m_load(path) : m_mixer->load_clip(core::os::utf8_path(path));
            if (clip == nullptr)
            {
                LOG_WRN("music player: '%s' names no clip that loads", reference.c_str());
            }
        }
        return clip;
    }

    double music_player::beat_frames() const noexcept
    {
        return m_music != nullptr ? assets::music_beat_frames(m_music->tempo, core::audio::k_mixer_sample_rate) : 0.0;
    }

    std::uint64_t music_player::length_of(const assets::music_segment& segment) const noexcept
    {
        return static_cast<std::uint64_t>(
            std::llround(beat_frames() * static_cast<double>(segment.bars) * m_music->beats_per_bar));
    }

    std::uint64_t music_player::pickup_of(const assets::music_segment& segment) const noexcept
    {
        return static_cast<std::uint64_t>(std::llround(beat_frames() * static_cast<double>(segment.entry_beats)));
    }

    std::uint64_t music_player::segment_start_at(std::uint64_t frame) const noexcept
    {
        std::uint64_t start = 0;
        for (const std::unique_ptr<scheduled_segment>& scheduled : m_segments)
        {
            if (scheduled->start <= frame)
            {
                start = std::max(start, scheduled->start);
            }
        }
        return start;
    }

    std::vector<core::audio_voice_id> music_player::voices() const
    {
        std::vector<core::audio_voice_id> all;
        for (const std::unique_ptr<scheduled_segment>& scheduled : m_segments)
        {
            for (const scheduled_segment::stem_voice& entry : scheduled->voices)
            {
                if (m_mixer->is_playing(entry.voice))
                {
                    all.push_back(entry.voice);
                }
            }
        }
        for (const core::audio_voice_id voice : m_stingers)
        {
            if (m_mixer->is_playing(voice))
            {
                all.push_back(voice);
            }
        }
        return all;
    }

    void music_player::schedule(const assets::music_segment& segment, const std::string& state, std::uint64_t start)
    {
        auto scheduled = std::make_unique<scheduled_segment>();
        scheduled->music = m_music;
        scheduled->segment = &segment;
        scheduled->state = state;
        scheduled->start = start;
        scheduled->end = start + length_of(segment);
        const std::uint64_t pickup = pickup_of(segment);
        for (const assets::music_stem& stem : segment.stems)
        {
            const std::shared_ptr<core::audio_clip> clip = clip_of(stem.clip);
            if (clip == nullptr)
            {
                continue;
            }
            core::audio_play_params params;
            params.clip = clip;
            params.bus = core::audio_buses::music;
            params.priority = 255;
            const auto value = m_parameters.find(stem.parameter);
            params.gain = stem.gain * assets::music_stem_gain(stem, value != m_parameters.end() ? value->second : 0.0f);
            params.start_frame = start > pickup ? start - pickup : 0;
            const core::audio_voice_id voice = m_mixer->play(params);
            if (voice.valid())
            {
                scheduled->voices.push_back({voice, &stem, params.gain});
            }
        }
        m_segments.push_back(std::move(scheduled));
    }

    const assets::music_segment* music_player::next_segment()
    {
        const assets::music_state* state = m_music->find_state(m_playlist_state);
        if (state == nullptr || state->segments.empty())
        {
            return nullptr;
        }
        const std::size_t index = state->segments[m_playlist_next % state->segments.size()];
        m_playlist_next = (m_playlist_next + 1) % state->segments.size();
        return &m_music->segments[index];
    }

    bool music_player::play(std::shared_ptr<const assets::music> music, const std::string& state)
    {
        if (music == nullptr || music->find_state(state) == nullptr)
        {
            LOG_WRN("music player: no music, or no state '%s' in it, to play", state.c_str());
            return false;
        }
        stop(0.0);
        m_music = std::move(music);
        for (const std::string& clip : m_music->clips())
        {
            clip_of(clip);
        }
        m_state = state;
        m_playlist_state = state;
        m_playlist_next = 0;
        const assets::music_segment* first = next_segment();
        const std::uint64_t start = m_mixer->mix_frame() + m_lookahead + pickup_of(*first);
        schedule(*first, state, start);
        m_beats_started = false;
        return true;
    }

    void music_player::stop(double fade_seconds)
    {
        const std::uint64_t from = m_mixer->mix_frame() + m_lookahead;
        const auto fade = static_cast<std::uint64_t>(
            std::llround(std::max(fade_seconds, 0.0) * static_cast<double>(core::audio::k_mixer_sample_rate)));
        for (const std::unique_ptr<scheduled_segment>& scheduled : m_segments)
        {
            for (const scheduled_segment::stem_voice& entry : scheduled->voices)
            {
                if (fade == 0)
                {
                    m_mixer->stop(entry.voice);
                }
                else
                {
                    m_mixer->set_stop_frame(entry.voice, from + fade);
                }
            }
            scheduled->fading_out = true;
            scheduled->fade_out_start = from;
            scheduled->fade_out_frames = fade;
        }
        if (fade == 0)
        {
            m_segments.clear();
            for (const core::audio_voice_id voice : m_stingers)
            {
                m_mixer->stop(voice);
            }
            m_stingers.clear();
        }
        m_music = nullptr;
        m_clips.clear();
        m_state.clear();
        m_playlist_state.clear();
    }

    bool music_player::set_state(const std::string& name)
    {
        if (m_music == nullptr || m_music->find_state(name) == nullptr)
        {
            LOG_WRN("music player: no music playing, or no state '%s' in it", name.c_str());
            return false;
        }
        if (name == m_state)
        {
            return true;
        }
        assets::music_transition transition;
        transition.to = name;
        if (const assets::music_transition* found = m_music->find_transition(m_state, name))
        {
            transition = *found;
        }
        const assets::music_state& to = *m_music->find_state(name);
        const assets::music_segment& entering =
            transition.segment.has_value() ? m_music->segments[*transition.segment] : m_music->segments[to.segments[0]];

        // The boundary, on the grid of the segment playing when it comes, far
        // enough ahead for the entering segment's pickup.
        const std::uint64_t earliest = m_mixer->mix_frame() + m_lookahead + pickup_of(entering);
        const std::uint64_t origin = segment_start_at(earliest);
        std::uint64_t boundary = earliest;
        if (transition.at == assets::music_boundary::end)
        {
            boundary = earliest;
            for (const std::unique_ptr<scheduled_segment>& scheduled : m_segments)
            {
                if (scheduled->start == origin && scheduled->end >= earliest)
                {
                    boundary = scheduled->end;
                }
            }
        }
        else
        {
            boundary =
                assets::next_music_boundary(origin, beat_frames(), m_music->beats_per_bar, earliest, transition.at);
        }

        // What starts after the boundary is taken back; what plays across it
        // fades out from it, or ends on it.
        const auto fade_out = static_cast<std::uint64_t>(
            std::llround(static_cast<double>(transition.fade_out) * core::audio::k_mixer_sample_rate));
        for (auto scheduled = m_segments.begin(); scheduled != m_segments.end();)
        {
            if ((*scheduled)->start - std::min((*scheduled)->start, pickup_of(*(*scheduled)->segment)) >= boundary)
            {
                for (const scheduled_segment::stem_voice& entry : (*scheduled)->voices)
                {
                    m_mixer->stop(entry.voice);
                }
                scheduled = m_segments.erase(scheduled);
                continue;
            }
            if (!(*scheduled)->fading_out)
            {
                (*scheduled)->fading_out = true;
                (*scheduled)->fade_out_start = boundary;
                (*scheduled)->fade_out_frames = fade_out;
                for (const scheduled_segment::stem_voice& entry : (*scheduled)->voices)
                {
                    m_mixer->set_stop_frame(entry.voice, boundary + fade_out);
                }
            }
            ++scheduled;
        }

        m_state = name;
        m_playlist_state = name;
        m_playlist_next = transition.segment.has_value() ? 0 : 1 % to.segments.size();
        schedule(entering, name, boundary);
        scheduled_segment& entered = *m_segments.back();
        entered.fade_in_start = boundary;
        entered.fade_in_frames = static_cast<std::uint64_t>(
            std::llround(static_cast<double>(transition.fade_in) * core::audio::k_mixer_sample_rate));
        for (scheduled_segment::stem_voice& entry : entered.voices)
        {
            if (entered.fade_in_frames > 0)
            {
                m_mixer->set_gain(entry.voice, 0.0f);
                entry.posted_gain = 0.0f;
            }
        }
        return true;
    }

    void music_player::set_parameter(const std::string& name, float value)
    {
        m_parameters[name] = value;
    }

    float music_player::parameter(const std::string& name) const
    {
        const auto found = m_parameters.find(name);
        return found != m_parameters.end() ? found->second : 0.0f;
    }

    std::uint64_t music_player::play_stinger(const std::string& name)
    {
        const assets::music_stinger* stinger = m_music != nullptr ? m_music->find_stinger(name) : nullptr;
        if (stinger == nullptr)
        {
            LOG_WRN("music player: no music playing, or no stinger '%s' in it", name.c_str());
            return 0;
        }
        const std::shared_ptr<core::audio_clip> clip = clip_of(stinger->clip);
        if (clip == nullptr)
        {
            return 0;
        }
        const std::uint64_t earliest = m_mixer->mix_frame() + m_lookahead;
        const std::uint64_t frame = assets::next_music_boundary(
            segment_start_at(earliest), beat_frames(), m_music->beats_per_bar, earliest, stinger->at);
        core::audio_play_params params;
        params.clip = clip;
        params.bus = core::audio_buses::music;
        params.priority = 255;
        params.gain = stinger->gain;
        params.start_frame = frame;
        const core::audio_voice_id voice = m_mixer->play(params);
        if (!voice.valid())
        {
            return 0;
        }
        m_stingers.push_back(voice);
        return frame;
    }

    void music_player::emit_beats(std::uint64_t now)
    {
        const double beat = beat_frames();
        if (beat <= 0.0 || m_music == nullptr)
        {
            return;
        }
        // Each beat of each segment from its first downbeat to its end, in
        // frame order, that the mix has reached and not been emitted yet.
        std::vector<const scheduled_segment*> order;
        order.reserve(m_segments.size());
        for (const std::unique_ptr<scheduled_segment>& scheduled : m_segments)
        {
            order.push_back(scheduled.get());
        }
        std::sort(order.begin(),
                  order.end(),
                  [](const scheduled_segment* a, const scheduled_segment* b) { return a->start < b->start; });
        for (std::size_t index = 0; index < order.size(); ++index)
        {
            const scheduled_segment& scheduled = *order[index];
            // A segment's grid holds until the next segment's first downbeat, or a fade out it was cut at.
            std::uint64_t until = index + 1 < order.size() ? order[index + 1]->start : scheduled.end;
            if (scheduled.fading_out)
            {
                until = std::min(until, scheduled.fade_out_start);
            }
            const std::uint32_t beats = scheduled.segment->bars * m_music->beats_per_bar;
            for (std::uint32_t k = 0; k < beats; ++k)
            {
                const std::uint64_t frame =
                    scheduled.start + static_cast<std::uint64_t>(std::llround(static_cast<double>(k) * beat));
                if (frame >= until || frame > now)
                {
                    break;
                }
                if (m_beats_started && frame <= m_beats_through)
                {
                    continue;
                }
                m_beats_started = true;
                m_beats_through = frame;
                if (m_events == nullptr)
                {
                    continue;
                }
                const std::uint32_t bar = k / m_music->beats_per_bar + 1;
                const std::uint32_t beat_in_bar = k % m_music->beats_per_bar + 1;
                if (beat_in_bar == 1)
                {
                    m_events->emit<music_bar>(music_bar{scheduled.state, bar, frame});
                }
                m_events->emit<music_beat>(music_beat{scheduled.state, bar, beat_in_bar, frame});
            }
        }
    }

    void music_player::update()
    {
        const std::uint64_t now = m_mixer->mix_frame();
        if (m_music != nullptr)
        {
            // The next segment is scheduled a lookahead (and its pickup) before the last one ends.
            while (true)
            {
                const scheduled_segment* last = nullptr;
                for (const std::unique_ptr<scheduled_segment>& scheduled : m_segments)
                {
                    if (!scheduled->fading_out && (last == nullptr || scheduled->start > last->start))
                    {
                        last = scheduled.get();
                    }
                }
                if (last == nullptr)
                {
                    break;
                }
                const std::size_t saved_next = m_playlist_next;
                const assets::music_segment* next = next_segment();
                if (next == nullptr || now + m_lookahead + pickup_of(*next) < last->end)
                {
                    m_playlist_next = saved_next;
                    break;
                }
                schedule(*next, m_playlist_state, last->end);
            }
            emit_beats(now);
        }

        // Each stem's gain, by its parameter and its segment's fades.
        for (const std::unique_ptr<scheduled_segment>& scheduled : m_segments)
        {
            for (scheduled_segment::stem_voice& entry : scheduled->voices)
            {
                const auto value = m_parameters.find(entry.stem->parameter);
                const float gain =
                    entry.stem->gain *
                    assets::music_stem_gain(*entry.stem, value != m_parameters.end() ? value->second : 0.0f) *
                    scheduled->fade_at(now);
                if (gain != entry.posted_gain)
                {
                    m_mixer->set_gain(entry.voice, gain);
                    entry.posted_gain = gain;
                }
            }
        }

        // Segments whose voices have all ended go, as do stingers that played.
        std::erase_if(m_segments,
                      [this, now](const std::unique_ptr<scheduled_segment>& scheduled)
                      {
                          return scheduled->end <= now &&
                                 std::none_of(scheduled->voices.begin(),
                                              scheduled->voices.end(),
                                              [this](const scheduled_segment::stem_voice& entry)
                                              { return m_mixer->is_playing(entry.voice); });
                      });
        std::erase_if(m_stingers, [this](core::audio_voice_id voice) { return !m_mixer->is_playing(voice); });
    }
} // namespace runtime
