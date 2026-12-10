// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file dialogue.hpp
 * @brief Plays spoken lines (assets/dialogue.hpp) on the mixer's voice bus,
 *        one at a time on each channel by priority, in the locale shown, and
 *        tells the UI what to show as a subtitle through the event bus.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <core/audio/audio_types.hpp>
#include <core/export.hpp>
#include <core/subscription.hpp>
#include <runtime/node_handle.hpp>

namespace core
{
    struct audio;
    struct audio_clip;
    struct event_bus;
} // namespace core

namespace assets
{
    struct asset_database;
    struct dialogue;
    struct dialogue_line;
} // namespace assets

namespace runtime
{
    class localization;
    struct node;

    /**
     * @brief A line began, or the locale changed while it plays
     *        (@c relocalized): what a subtitle shows. Emitted on the event
     *        bus; the scripts hear it as @c "dialogue_line_started", with a
     *        table of these fields.
     */
    struct dialogue_line_started
    {
        /** @brief The play's handle, as @ref dialogue_system::say returned it. */
        std::uint64_t id{0};
        std::string line;
        std::string channel;
        /** @brief The speaker's name in the locale shown; empty for a line with no speaker. */
        std::string speaker;
        /** @brief The line's text in the locale shown. */
        std::string text;
        /** @brief How long the line lasts, in seconds. */
        double duration{0.0};
        /** @brief How long it has played, in seconds: 0 as it begins. */
        double elapsed{0.0};
        /** @brief Sent again for a change of locale while the line plays. */
        bool relocalized{false};
        /** @brief The node the line is spoken from; empty for a line in no place. */
        node_handle speaker_node;
        /** @brief The path of the audio that speaks it (a VFS path); empty for a silent line. */
        std::string audio;
        /** @brief The mixer's voice that speaks it; not valid for a silent line. */
        core::audio_voice_id voice;
        /** @brief The clip of that audio; null for a silent line. */
        std::shared_ptr<const core::audio_clip> clip;
    };

    /** @brief A line played to its end (@c "dialogue_line_finished"). */
    struct dialogue_line_finished
    {
        std::uint64_t id{0};
        std::string line;
        std::string channel;
    };

    /**
     * @brief A line was cut short (@c "dialogue_line_interrupted"): by a line
     *        of a higher priority, whose id @c by names, or by a stop
     *        (@c by empty). A line taken out of a channel's queue unplayed is
     *        reported the same way.
     */
    struct dialogue_line_interrupted
    {
        std::uint64_t id{0};
        std::string line;
        std::string channel;
        std::string by;
    };

    /** @brief How @ref dialogue_system::say plays a line. */
    struct dialogue_say_options
    {
        /** @brief The node the line is spoken from, spatial, following it; null for a line in no place (2D). */
        node* speaker{nullptr};
        /** @brief The channel to play on; the line's own when empty. */
        std::string channel;
        /** @brief A spatial line's distances: full volume within the first, silent beyond the second. */
        float min_distance{2.0f};
        float max_distance{40.0f};
        float gain{1.0f};
    };

    /**
     * @brief The game's spoken lines: every dialogue file the asset database
     *        lists, played on channels.
     *
     * A channel (@c "main", @c "barks", any name a line or a call gives)
     * plays one line at a time. A line said while its channel plays another
     * of a lower priority interrupts it: the playing line fades out over
     * @ref k_interrupt_fade seconds and the new one starts at once. One of an
     * equal priority waits in the channel's queue, behind the lines of its
     * priority or above; one of a lower priority waits too, unless its line
     * is @c droppable, when it is dropped. A line ends when its audio does,
     * or after its duration for a silent line, and the next in the queue
     * starts in the same update.
     *
     * A line's audio is the first file of its candidates
     * (@c assets::dialogue_audio_candidates, the locale shown and its
     * fallbacks, then the default locale's) that is there, as the asset
     * database or the VFS sees it; with none it is silent. Its text and its
     * speaker's name come from the string tables in the locale shown; a
     * change of locale while it plays sends @ref dialogue_line_started
     * again, @c relocalized, with the new text (the audio plays on).
     *
     * The lines play on the mixer's voice bus on real time, whatever the
     * time scale. Main thread only; the engine owns one
     * (@c engine_services::dialogue) and updates it every frame in the
     * audio stage.
     */
    class ALPHA_API dialogue_system
    {
    public:
        /** @brief Whether a file (a VFS path) is there to play; through the VFS unless given. */
        using path_exists = std::function<bool(const std::string& path)>;
        /** @brief Loads the clip of a path; the mixer's @c load_clip unless given. */
        using clip_loader = std::function<std::shared_ptr<core::audio_clip>(const std::string& path)>;

        /** @brief How long an interrupted or stopped line fades out, in seconds. */
        static constexpr double k_interrupt_fade = 0.15;

        /**
         * @param mixer   The mixer the lines play on; null to show the lines' text alone, each for its text's time.
         * @param events  Where the lines' events go, and where the locale's changes are heard; null for nowhere.
         * @param strings The text of the lines and their speakers; null to show the keys.
         */
        dialogue_system(core::audio* mixer,
                        core::event_bus* events,
                        const localization* strings,
                        path_exists exists = {},
                        clip_loader load = {});
        ~dialogue_system();

        dialogue_system(const dialogue_system&) = delete;
        dialogue_system& operator=(const dialogue_system&) = delete;
        dialogue_system(dialogue_system&&) = delete;
        dialogue_system& operator=(dialogue_system&&) = delete;

        /** @brief Reads every dialogue file @p database lists (each failure logged); the number read. */
        std::size_t load(const assets::asset_database& database);

        /** @brief Adds @p dialogue's lines, @p source naming it in the log; a line whose id is taken keeps the first.
         */
        void add(const assets::dialogue& dialogue, std::string_view source);

        /** @brief The line @p id names, or null. */
        const assets::dialogue_line* find(std::string_view id) const;

        /**
         * @brief Plays the line @p id names as the class notes say.
         * @return The play's handle, which its events carry; 0 (logged) for
         *         an unknown line, and 0 for a line dropped.
         */
        std::uint64_t say(std::string_view id, const dialogue_say_options& options = {});

        /** @brief Fades out the line @p channel plays and empties its queue, each reported interrupted. */
        void stop(std::string_view channel);

        /** @brief @ref stop for every channel. */
        void stop_all();

        /** @brief The id of the line @p channel plays, or empty. */
        std::string current(std::string_view channel) const;

        /** @brief The lines waiting on @p channel. */
        std::size_t queued(std::string_view channel) const;

        /** @brief Moves every channel on by @p seconds of real time: ends lines, starts the next, follows speakers. */
        void update(double seconds);

    private:
        struct play;
        struct channel_state;

        void start(channel_state& channel, std::unique_ptr<play> next);
        void interrupt(channel_state& channel, const std::string& by);
        void emit_started(const play& playing, bool relocalized) const;
        std::string text_of(const std::string& key) const;
        std::shared_ptr<core::audio_clip> audio_of(const assets::dialogue_line& line, std::string& path);
        void relocalize();

        core::audio* m_mixer{nullptr};
        core::event_bus* m_events{nullptr};
        const localization* m_strings{nullptr};
        path_exists m_exists;
        clip_loader m_load;
        std::unordered_map<std::string, std::shared_ptr<const assets::dialogue_line>> m_lines;
        std::map<std::string, std::unique_ptr<channel_state>, std::less<>> m_channels;
        std::vector<std::unique_ptr<play>> m_fading;
        std::uint64_t m_next_id{1};
        core::subscription m_locale_listener;
    };
} // namespace runtime
