// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file sequence_player_component.hpp
 * @brief Plays a sequence (assets/sequence.hpp) — a cutscene's timeline —
 *        on the nodes of its scene.
 */

#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <assets/sequence.hpp>
#include <core/export.hpp>
#include <runtime/node_handle.hpp>

namespace assets
{
    struct asset_database;
}

namespace runtime
{
    struct node;
    struct scene_manager;

    /**
     * @brief The priority a sequence's camera key gives the camera it cuts
     *        to while the sequence plays: above a game's own cameras, below
     *        the editor's camera (@c 1 << 20), so a tool keeps its view.
     */
    inline constexpr int sequence_camera_priority = 1 << 16;

    /**
     * @brief What a sequence's event key emits on the engine's event bus as
     *        a playing sequence passes it; the scripts hear it as the event
     *        it names (@c events.on), with a table of @c sequence (the
     *        player's node) and @c time as the payload.
     */
    struct sequence_event
    {
        /** @brief The node of the player playing the sequence. */
        node* player{nullptr};
        /** @brief The event the key names. */
        std::string_view name;
        /** @brief The key's time, in seconds. */
        float time{0.0f};
    };

    /**
     * @brief Plays a sequence on the nodes of its node's scene, which its
     *        tracks name: the engine's @c sequences system advances it once
     *        per frame of game time, in the update stage after the scripts'
     *        updates (so it has the last word on what it drives), while its
     *        node is effectively active.
     *
     * Each frame it plays, it poses the tracks that hold a state (a node's
     * transform and active flag, the camera that renders) at its time, and
     * fires the keys of the trigger tracks (animation clips, sounds, events)
     * its time passed since the last frame. A camera key raises the camera
     * node it names to @ref sequence_camera_priority with a cut (no
     * temporal blend from the shot before) and puts the camera it raised
     * before back to its own priority; stopping, finishing or destroying the
     * player puts every camera it raised back, so the game's camera renders
     * again. A sequence that reaches its end stops there, holding its last
     * pose, or starts again from 0 when it loops.
     *
     * Registered as @c "sequence_player": its @c sequence (a
     * @c .sequence.json asset), @c autoplay (playing from its first frame),
     * @c loop and @c speed.
     */
    struct ALPHA_API sequence_player_component
    {
        sequence_player_component() = default;
        explicit sequence_player_component(std::shared_ptr<const assets::sequence> sequence,
                                           std::string reference = {});
        ~sequence_player_component();

        sequence_player_component(const sequence_player_component& other);
        sequence_player_component& operator=(const sequence_player_component& other);
        sequence_player_component(sequence_player_component&& other) noexcept;
        sequence_player_component& operator=(sequence_player_component&& other) noexcept;

        void on_attach(node& owner);
        void on_destroy();
        void on_active_changed(node& owner, bool active);

        /** @brief The sequence it plays, or @c nullptr. */
        const std::shared_ptr<const assets::sequence>& sequence() const noexcept
        {
            return m_sequence;
        }

        /** @brief The asset reference a scene file saves; empty for a sequence made in code. */
        const std::string& reference() const noexcept
        {
            return m_reference;
        }

        /**
         * @brief Plays @p sequence in place of the one it plays, stopped at 0
         *        (playing from its next frame when it autoplays); @p reference
         *        names its asset.
         */
        void set_sequence(std::shared_ptr<const assets::sequence> sequence, std::string reference = {});

        /** @brief Whether it starts playing on its first frame. */
        bool autoplay() const noexcept
        {
            return m_autoplay;
        }

        void set_autoplay(bool autoplay) noexcept
        {
            m_autoplay = autoplay;
        }

        /** @brief Whether it starts again from 0 at its end rather than stopping. */
        bool loop() const noexcept
        {
            return m_loop;
        }

        void set_loop(bool loop) noexcept
        {
            m_loop = loop;
        }

        /** @brief How many seconds of the sequence a second of game time plays. */
        float speed() const noexcept
        {
            return m_speed;
        }

        /** @brief Sets the speed; a negative one is taken as 0. */
        void set_speed(float speed) noexcept;

        /** @brief Plays from where it is, from 0 when it has finished; nothing without a sequence. */
        void play();

        /** @brief Stops advancing, holding its time and pose. */
        void pause() noexcept;

        /** @brief Stops, back at 0, and puts the cameras it raised back; the nodes keep their pose. */
        void stop();

        /**
         * @brief Moves to @p time (clamped to the sequence), posing its state
         *        tracks there at once; the trigger keys before it do not fire,
         *        those after it fire as it plays on.
         */
        void seek(float time);

        bool playing() const noexcept
        {
            return m_playing;
        }

        /** @brief Its time, in seconds from the start. */
        float time() const noexcept
        {
            return m_time;
        }

        /** @brief The sequence's length in seconds; 0 without one. */
        float length() const noexcept
        {
            return m_sequence != nullptr ? m_sequence->length : 0.0f;
        }

        /** @brief Advances it for @p owner by @p delta_seconds; what the engine's system calls. */
        void tick(node& owner, float delta_seconds);

    private:
        // Poses the state tracks at the time, the cameras included.
        void pose(node& owner);
        // Fires the trigger keys after @p from and at or before @p to.
        void fire(node& owner, float from, float to);
        // Raises the camera node @p name, putting back the one raised before.
        void cut_to(node& owner, const std::string& name);
        // Puts every camera it raised back to its own priority.
        void restore_cameras() noexcept;

        std::shared_ptr<const assets::sequence> m_sequence;
        std::string m_reference;
        node_handle m_owner;
        float m_time{0.0f};
        // The time the trigger keys have fired up to; below 0 before the first frame, so keys at 0 fire.
        float m_fired_to{-1.0f};
        float m_speed{1.0f};
        bool m_autoplay{false};
        bool m_loop{false};
        bool m_playing{false};
        bool m_started{false};
        // The camera it raised, its own priority, and the camera node's name.
        node_handle m_camera;
        int m_camera_priority{0};
        std::string m_camera_name;
    };

    /**
     * @brief Loads the sequence the asset @p reference names: a GUID (32 hex
     *        digits) looked up in @p database, or else a VFS path. Null, with
     *        @p error set when non-null, when it cannot be read or is not a
     *        sequence.
     */
    ALPHA_API std::shared_ptr<const assets::sequence> load_sequence(std::string_view reference,
                                                                    const assets::asset_database* database = nullptr,
                                                                    std::string* error = nullptr);

    /**
     * @brief Poses the transform and active tracks of @p sequence at @p time
     *        on the nodes of @p owner's scene they name, as a player does,
     *        without playing it or touching a camera (a tool scrubbing it, in
     *        edit mode); a track whose node the scene lacks is skipped.
     * @return The camera node the sequence's camera tracks name at
     *         @p time, empty for none.
     */
    ALPHA_API std::string pose_sequence(node& owner, const assets::sequence& sequence, float time);

    /**
     * @brief Advances every sequence player of every enabled scene of
     *        @p scenes by @p delta_seconds, its node effectively active and
     *        not being destroyed: the engine's @c sequences system.
     */
    ALPHA_API void tick_sequence_players(scene_manager& scenes, float delta_seconds);
} // namespace runtime
