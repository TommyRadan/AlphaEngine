// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file sound_player.hpp
 * @brief Plays sound containers (assets/sound_container.hpp) over
 *        @c core::audio: each play is one instance, behind one handle, of
 *        the voices its tree chose.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <core/audio/audio_types.hpp>
#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>

namespace core
{
    struct audio;
    struct audio_graph_program;
    class audio_graph_instance;
} // namespace core

namespace assets
{
    struct sound_container;
    struct sound_node;
    struct sound_range;
} // namespace assets

namespace runtime
{
    /**
     * @brief Names one play of a sound container (@ref sound_player::play): a
     *        default one (@c generation 0) names none, and a stale one, of an
     *        instance that ended, reads as ended.
     */
    struct sound_instance_id
    {
        std::uint32_t index{0};
        std::uint32_t generation{0};

        bool valid() const noexcept
        {
            return generation != 0;
        }
    };

    /** @brief The blend parameters and switch values a play of a sound container starts with. */
    struct sound_controls
    {
        std::unordered_map<std::string, float> parameters;
        std::unordered_map<std::string, std::string> switches;
    };

    /**
     * @brief The choices a container's random and sequence nodes make, play
     *        after play, from a seed: which child a random node plays (by
     *        weight, never one of its last @c avoid_repeat, or a shuffled bag
     *        of its children), which a step sequence plays next and which a
     *        switch plays for a value. Device-free; one per container, so its
     *        history spans every source that plays it.
     */
    class ALPHA_API sound_selection
    {
    public:
        explicit sound_selection(std::uint64_t seed = 1) noexcept;

        /** @brief The child of random node @p node to play now (see the class notes). */
        std::size_t choose_random(const assets::sound_node& node);

        /** @brief The child of step sequence @p node to play now: the one after the last, from the first. */
        std::size_t next_in_sequence(const assets::sound_node& node);

        /**
         * @brief The child of switch node @p node to play for the switch's
         *        @p value: the one whose case it is, else the one whose case is
         *        the node's default; nothing when neither is.
         */
        static std::optional<std::size_t> choose_case(const assets::sound_node& node, std::string_view value) noexcept;

        /** @brief A value drawn uniformly from @p range. */
        float draw(const assets::sound_range& range) noexcept;

    private:
        // The next of the generator's numbers (splitmix64, the same on every platform).
        std::uint64_t next() noexcept;
        // A number drawn uniformly from [0, 1).
        double unit() noexcept;

        struct random_state
        {
            // The children chosen last, newest last, at most the node's window.
            std::vector<std::size_t> recent;
            // A shuffling node's children not yet played in this round.
            std::vector<std::size_t> bag;
        };

        std::uint64_t m_state;
        std::unordered_map<const assets::sound_node*, random_state> m_random;
        std::unordered_map<const assets::sound_node*, std::size_t> m_steps;
    };

    /**
     * @brief Plays sound containers through a mixer, each play an instance:
     *        the voices its tree chose, started when their delays run out, a
     *        chained sequence's next child after its gap, a blend's voices
     *        turned up and down as its parameter moves.
     *
     * The instance plays as @c params of @ref play say (spatial or not, its
     * position, distance curve, bus, gain, pitch, priority and concurrency
     * group), each voice varied as the nodes above its clip say
     * (assets/sound_container.hpp). A spatial instance keeps its world
     * position in doubles, the one @c params.position gives in the mixer's frame
     * at @ref play or the one @ref set_position gives, and hands its voices that
     * position relative to the mixer's origin, again whenever the origin has
     * moved. A switch reads its value from the
     * instance (@ref set_switch), else from the player's globals
     * (@ref set_global_switch); a blend its parameter from the instance
     * (@ref set_parameter, 0 until set). An instance ends once its voices
     * have ended and nothing of it waits to start; a looping clip keeps it
     * playing until @ref stop. Containers load through the VFS (@ref load),
     * each once while held, and the clips they name through the mixer, kept
     * while their container is played. Main thread only; the engine owns
     * one (@c engine_services::sounds) and updates it every frame in the
     * audio stage, before the mixer.
     */
    class ALPHA_API sound_player
    {
    public:
        /**
         * @brief Maps a reference to a container or a clip (a VFS path, or an
         *        asset's GUID) to the VFS path read; empty for one that names
         *        nothing.
         */
        using reference_resolver = std::function<std::string(const std::string& reference)>;

        /** @param resolve Maps references to paths; unset, a reference is read as a path. */
        explicit sound_player(core::audio& mixer, reference_resolver resolve = {});
        ~sound_player();

        sound_player(const sound_player&) = delete;
        sound_player& operator=(const sound_player&) = delete;
        sound_player(sound_player&&) = delete;
        sound_player& operator=(sound_player&&) = delete;

        /**
         * @brief The container @p reference names, read and parsed on a miss
         *        and kept while held; null (logged) when it cannot be read or
         *        is no container.
         */
        std::shared_ptr<const assets::sound_container> load(const std::string& reference);

        /**
         * @brief The program of the audio graph @p reference names
         *        (assets/audio_graph.hpp), read and compiled on a miss and kept
         *        while held; null (logged) when it cannot be read or does not
         *        compile.
         */
        std::shared_ptr<const core::audio_graph_program> load_graph(const std::string& reference);

        /**
         * @brief A new instance of @p program for a voice to play
         *        (@c core::audio_play_params::graph), its clips loaded through
         *        the mixer (a streamed one plays silence, logged), seeded from
         *        the player's seed; null for a null program.
         */
        std::shared_ptr<core::audio_graph_instance>
        instantiate_graph(const std::shared_ptr<const core::audio_graph_program>& program);

        /**
         * @brief Plays @p container as @p params say (its clip unused), its
         *        blends and switches reading @p controls until changed.
         * @return The instance, or an invalid id when @p container is null or
         *         its tree started nothing (a switch with no child for its
         *         value, clips that do not load or that a limit refused).
         */
        sound_instance_id play(const std::shared_ptr<const assets::sound_container>& container,
                               const core::audio_play_params& params,
                               const sound_controls& controls = {});

        /** @brief Stops every voice of @p id and anything of it still to start. */
        void stop(sound_instance_id id);

        /** @brief Stops every instance. */
        void stop_all();

        /** @brief Whether @p id names an instance still playing or waiting to start a voice. */
        bool is_playing(sound_instance_id id) const;

        /** @brief Sets @p id's value of the blend parameter @p name, from the next @ref update. */
        void set_parameter(sound_instance_id id, const std::string& name, float value);

        /** @brief @p id's value of the blend parameter @p name: 0 until set, or for an unknown instance. */
        float parameter(sound_instance_id id, const std::string& name) const;

        /** @brief Sets @p id's own value of the switch @p name, which its switches read from the next choice. */
        void set_switch(sound_instance_id id, const std::string& name, const std::string& value);

        /** @brief Sets the value every instance's switch @p name reads where the instance sets none of its own. */
        void set_global_switch(const std::string& name, const std::string& value);

        /** @brief The global value of the switch @p name; empty when unset. */
        std::string global_switch(const std::string& name) const;

        /**
         * @brief Moves @p id's voices, and those it starts later, to the world
         *        position @p position, which each reaches the mixer relative to
         *        its origin (@c core::audio::local_position) as it is then.
         */
        void set_position(sound_instance_id id, const core::math::dvec3& position);

        /**
         * @brief Gives @p id's voices, and those it starts later, the velocity
         *        and facing @p velocity and @p direction (@c core::audio::set_motion).
         */
        void set_motion(sound_instance_id id, const core::math::vec3& velocity, const core::math::vec3& direction);

        /** @brief Gives @p id's voices, and those it starts later, @p shape (@c core::audio::set_shape). */
        void set_shape(sound_instance_id id, const core::audio_spatial_shape& shape);

        /** @brief The Doppler ratio of @p id's first voice playing (@c core::audio::doppler_rate); 1 for none. */
        float doppler_rate(sound_instance_id id) const;

        /** @brief Gives @p id the gain @p gain in place of the one it was played with, under what its tree gives. */
        void set_gain(sound_instance_id id, float gain);

        /** @brief Pauses (true) or resumes @p id: its voices, its delays and its gaps hold still. */
        void set_paused(sound_instance_id id, bool paused);

        /** @brief @p id's voices playing now. */
        std::vector<core::audio_voice_id> voices(sound_instance_id id) const;

        /** @brief The instances playing. */
        std::size_t instance_count() const noexcept;

        /** @brief Seeds the choices and variations of containers played from now on. */
        void set_seed(std::uint64_t seed) noexcept;

        /**
         * @brief Ends the instances whose voices ended, starts what waited
         *        @p delta_seconds of real time, at the mixer's time scale
         *        unless the instance plays unscaled and not at all while
         *        the mixer is suspended, for its delay or gap, and gives
         *        each blended voice its gain.
         */
        void update(double delta_seconds);

    private:
        struct container_state;
        struct instance;
        struct variation;
        struct blend_link;

        // Starts @p node of @p record's container under @p group: varies it, then dispatches it, or queues it
        // for its delay.
        void start(instance& record,
                   const assets::sound_node& node,
                   variation varied,
                   const std::vector<blend_link>& blends,
                   std::uint32_t group);
        // What @p node does once its delay is over.
        void dispatch(instance& record,
                      const assets::sound_node& node,
                      const variation& varied,
                      const std::vector<blend_link>& blends,
                      std::uint32_t group);
        void start_clip(instance& record,
                        const assets::sound_node& node,
                        const variation& varied,
                        const std::vector<blend_link>& blends,
                        std::uint32_t group);
        // The gain a voice under @p blends has in @p record from its blends' parameters.
        static float blend_gain(const instance& record, const std::vector<blend_link>& blends);
        // Whether anything of group @p group of @p record still plays or waits.
        static bool group_alive(const instance& record, std::uint32_t group);
        instance* resolve(sound_instance_id id);
        const instance* resolve(sound_instance_id id) const;
        container_state& state_of(const std::shared_ptr<const assets::sound_container>& container);
        std::string path_of(const std::string& reference) const;

        core::audio* m_mixer;
        reference_resolver m_resolve;
        std::uint64_t m_seed{1};
        std::unordered_map<std::string, std::weak_ptr<const assets::sound_container>> m_containers;
        std::unordered_map<std::string, std::weak_ptr<const core::audio_graph_program>> m_graphs;
        std::unordered_map<const assets::sound_container*, std::unique_ptr<container_state>> m_states;
        std::vector<std::unique_ptr<instance>> m_instances;
        std::unordered_map<std::string, std::string> m_global_switches;
    };
} // namespace runtime
