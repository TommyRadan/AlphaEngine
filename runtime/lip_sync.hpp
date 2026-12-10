// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file lip_sync.hpp
 * @brief The engine's lip sync: each dialogue line spoken from a node moves
 *        the mouth of the face on it, with its viseme track or,
 *        without one, visemes estimated from its audio, following the
 *        voice's place in the mixer. With the engine's audio only.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <assets/viseme_track.hpp>
#include <core/audio/audio_types.hpp>
#include <core/export.hpp>
#include <core/subscription.hpp>
#include <runtime/node_handle.hpp>

namespace core
{
    struct audio;
    struct event_bus;
} // namespace core

namespace runtime
{
    struct animator_component;
    struct node;

    /**
     * @brief Moves the faces of the dialogue lines' speakers.
     *
     * When a line starts (@c runtime::dialogue_line_started) from a speaker
     * node, the first animator on that node or under it, depth first, plays
     * it on its face (@c animator_component::play_line): the viseme track at
     * the line's audio path with its extension replaced by @c .visemes.json
     * (assets/viseme_track.hpp, which the cook writes), read once while
     * held, else visemes estimated from the clip's samples
     * (@c assets::estimate_visemes; a streamed clip, whose samples are not in
     * memory, moves nothing). Each @ref update hands the face the voice's
     * place in the mixer, so the mouth stays with the sound however the
     * frames fall; when the line finishes or is cut short the mouth eases
     * back. A line in no place, or whose speaker has no animator, moves no
     * face. Main thread only; the engine owns one and updates it in the
     * audio stage after the dialogue.
     */
    class ALPHA_API lip_sync_system
    {
    public:
        /** @brief Reads the viseme track at a VFS path, or null; through the VFS unless given. */
        using track_loader = std::function<std::shared_ptr<const assets::viseme_track>(const std::string& path)>;

        /**
         * @param mixer  The mixer whose voices the faces follow; null to follow each line's own clock.
         * @param events Where the dialogue's events are heard.
         */
        lip_sync_system(core::audio* mixer, core::event_bus* events, track_loader load = {});
        ~lip_sync_system();

        lip_sync_system(const lip_sync_system&) = delete;
        lip_sync_system& operator=(const lip_sync_system&) = delete;
        lip_sync_system(lip_sync_system&&) = delete;
        lip_sync_system& operator=(lip_sync_system&&) = delete;

        /** @brief Hands each speaking face its voice's place. */
        void update();

        /** @brief How many lines move a face now. */
        std::size_t speaking() const noexcept
        {
            return m_lines.size();
        }

        /** @brief How many of those play a viseme track, the rest an estimate. */
        std::size_t tracked() const noexcept;

        /** @brief The first animator on @p speaker or under it, depth first; null for none. */
        static animator_component* face_of(node& speaker);

    private:
        struct line
        {
            std::uint64_t id{0};
            node_handle face;
            core::audio_voice_id voice;
            bool tracked{false};
        };

        void started(std::uint64_t id,
                     const node_handle& speaker,
                     const std::string& audio,
                     core::audio_voice_id voice,
                     const std::shared_ptr<const core::audio_clip>& clip);
        void ended(std::uint64_t id);
        std::shared_ptr<const assets::viseme_track> track_at(const std::string& path);

        core::audio* m_mixer{nullptr};
        track_loader m_load;
        std::vector<line> m_lines;
        std::map<std::string, std::weak_ptr<const assets::viseme_track>> m_tracks;
        core::subscription m_started;
        core::subscription m_finished;
        core::subscription m_interrupted;
    };

} // namespace runtime
