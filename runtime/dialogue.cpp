// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "audio"

#include <runtime/dialogue.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <utility>

#include <assets/asset_database.hpp>
#include <assets/dialogue.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/localization.hpp>
#include <runtime/node.hpp>

namespace runtime
{
    // One line said: what it is, where it plays and how far it has got.
    struct dialogue_system::play
    {
        std::uint64_t id{0};
        std::shared_ptr<const assets::dialogue_line> line;
        std::string channel;
        dialogue_say_options options;
        node_handle speaker;
        bool spatial{false};
        core::math::dvec3 world{};
        core::audio_voice_id voice;
        // The audio that speaks it and its clip; empty for a silent line.
        std::string audio;
        std::shared_ptr<const core::audio_clip> clip;
        double duration{0.0};
        double elapsed{0.0};
        // Seconds of fade left once interrupted; negative while it plays on.
        double fade_left{-1.0};
    };

    struct dialogue_system::channel_state
    {
        std::unique_ptr<play> current;
        std::deque<std::unique_ptr<play>> queue;
    };

    dialogue_system::dialogue_system(
        core::audio* mixer, core::event_bus* events, const localization* strings, path_exists exists, clip_loader load)
        : m_mixer{mixer}, m_events{events}, m_strings{strings}, m_exists{std::move(exists)}, m_load{std::move(load)}
    {
        if (m_events != nullptr)
        {
            m_locale_listener = m_events->subscribe<locale_changed>([this](const locale_changed&) { relocalize(); });
        }
    }

    dialogue_system::~dialogue_system()
    {
        if (m_mixer == nullptr)
        {
            return;
        }
        for (const auto& [name, channel] : m_channels)
        {
            if (channel->current != nullptr && channel->current->voice.valid())
            {
                m_mixer->stop(channel->current->voice);
            }
        }
        for (const std::unique_ptr<play>& fading : m_fading)
        {
            m_mixer->stop(fading->voice);
        }
    }

    std::size_t dialogue_system::load(const assets::asset_database& database)
    {
        std::size_t added = 0;
        for (const assets::asset_record& record : database.records())
        {
            if (record.importer != "dialogue")
            {
                continue;
            }
            const std::string& file = record.cooked.empty() ? record.path : record.cooked;
            std::string text;
            std::string error;
            if (!core::default_vfs().read_text_file(core::os::utf8_path(file), text, &error))
            {
                LOG_ERR("dialogue %s could not be read: %s", record.path.c_str(), error.c_str());
                continue;
            }
            const std::optional<assets::dialogue> parsed = assets::parse_dialogue(text, record.path, error);
            if (!parsed.has_value())
            {
                LOG_ERR("%s", error.c_str());
                continue;
            }
            add(*parsed, record.path);
            ++added;
        }
        if (added != 0)
        {
            LOG_INF("Read %zu dialogue files, %zu lines", added, m_lines.size());
        }
        return added;
    }

    void dialogue_system::add(const assets::dialogue& dialogue, std::string_view source)
    {
        for (const assets::dialogue_line& line : dialogue.lines)
        {
            if (!m_lines.try_emplace(line.id, std::make_shared<const assets::dialogue_line>(line)).second)
            {
                LOG_WRN("dialogue %.*s: the line '%s' is in another dialogue file already; the first is kept",
                        static_cast<int>(source.size()),
                        source.data(),
                        line.id.c_str());
            }
        }
    }

    const assets::dialogue_line* dialogue_system::find(std::string_view id) const
    {
        const auto found = m_lines.find(std::string{id});
        return found != m_lines.end() ? found->second.get() : nullptr;
    }

    std::string dialogue_system::text_of(const std::string& key) const
    {
        return m_strings != nullptr ? m_strings->text(key) : key;
    }

    std::shared_ptr<core::audio_clip> dialogue_system::audio_of(const assets::dialogue_line& line, std::string& found)
    {
        if (m_mixer == nullptr || line.audio.empty())
        {
            return nullptr;
        }
        const std::vector<std::string> candidates =
            assets::dialogue_audio_candidates(line.audio,
                                              line.id,
                                              m_strings != nullptr ? m_strings->locale() : std::string{},
                                              m_strings != nullptr ? m_strings->default_locale() : std::string{});
        for (const std::string& path : candidates)
        {
            const bool there = m_exists ? m_exists(path) : core::default_vfs().exists(core::os::utf8_path(path));
            if (!there)
            {
                continue;
            }
            std::shared_ptr<core::audio_clip> clip =
                m_load ? m_load(path) : m_mixer->load_clip(core::os::utf8_path(path));
            if (clip != nullptr)
            {
                found = path;
                return clip;
            }
        }
        LOG_WRN("dialogue: no audio for the line '%s' (%s first); it plays silent",
                line.id.c_str(),
                candidates.empty() ? line.audio.c_str() : candidates.front().c_str());
        return nullptr;
    }

    void dialogue_system::emit_started(const play& playing, bool relocalized) const
    {
        if (m_events == nullptr)
        {
            return;
        }
        dialogue_line_started event;
        event.id = playing.id;
        event.line = playing.line->id;
        event.channel = playing.channel;
        event.speaker = playing.line->speaker.empty() ? std::string{} : text_of(playing.line->speaker);
        event.text = text_of(playing.line->text_key);
        event.duration = playing.duration;
        event.elapsed = playing.elapsed;
        event.relocalized = relocalized;
        event.speaker_node = playing.speaker;
        event.audio = playing.audio;
        event.voice = playing.voice;
        event.clip = playing.clip;
        m_events->emit<dialogue_line_started>(std::move(event));
    }

    void dialogue_system::start(channel_state& channel, std::unique_ptr<play> next)
    {
        const assets::dialogue_line& line = *next->line;
        if (const std::shared_ptr<core::audio_clip> clip = audio_of(line, next->audio))
        {
            next->clip = clip;
            core::audio_play_params params;
            params.clip = clip;
            params.bus = core::audio_buses::voice;
            params.gain = next->options.gain;
            params.priority = line.priority;
            if (next->spatial)
            {
                if (const node* speaker = next->speaker.get())
                {
                    next->world = speaker->world_position();
                }
                params.spatial = true;
                params.position = m_mixer->local_position(next->world);
                params.min_distance = next->options.min_distance;
                params.max_distance = next->options.max_distance;
            }
            next->voice = m_mixer->play(params);
            next->duration = clip->sample_rate > 0
                                 ? static_cast<double>(clip->frame_count) / static_cast<double>(clip->sample_rate)
                                 : 0.0;
        }
        else
        {
            next->duration = line.duration.has_value() ? static_cast<double>(*line.duration)
                                                       : assets::dialogue_text_seconds(text_of(line.text_key));
        }
        channel.current = std::move(next);
        emit_started(*channel.current, false);
    }

    void dialogue_system::interrupt(channel_state& channel, const std::string& by)
    {
        std::unique_ptr<play> playing = std::move(channel.current);
        if (playing == nullptr)
        {
            return;
        }
        if (m_events != nullptr)
        {
            m_events->emit<dialogue_line_interrupted>(
                dialogue_line_interrupted{playing->id, playing->line->id, playing->channel, by});
        }
        if (m_mixer != nullptr && playing->voice.valid() && m_mixer->is_playing(playing->voice))
        {
            playing->fade_left = k_interrupt_fade;
            // The fade's end, on the mix's clock, in case the updates come too seldom to end it.
            m_mixer->set_stop_frame(playing->voice,
                                    m_mixer->mix_frame() +
                                        static_cast<std::uint64_t>(std::llround(
                                            k_interrupt_fade * static_cast<double>(core::audio::k_mixer_sample_rate))));
            m_fading.push_back(std::move(playing));
        }
    }

    std::uint64_t dialogue_system::say(std::string_view id, const dialogue_say_options& options)
    {
        const auto found = m_lines.find(std::string{id});
        if (found == m_lines.end())
        {
            LOG_WRN("dialogue: no line '%.*s' to say", static_cast<int>(id.size()), id.data());
            return 0;
        }
        auto next = std::make_unique<play>();
        next->line = found->second;
        next->channel = options.channel.empty() ? next->line->channel : options.channel;
        next->options = options;
        if (options.speaker != nullptr)
        {
            next->speaker = options.speaker->handle();
            next->spatial = true;
            next->world = options.speaker->world_position();
        }

        std::unique_ptr<channel_state>& slot = m_channels[next->channel];
        if (slot == nullptr)
        {
            slot = std::make_unique<channel_state>();
        }
        channel_state& channel = *slot;
        const std::uint8_t priority = next->line->priority;
        if (channel.current != nullptr && priority < channel.current->line->priority && next->line->droppable)
        {
            return 0;
        }
        next->id = m_next_id++;
        const std::uint64_t handle = next->id;
        if (channel.current == nullptr)
        {
            start(channel, std::move(next));
        }
        else if (priority > channel.current->line->priority)
        {
            interrupt(channel, next->line->id);
            if (channel.current != nullptr)
            {
                // A listener of the interruption said a line on this channel: this one is next.
                channel.queue.push_front(std::move(next));
            }
            else
            {
                start(channel, std::move(next));
            }
        }
        else
        {
            // Behind every waiting line of its priority or above.
            const auto at = std::find_if(channel.queue.begin(),
                                         channel.queue.end(),
                                         [priority](const std::unique_ptr<play>& waiting)
                                         { return waiting->line->priority < priority; });
            channel.queue.insert(at, std::move(next));
        }
        return handle;
    }

    void dialogue_system::stop(std::string_view name)
    {
        const auto found = m_channels.find(name);
        if (found == m_channels.end())
        {
            return;
        }
        channel_state& channel = *found->second;
        interrupt(channel, std::string{});
        std::deque<std::unique_ptr<play>> waiting = std::move(channel.queue);
        channel.queue.clear();
        if (m_events != nullptr)
        {
            for (const std::unique_ptr<play>& line : waiting)
            {
                m_events->emit<dialogue_line_interrupted>(
                    dialogue_line_interrupted{line->id, line->line->id, line->channel, std::string{}});
            }
        }
    }

    void dialogue_system::stop_all()
    {
        std::vector<std::string> names;
        names.reserve(m_channels.size());
        for (const auto& [name, channel] : m_channels)
        {
            names.push_back(name);
        }
        for (const std::string& name : names)
        {
            stop(name);
        }
    }

    std::string dialogue_system::current(std::string_view name) const
    {
        const auto found = m_channels.find(name);
        return found != m_channels.end() && found->second->current != nullptr ? found->second->current->line->id
                                                                              : std::string{};
    }

    std::size_t dialogue_system::queued(std::string_view name) const
    {
        const auto found = m_channels.find(name);
        return found != m_channels.end() ? found->second->queue.size() : 0;
    }

    void dialogue_system::relocalize()
    {
        for (const auto& [name, channel] : m_channels)
        {
            if (channel->current != nullptr)
            {
                emit_started(*channel->current, true);
            }
        }
    }

    void dialogue_system::update(double seconds)
    {
        // The interrupted lines fade out, then stop.
        for (auto fading = m_fading.begin(); fading != m_fading.end();)
        {
            play& line = **fading;
            line.fade_left -= seconds;
            if (line.fade_left <= 0.0 || !m_mixer->is_playing(line.voice))
            {
                m_mixer->stop(line.voice);
                fading = m_fading.erase(fading);
                continue;
            }
            m_mixer->set_gain(line.voice, line.options.gain * static_cast<float>(line.fade_left / k_interrupt_fade));
            ++fading;
        }

        for (const auto& [name, slot] : m_channels)
        {
            channel_state& channel = *slot;
            if (channel.current == nullptr)
            {
                if (!channel.queue.empty())
                {
                    std::unique_ptr<play> next = std::move(channel.queue.front());
                    channel.queue.pop_front();
                    start(channel, std::move(next));
                }
                continue;
            }
            play& playing = *channel.current;
            playing.elapsed += seconds;
            const bool voiced = playing.voice.valid();
            if (voiced && playing.spatial)
            {
                if (const node* speaker = playing.speaker.get())
                {
                    playing.world = speaker->world_position();
                }
                m_mixer->set_position(playing.voice, m_mixer->local_position(playing.world));
            }
            // A voiced line ends with its voice; its duration and a second's slack bound a voice held virtual.
            const bool finished = voiced
                                      ? !m_mixer->is_playing(playing.voice) || playing.elapsed >= playing.duration + 1.0
                                      : playing.elapsed >= playing.duration;
            if (!finished)
            {
                continue;
            }
            if (voiced)
            {
                m_mixer->stop(playing.voice);
            }
            std::unique_ptr<play> ended = std::move(channel.current);
            if (m_events != nullptr)
            {
                m_events->emit<dialogue_line_finished>(
                    dialogue_line_finished{ended->id, ended->line->id, ended->channel});
            }
            // A listener of the end may have said a line on this channel already.
            if (channel.current == nullptr && !channel.queue.empty())
            {
                std::unique_ptr<play> next = std::move(channel.queue.front());
                channel.queue.pop_front();
                start(channel, std::move(next));
            }
        }
    }
} // namespace runtime
