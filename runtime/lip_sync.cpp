// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "dialogue"

#include <runtime/lip_sync.hpp>

#include <algorithm>
#include <utility>

#include <core/audio/audio.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/animation/lip_sync.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/dialogue.hpp>
#include <runtime/node.hpp>

namespace runtime
{
    lip_sync_system::lip_sync_system(core::audio* mixer, core::event_bus* events, track_loader load)
        : m_mixer{mixer}, m_load{std::move(load)}
    {
        if (events == nullptr)
        {
            return;
        }
        m_started = events->subscribe<dialogue_line_started>(
            [this](const dialogue_line_started& event)
            {
                if (!event.relocalized)
                {
                    started(event.id, event.speaker_node, event.audio, event.voice, event.clip);
                }
            });
        m_finished =
            events->subscribe<dialogue_line_finished>([this](const dialogue_line_finished& event) { ended(event.id); });
        m_interrupted = events->subscribe<dialogue_line_interrupted>([this](const dialogue_line_interrupted& event)
                                                                     { ended(event.id); });
    }

    lip_sync_system::~lip_sync_system() = default;

    namespace
    {
        // The first node at or under @p speaker, depth first, with an animator; null for none.
        node* face_node_of(node& speaker)
        {
            if (speaker.get_component<animator_component>() != nullptr)
            {
                return &speaker;
            }
            for (node* child : speaker.children())
            {
                if (node* found = face_node_of(*child))
                {
                    return found;
                }
            }
            return nullptr;
        }
    } // namespace

    animator_component* lip_sync_system::face_of(node& speaker)
    {
        node* found = face_node_of(speaker);
        return found != nullptr ? found->get_component<animator_component>() : nullptr;
    }

    std::size_t lip_sync_system::tracked() const noexcept
    {
        return static_cast<std::size_t>(
            std::count_if(m_lines.begin(), m_lines.end(), [](const line& l) { return l.tracked; }));
    }

    std::shared_ptr<const assets::viseme_track> lip_sync_system::track_at(const std::string& path)
    {
        if (const auto held = m_tracks.find(path); held != m_tracks.end())
        {
            if (std::shared_ptr<const assets::viseme_track> track = held->second.lock())
            {
                return track;
            }
        }
        std::shared_ptr<const assets::viseme_track> track;
        if (m_load)
        {
            track = m_load(path);
        }
        else if (core::default_vfs().exists(core::os::utf8_path(path)))
        {
            std::string error;
            track = animation::load_viseme_track(path, &error);
            if (track == nullptr)
            {
                LOG_WRN("lip sync: %s", error.c_str());
            }
        }
        m_tracks[path] = track;
        return track;
    }

    void lip_sync_system::started(std::uint64_t id,
                                  const node_handle& speaker,
                                  const std::string& audio,
                                  core::audio_voice_id voice,
                                  const std::shared_ptr<const core::audio_clip>& clip)
    {
        ended(id);
        node* place = speaker.get();
        node* at = place != nullptr ? face_node_of(*place) : nullptr;
        if (at == nullptr || audio.empty())
        {
            return;
        }
        animator_component& face = *at->get_component<animator_component>();
        line playing;
        playing.id = id;
        playing.face = at->handle();
        playing.voice = voice;
        const std::string track_path = assets::viseme_track_path(audio);
        if (std::shared_ptr<const assets::viseme_track> track = track_at(track_path))
        {
            face.play_line(std::move(track));
            playing.tracked = true;
            LOG_INF(
                "lip sync: '%s' speaks %s from its track %s", at->name().c_str(), audio.c_str(), track_path.c_str());
        }
        else if (clip != nullptr && !clip->samples.empty())
        {
            face.play_line_estimated(clip, clip->samples, core::audio::k_mixer_channels, clip->sample_rate);
            LOG_INF(
                "lip sync: '%s' speaks %s from visemes estimated from its audio", at->name().c_str(), audio.c_str());
        }
        else
        {
            return;
        }
        m_lines.push_back(playing);
    }

    void lip_sync_system::ended(std::uint64_t id)
    {
        const auto found = std::find_if(m_lines.begin(), m_lines.end(), [id](const line& l) { return l.id == id; });
        if (found == m_lines.end())
        {
            return;
        }
        if (node* at = found->face.get())
        {
            if (animator_component* face = at->get_component<animator_component>())
            {
                face->stop_line();
            }
        }
        m_lines.erase(found);
    }

    void lip_sync_system::update()
    {
        for (const line& playing : m_lines)
        {
            node* at = playing.face.get();
            animator_component* face = at != nullptr ? at->get_component<animator_component>() : nullptr;
            if (face == nullptr || m_mixer == nullptr || !playing.voice.valid() || !m_mixer->is_playing(playing.voice))
            {
                continue;
            }
            face->set_line_time(static_cast<float>(m_mixer->playback_position(playing.voice)));
        }
    }
} // namespace runtime
