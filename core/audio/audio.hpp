// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio.hpp
 * @brief Audio subsystem: software mixer, voices, listeners and clip cache,
 *        over a platform playback device and decoder.
 */

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <core/audio/audio_backend.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_effects.hpp>
#include <core/audio/audio_hrtf.hpp>
#include <core/audio/audio_speakers.hpp>
#include <core/audio/audio_types.hpp>
#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <core/spsc_queue.hpp>

namespace core
{
    struct audio_clip;
    class audio_impulse_response;
    class audio_stream;
    class async_io;

    /**
     * @brief Owns a fixed-voice-cap software mixer and a weak-ref cache of
     *        decoded @ref audio_clip assets, and feeds the playback device.
     *
     * Owned by @ref runtime::engine with the usual @c init / @c quit shape.
     * The device and the decoder are platform services handed in at
     * construction (@ref audio_output, @ref audio_decoder; the engine
     * passes the platform module's, from platform/audio_device.hpp), so
     * this subsystem is plain C++. @ref init opens the default playback device:
     * every clip is decoded and converted once, up front, to one fixed
     * mixer format (@ref k_mixer_sample_rate stereo float,
     * @ref k_mixer_channels channels), so a device that requests a
     * different native format is handled by the output's own conversion,
     * invisibly to every voice.
     *
     * **Threads.** The mix runs on the audio device's own thread: the device
     * pulls every block it plays through the render function @ref init
     * hands it, and the voices, the listener pose and the time scale the mix
     * reads belong to that thread alone. The public API is main-thread only
     * and never waits for the mixer: a call that changes a voice
     * (@ref play, @ref stop, @ref set_gain, ...) or the time scale, and the
     * frame's listener pose (@ref update), is posted to a lock-free command
     * queue that the mix drains before every block, and what the main thread
     * has to answer by itself — which voice slots are taken, @ref is_playing —
     * it keeps in its own mirror of the slots. A voice that reaches its end
     * is reported back through a per-slot atomic, so its slot frees up once
     * the mix has let go of it, and a clip handed to the mix is kept alive
     * until the mix has applied the command that stops its voice. A long
     * frame on the main thread therefore neither starves the device nor
     * costs frame time: changes take effect from the next block the device
     * asks for.
     *
     * **Time scale.** Voices play at the game's time scale
     * (@ref set_time_scale): every voice's playback rate — its pitch — is
     * multiplied by it, so slowed-down game time sounds slowed down, and at
     * 0 (paused) every voice holds its place and is silent while the device
     * keeps being fed. A voice played with @ref audio_play_params::unscaled
     * plays at real time whatever the scale (a tool's audition, a pause
     * menu). While the mixer is suspended (@ref set_suspended: the game's
     * window hidden or the application in the background) every voice,
     * unscaled ones too, holds its place in silence.
     *
     * **Graceful degradation.** A container or CI runner with no usable
     * playback device is expected, not exceptional: @ref init logs one
     * warning and leaves the subsystem with no device. Every playback call
     * still runs — clips still decode, @ref play still allocates and
     * advances a voice, listeners still attach and arbitrate — so game code
     * needs no "is audio available" branch of its own. With no device there
     * is no device thread either: @ref update applies the queued commands
     * and advances the voices itself, by the frame's real time, so nothing
     * is ever heard and nothing hangs or throws.
     *
     * **Formats.** WAV is decoded through the platform's decoder; Ogg Vorbis
     * and Ogg Opus, mono or stereo, through core's own
     * (@ref ogg_audio_decoder), told apart by their bytes rather than the
     * file's name, so a cooked file that stands in for a source
     * (@ref set_path_resolver) may be either.
     *
     * **Spatialization.** A spatial voice is placed against the active
     * listener as @ref set_spatialization says: panned between the two
     * channels by how far to the listener's side it is (the default), or,
     * with @c audio_spatialization::hrtf and a clip of a mono source,
     * rendered binaurally through a model of the head and the outer ear
     * (@ref compute_hrtf_cues, @ref hrtf_renderer), which needs the
     * listener's up axis as well as its right one. A stereo clip is panned
     * either way. A voice crossfades between the two over a block when the
     * mode changes while it plays.
     *
     * **Voice management.** @ref play gives a voice up to
     * @ref k_max_logical_voices at once, each with a priority
     * (@ref audio_play_params::priority). Only the most important hold a
     * slot of the mix, at most @ref max_voices (@ref set_max_voices, the
     * `audio.max_voices` setting); the rest are virtual: silent, their place
     * in the clip moving on by time, pitch and the time scale on the main
     * thread, and real again from that place, fading in over a block, once
     * they are important enough. A voice's importance, weighed in
     * @ref update and in @ref play, is its priority times how loud it is at
     * the active listener: its gain, its distance curve, its occlusion and
     * its buses' volumes. A voice that loses its slot fades out over a block
     * in it. A streamed voice gives up its ring while virtual and starts a
     * new one at its place when real again (@ref audio_stream::start_at).
     * Limits on how many voices play at once, a concurrency group's
     * (@ref define_concurrency) and a clip's
     * (@ref audio_play_params::clip_limit), stop a voice by their rule
     * (@ref audio_limit_rule), which fades out over a block, or refuse the new
     * one.
     *
     * **Scheduling.** The mix counts the frames it renders (@ref mix_frame).
     * A voice may start on a given frame of that clock
     * (@ref audio_play_params::start_frame), anywhere inside a block, silent
     * and holding its place until then, and end on one
     * (@ref audio_play_params::stop_frame, @ref set_stop_frame), so voices
     * scheduled for the same frame play in lock step. A frame the mix has
     * already rendered starts or ends a voice at the next block. To land on
     * a frame, schedule it further ahead of @ref mix_frame than the device's
     * buffer.
     */
    struct ALPHA_API audio
    {
        /**
         * @param output  The playback device @ref init opens; null leaves the
         *                subsystem without one (see "Graceful degradation").
         * @param decoder Decodes the files @ref load_clip reads; null makes
         *                every load fail.
         */
        audio(std::unique_ptr<audio_output> output, std::unique_ptr<audio_decoder> decoder);
        ~audio();

        audio(const audio&) = delete;
        audio& operator=(const audio&) = delete;
        audio(audio&&) = delete;
        audio& operator=(audio&&) = delete;

        /**
         * @brief Opens the default playback device, which from then on pulls
         *        the mix on its own thread. Never throws: a missing or
         *        unusable device is logged at @c WRN and leaves
         *        @ref is_available false.
         */
        void init();

        /** @brief Closes the device (if one was opened) and drops every voice, listener and cached clip. */
        void quit();

        /** @brief Whether a playback device is open; false means every call below is a harmless no-op. */
        bool is_available() const noexcept
        {
            return m_available;
        }

        /**
         * @brief Returns the clip decoded from @p path, decoding it on a miss.
         *
         * Reads @p path (or the file @ref set_path_resolver maps it to)
         * through @c core::default_vfs and decodes it, a WAV file
         * (@ref audio_decoder::decode_wav) converted to the mixer format, an
         * Ogg Vorbis or Opus file to stereo float at its own rate, once; the
         * result is cached (weak-ref, like @c texture_asset) by the VFS's
         * canonical identity, so a clip requested twice is decoded once and
         * freed as soon as its last handle drops. Unlike
         * @c asset_cache::load_texture this does not throw: a missing file
         * or a decode failure is logged and returns @c nullptr, which
         * @ref play (and @ref play_one_shot) already treat as "nothing to
         * play" — the safer default for a subsystem that must degrade
         * gracefully rather than take engine start-up down with it. Runs
         * whether or not a playback device is open: decoding needs no
         * device.
         *
         * A clip longer than the stream threshold (@ref set_stream_threshold)
         * in a format a stream plays (@ref wav_streamable, or Ogg Vorbis or
         * Opus) is not decoded:
         * the clip only says where its samples lie (@ref audio_clip::stream),
         * and every voice that plays it streams them from the file through a
         * ring of a couple of seconds (@ref audio_stream), read a chunk at a
         * time on the I/O thread (@ref set_io) and resampled by the mix, so
         * music and ambience cost the ring, not the whole decoded clip.
         */
        std::shared_ptr<audio_clip> load_clip(const std::filesystem::path& path);

        /**
         * @brief Loads the impulse response a convolution effect plays
         *        through (@c audio_effect_params::response) from @p path, a
         *        WAV or Ogg clip of one or two channels, decoded whole however
         *        long it is (never streamed), resampled to the mix's rate,
         *        trimmed and normalised (@ref audio_impulse_response). Cached
         *        by path like @ref load_clip while anything holds it.
         * @return The response, or null (logged) when the file cannot be read
         *         or decoded or is silent.
         */
        std::shared_ptr<const audio_impulse_response> load_impulse_response(const std::filesystem::path& path);

        /**
         * @brief Clips of at least @p seconds stream instead of decoding
         *        whole (see @ref load_clip), from the next load on; 0 never
         *        streams. 10 seconds until set.
         */
        void set_stream_threshold(double seconds) noexcept;

        /**
         * @brief Maps the path @ref load_clip is given to the file it reads:
         *        the engine maps a source asset to the file the cook wrote for
         *        it (asset_record::cooked), which may be in another format.
         *        The clip keeps the given path's identity (@c audio_clip::key).
         *        Unset, or empty, reads the path as given.
         */
        void set_path_resolver(std::function<std::filesystem::path(const std::filesystem::path&)> resolver);

        /**
         * @brief Tells how the clip at the path @ref load_clip is given is to be
         *        read, as its import settings say: the engine looks up the
         *        asset's meta. A clip it calls ambisonic must hold four
         *        channels (AmbiX: W, Y, Z, X, SN3D), which are kept, decoded
         *        whole or streamed, and played as a sound field
         *        (@ref audio_clip::ambisonic); without a resolver every clip
         *        is plain.
         */
        void set_clip_settings_resolver(std::function<audio_clip_settings(const std::filesystem::path&)> resolver);

        /**
         * @brief The I/O thread streamed clips read on; null (the default)
         *        reads them on the main thread in @ref update. It must outlive
         *        @ref quit.
         */
        void set_io(async_io* io) noexcept;

        /**
         * @brief Starts playing @p params on a new voice, real when one of
         *        the mix's slots is free within @ref max_voices or the voice
         *        is more important than a real one (which goes virtual), and
         *        virtual otherwise (see the class notes).
         *
         * The clip's limit (@ref audio_play_params::clip_limit) and the
         * concurrency group's (@ref audio_play_params::concurrency) are held
         * first, each stopping a voice by its rule or refusing this one. With
         * every one of the @ref k_max_logical_voices voices taken, the least
         * important voice of no higher priority is stopped for it.
         * @return A handle to the new voice, or an invalid one when
         *         @c params.clip is null/empty, its start offset is past the
         *         end of a clip that does not loop, a limit refused it, or no
         *         voice could be found for it (logged once).
         */
        audio_voice_id play(const audio_play_params& params);

        /** @brief Fire-and-forget 2D playback: @ref play with no loop and no handle kept. */
        void play_one_shot(const std::shared_ptr<audio_clip>& clip, float gain = 1.0f, float pan = 0.0f);

        /** @brief Stops and frees the voice named by @p id. No-op if invalid/already finished. */
        void stop(audio_voice_id id);

        /** @brief Pauses (true) or resumes (false) the voice named by @p id. No-op if invalid. */
        void set_paused(audio_voice_id id, bool paused);

        /**
         * @brief Whether @p id names a voice still playing (or paused), real
         *        or virtual. A voice that reached its end turns false once
         *        the mix has played its last frame; a stolen one at once.
         */
        bool is_playing(audio_voice_id id) const;

        /** @brief Whether @p id names a playing voice that is virtual: silent, holding no slot of the mix. */
        bool is_virtual(audio_voice_id id) const;

        /**
         * @brief How far voice @p id has played into its clip, in seconds of
         *        the clip: where the mix's last block left a real voice, where
         *        the main thread holds a virtual one; 0 for a voice of no clip
         *        (a graph's) or one that is not playing.
         */
        double playback_position(audio_voice_id id) const;

        /** @brief Gives voice @p id the priority @p priority (0 to 255), weighed from the next @ref update. */
        void set_priority(audio_voice_id id, std::uint8_t priority);

        /** @brief The voices playing now, real and virtual. */
        audio_voice_counts voice_counts() const noexcept;

        /**
         * @brief At most @p count voices are real, from the next @ref update:
         *        1 to @ref k_max_voices (clamped); @ref k_default_max_voices
         *        until set.
         */
        void set_max_voices(std::size_t count) noexcept;

        /**
         * @brief The mix's clock: the frames (at @ref k_mixer_sample_rate) the
         *        mix has rendered so far, as of its last block. A voice starts
         *        and stops on an exact frame of it
         *        (@ref audio_play_params::start_frame, @ref set_stop_frame); a
         *        frame a little ahead of it, more than the device's buffer,
         *        is one the mix has yet to render.
         */
        std::uint64_t mix_frame() const noexcept;

        /**
         * @brief Ends voice @p id on frame @p frame of the mix's clock (at
         *        once for a frame already passed; 0 takes the stop back).
         */
        void set_stop_frame(audio_voice_id id, std::uint64_t frame);

        /** @brief The most voices that are real at once (see @ref set_max_voices). */
        std::size_t max_voices() const noexcept
        {
            return m_max_real;
        }

        /**
         * @brief Defines the concurrency group @p name, or gives the one of
         *        that name @p rule: a voice played in it
         *        (@ref audio_play_params::concurrency) past
         *        @c rule.max_voices (at least 1) stops one of its voices by
         *        @c rule.rule or is refused.
         * @return The group's id; 0 (logged) for an empty name.
         */
        audio_concurrency_id define_concurrency(std::string_view name, const audio_concurrency& rule);

        /** @brief The concurrency group named @p name, or 0. */
        audio_concurrency_id find_concurrency(std::string_view name) const noexcept;

        /** @brief The rule of concurrency group @p id, or null for an unknown id. */
        const audio_concurrency* concurrency(audio_concurrency_id id) const noexcept;

        void set_gain(audio_voice_id id, float gain);
        void set_pitch(audio_voice_id id, float pitch);
        void set_pan(audio_voice_id id, float pan);
        void set_position(audio_voice_id id, const core::math::vec3& position);
        /** @brief Gives voice @p id a linear distance curve between @p min_distance and @p max_distance. */
        void set_attenuation(audio_voice_id id, float min_distance, float max_distance, float rolloff);
        /** @brief Gives voice @p id the distance attenuation @p attenuation, made usable by @ref sanitize. */
        void set_attenuation(audio_voice_id id, const audio_attenuation& attenuation);

        /**
         * @brief Muffles voice @p id, as a wall between it and the listener
         *        does: scales it by @p gain (0 to 1) and low-passes it at
         *        @p cutoff_hz (@ref k_open_cutoff or more leaves it open).
         *        The mix eases both to the new values over
         *        @ref k_occlusion_ease_seconds, so a change does not click; a
         *        voice starts open.
         */
        void set_occlusion(audio_voice_id id, float gain, float cutoff_hz);

        /**
         * @brief Gives spatial voice @p id its velocity, in metres a second, for
         *        Doppler, and the direction it faces, for its cone (a unit
         *        vector; zero for none). A voice starts with those its
         *        @ref audio_play_params give.
         */
        void set_motion(audio_voice_id id, const core::math::vec3& velocity, const core::math::vec3& direction);

        /** @brief Gives voice @p id its Doppler factor, cone, spread and air absorption (core/audio/audio_spatial.hpp).
         */
        void set_shape(audio_voice_id id, const audio_spatial_shape& shape);

        /**
         * @brief The playback-rate ratio Doppler gives voice @p id now, as the
         *        mix eases towards it (@c core::doppler_ratio of its and the
         *        active listener's positions and velocities); 1 for a voice
         *        that is not spatial, has no listener or is unknown.
         */
        float doppler_rate(audio_voice_id id) const;

        /**
         * @brief Sets the world's Doppler, the speed of sound and the scale
         *        every voice's factor is multiplied by (the @c audio
         *        settings' @c speed_of_sound and @c doppler_scale).
         */
        void set_doppler(const audio_doppler& doppler);

        /** @brief The world's Doppler, as @ref set_doppler set it. */
        const audio_doppler& doppler() const noexcept
        {
            return m_doppler;
        }

        /**
         * @brief Sets parameter @p index of graph voice @p id's program
         *        (@c audio_graph_program::parameter_index) to @p value, ramped
         *        across the next block it renders; kept while the voice is
         *        virtual.
         */
        void set_graph_parameter(audio_voice_id id, std::size_t index, float value);

        /** @brief Fires trigger @p index of graph voice @p id's program on the next block it renders. */
        void fire_graph_trigger(audio_voice_id id, std::size_t index);

        /**
         * @brief Sets the game time scale every voice but an unscaled one
         *        plays at (see the class notes): 1 plays voices as they are,
         *        0 pauses them. A negative scale is taken as 0.
         */
        void set_time_scale(float scale);

        /** @brief The time scale set through @ref set_time_scale. */
        float time_scale() const noexcept;

        /**
         * @brief Suspends or resumes the mix: while suspended every voice,
         *        an unscaled one too, holds its place in silence, as at a
         *        time scale of 0, and virtual voices stand still.
         */
        void set_suspended(bool suspended);

        /** @brief Whether the mix is suspended (@ref set_suspended). */
        bool suspended() const noexcept;

        // --- Buses -------------------------------------------------------
        //
        // Every voice mixes into a bus (audio_play_params::bus), every bus
        // into its parent, and the master bus into the device: a bus sums
        // what reaches it, scales it by its volume (0 while muted) and hands
        // it on. The mixer starts with master and its children music,
        // effects, voice and ui (audio_buses); add_bus adds more, up to
        // k_max_buses. A bus's volume and mute are main-thread state the mix
        // follows from its next block, ramping the gain over one block so a
        // change does not click.

        /**
         * @brief Adds a bus named @p name under @p parent.
         * @return Its id, or @c audio_buses::none (logged) when @p name is
         *         empty or taken, @p parent names no bus, or every bus is used.
         */
        audio_bus_id add_bus(std::string_view name, audio_bus_id parent = audio_buses::master);

        /** @brief The bus named @p name, or @c audio_buses::none. */
        audio_bus_id find_bus(std::string_view name) const noexcept;

        /** @brief How many buses there are; their ids run from 0 to one less. */
        std::size_t bus_count() const noexcept;

        /** @brief The name of bus @p bus; empty for an id that names none. */
        std::string_view bus_name(audio_bus_id bus) const noexcept;

        /** @brief The parent of bus @p bus; @c audio_buses::none for the master bus or an unknown id. */
        audio_bus_id bus_parent(audio_bus_id bus) const noexcept;

        /** @brief Sets bus @p bus's volume, a linear gain (1 leaves it as it is); a negative one is taken as 0. */
        void set_bus_volume(audio_bus_id bus, float volume);
        float bus_volume(audio_bus_id bus) const noexcept;

        /** @brief Mutes or unmutes bus @p bus, and so everything mixed into it. Its volume is kept. */
        void set_bus_muted(audio_bus_id bus, bool muted);
        bool bus_muted(audio_bus_id bus) const noexcept;

        /**
         * @brief The peak level of bus @p bus in the last block the mix
         *        rendered, before its volume: what reached it from its voices
         *        and child buses. 0 for an unknown id.
         */
        float bus_level(audio_bus_id bus) const noexcept;

        /** @brief Moves the voice named by @p id to bus @p bus. No-op for an invalid voice or bus. */
        void set_bus(audio_voice_id id, audio_bus_id bus);

        /**
         * @brief Adds a ducking rule (@ref audio_duck_params): the mix turns
         *        the target bus down while the trigger bus is loud, block by
         *        block, from the trigger's level in the block before. Rules on
         *        one target multiply.
         * @return Its id, or 0 (logged) when either bus is unknown, they are
         *         the same bus, or every rule is used (@ref k_max_ducks).
         */
        audio_duck_id add_duck(const audio_duck_params& params);

        /** @brief Removes the ducking rule @p id; its target comes back at once. No-op for an unknown id. */
        void remove_duck(audio_duck_id id);

        /** @brief The gain ducking applied to bus @p bus in the last block the mix rendered: 1 when not ducked. */
        float bus_duck_gain(audio_bus_id bus) const noexcept;

        // --- Effects -----------------------------------------------------
        //
        // Each bus runs a chain of effects (audio_effects.hpp) over what it
        // sums, in the order they were added, before its level is measured
        // and its volume applied. The main thread makes and owns each
        // effect; the mix runs it and takes its parameter changes through
        // the command queue, so a script can move them every frame.

        /**
         * @brief Appends an effect of @p params' type to bus @p bus's chain.
         * @return Its id, or 0 (logged) when the bus is unknown or its chain
         *         is full (@ref k_max_bus_effects).
         */
        audio_effect_id add_effect(audio_bus_id bus, const audio_effect_params& params);

        /** @brief Takes effect @p id out of its bus's chain. No-op for an unknown id. */
        void remove_effect(audio_effect_id id);

        /**
         * @brief Gives effect @p id the parameters @p params, clamped by
         *        @ref sanitize; its type stays the one it was added with.
         * @return False, and nothing changed, for an unknown id.
         */
        bool set_effect_params(audio_effect_id id, const audio_effect_params& params);

        /** @brief Effect @p id's parameters as last set, or null for an unknown id. */
        const audio_effect_params* effect_params(audio_effect_id id) const noexcept;

        /** @brief The bus effect @p id is on, or @ref audio_buses::none for an unknown id. */
        audio_bus_id effect_bus(audio_effect_id id) const noexcept;

        /** @brief Bus @p bus's effects, in the order they run; empty for an unknown bus. */
        std::vector<audio_effect_id> bus_effects(audio_bus_id bus) const;

        // --- Snapshots ---------------------------------------------------

        /** @brief Every bus's volume and mute as they are now. */
        audio_snapshot capture_snapshot() const;

        /**
         * @brief Blends the buses @p snapshot names to its volumes over
         *        @p blend_seconds of real time, a step each @ref update (at
         *        once for 0). A bus it unmutes is unmuted as the blend starts
         *        and one it mutes is muted as it ends. A blend started while
         *        another runs takes over from where that one got to; setting a
         *        bus's volume or mute by hand ends the blend for that bus.
         */
        void apply_snapshot(const audio_snapshot& snapshot, double blend_seconds);

        /** @brief Keeps @p snapshot under @p name, replacing one of that name. */
        void define_snapshot(std::string name, audio_snapshot snapshot);

        /** @brief The snapshot kept under @p name, or null. */
        const audio_snapshot* find_snapshot(std::string_view name) const noexcept;

        /** @brief @ref apply_snapshot of the snapshot kept under @p name; false (and nothing applied) when none is. */
        bool apply_snapshot(std::string_view name, double blend_seconds);

        /** @brief Whether a snapshot blend is still moving some bus. */
        bool snapshot_blending() const noexcept;

        // --- Listener arbitration --------------------------------------
        //
        // Mirrors camera arbitration in spirit (rendering_engine/camera/
        // camera.hpp) but simpler: there is no priority, just "the
        // most recently attached, enabled listener wins". A default (0)
        // token names no listener. The listeners live on the main thread;
        // @ref update posts the winner's pose to the mix.
        using listener_token = std::uint32_t;

        /** @brief Registers a new listener candidate, enabled, at the origin. Always succeeds. */
        listener_token attach_listener();

        /** @brief The listener the mix hears from: the most recently attached enabled one; 0 for none. */
        listener_token active_listener_token() const noexcept;

        /** @brief Removes the listener named by @p token. No-op if unknown. */
        void detach_listener(listener_token token);

        /** @brief Enables/disables the listener named by @p token for arbitration. No-op if unknown. */
        void set_listener_enabled(listener_token token, bool enabled);

        /**
         * @brief Updates the world-space position and right and up axes of
         *        the listener named by @p token. The axes need not be of unit
         *        length or square to each other: the head model takes the
         *        right axis as it is and the up axis made square to it. No-op
         *        if unknown.
         */
        void set_listener_transform(listener_token token,
                                    const core::math::vec3& position,
                                    const core::math::vec3& right,
                                    const core::math::vec3& up);

        /** @brief @ref set_listener_transform with the engine's up axis (+Z) for the listener's. */
        void
        set_listener_transform(listener_token token, const core::math::vec3& position, const core::math::vec3& right);

        /** @brief Gives the listener named by @p token its velocity, in metres a second, for Doppler. No-op if unknown.
         */
        void set_listener_velocity(listener_token token, const core::math::vec3& velocity);

        // --- The mix's frame ----------------------------------------------
        //
        // The voices' and listeners' positions are floats, which hold about
        // a centimetre 100 km from the world's origin. The mix works in a
        // frame about an origin in doubles instead: whoever hands it
        // positions takes them relative to @ref origin (@ref local_position),
        // and moves the origin with the active listener (the engine's audio
        // stage does, every frame, before it hands over the poses), so the
        // gain, pan and head model see what they would at the world's origin.

        /**
         * @brief Sets the world position the positions handed to the mix
         *        are relative to. The positions already handed over are not
         *        moved: whoever sets it hands every pose over again.
         */
        void set_origin(const core::math::dvec3& origin) noexcept
        {
            m_origin = origin;
        }

        /** @brief The world position the mix's positions are relative to (see @ref set_origin). */
        const core::math::dvec3& origin() const noexcept
        {
            return m_origin;
        }

        /** @brief @p world, a world position, in the mix's frame: relative to @ref origin. */
        core::math::vec3 local_position(const core::math::dvec3& world) const noexcept
        {
            return core::math::vec3{world - m_origin};
        }

        // --- Spatialization ----------------------------------------------

        /**
         * @brief Places every spatial voice as @p mode says (see the class
         *        notes), from the next block; a playing voice crossfades to
         *        it. @c audio_spatialization::panning until set.
         */
        void set_spatialization(audio_spatialization mode);

        /** @brief The spatialization set through @ref set_spatialization. */
        audio_spatialization spatialization() const noexcept;

        /**
         * @brief Plays the mix to @p speakers (the `audio.speakers` setting):
         *        the mix runs at the layout's channel count (@ref channels),
         *        every bus and effect with it, a spatial voice placed over the
         *        speakers by vector-base amplitude panning (stereo keeps its
         *        pan, and headphones the head model, whatever
         *        @ref set_spatialization says) and a non-spatial one on the
         *        front pair. The device opens with the layout's channels, or,
         *        when it plays fewer (@c audio_output::device_channels), with
         *        the most it plays among 8, 6, 4 and 2, the mix folded into
         *        them by the standard downmix (@c downmix_matrix). A change
         *        while the device is open closes and opens it again, and
         *        makes every effect anew for the new count. In the web build,
         *        where a browser offers two channels, a layout of more falls
         *        back to stereo with a warning.
         */
        void set_speakers(audio_speakers speakers);

        /** @brief The layout set through @ref set_speakers. */
        audio_speakers speakers() const noexcept
        {
            return m_speakers;
        }

        /** @brief The channels the mix runs at: the layout's. */
        std::uint32_t channels() const noexcept
        {
            return channel_count(m_speakers);
        }

        /** @brief The channels the device was opened with: the mix's, or fewer it is folded into; 0 with no device. */
        std::uint32_t output_channels() const noexcept
        {
            return m_available ? m_output_channels : 0;
        }

        /** @brief Sends @p send (0 to 1) of voice @p id to the low-frequency channel of a layout that has one. */
        void set_lfe_send(audio_voice_id id, float send);

        /**
         * @brief How many voices the last block the mix rendered placed
         *        through the head model: spatial voices of a mono clip, with
         *        a listener, while the spatialization is
         *        @c audio_spatialization::hrtf. 0 while it is panning.
         */
        std::size_t binaural_voice_count() const noexcept;

        /**
         * @brief The main thread's once-per-frame hand-over: posts the
         *        active listener's pose to the mix, frees the slots of the
         *        voices the mix reported finished, and releases the clips
         *        the mix no longer reads.
         *
         * Called once per frame by the engine's audio stage, with the real
         * (unscaled) frame delta, after every source/listener transform of
         * the frame has been handed over. With no device open it also
         * applies the queued commands and advances every active voice by
         * @p delta_seconds worth of playback (times its pitch and the time
         * scale), so looping/finishing bookkeeping and @ref is_playing stay
         * correct without one; with a device the device's own pull
         * advances them, and @p delta_seconds is unused.
         */
        void update(double delta_seconds);

        /** @brief Fixed sample rate every clip is converted to and the mixer runs at. */
        static constexpr std::uint32_t k_mixer_sample_rate = 48000;
        /** @brief Fixed channel count (stereo) every clip is converted to; the mix runs at the speakers' (@ref
         * channels). */
        static constexpr std::uint32_t k_mixer_channels = 2;
        /** @brief The mix's slots: the most voices @ref set_max_voices lets be real at once. */
        static constexpr std::size_t k_max_voices = 64;
        /** @brief The voices real at once until @ref set_max_voices says otherwise. */
        static constexpr std::size_t k_default_max_voices = 32;
        /** @brief The most voices playing at once, real and virtual. */
        static constexpr std::size_t k_max_logical_voices = 512;
        /** @brief Maximum number of buses, the built-in ones included. */
        static constexpr std::size_t k_max_buses = 16;
        /** @brief Maximum number of ducking rules. */
        static constexpr std::size_t k_max_ducks = 8;
        /** @brief Maximum number of effects on one bus. */
        static constexpr std::size_t k_max_bus_effects = 4;
        /** @brief The frames the mix renders at a time; a bus's gain ramps across one. */
        static constexpr std::size_t k_block_frames = 256;
        /** @brief The low-pass cutoff, in Hz, at and above which an occluded voice's filter is open. */
        static constexpr float k_open_cutoff = 20000.0f;
        /** @brief The time constant, in seconds, a voice's occlusion gain and cutoff ease to new values over. */
        static constexpr float k_occlusion_ease_seconds = 0.05f;

    private:
        // Names no voice or slot.
        static constexpr std::uint32_t k_no_voice = UINT32_MAX;
        // The virtual speakers an ambisonic field is decoded to for the head
        // model: six around the listener, 60 degrees apart from straight ahead.
        static constexpr std::size_t k_field_speakers = 6;

        // --- Commands: the main thread's side of the hand-over ---------

        enum class command_kind : std::uint8_t
        {
            play,
            stop,
            set_paused,
            set_gain,
            set_pitch,
            set_pan,
            set_lfe_send,
            set_position,
            set_attenuation,
            set_occlusion,
            set_time_scale,
            set_suspended,
            set_listener,
            set_spatialization,
            set_voice_bus,
            add_bus,
            set_bus_volume,
            set_bus_muted,
            set_duck,
            set_bus_effects,
            set_effect_params,
            fade_out,
            set_stop_frame,
            set_motion,
            set_shape,
            set_doppler,
            set_graph_parameter,
            fire_graph_trigger,
        };

        // One change for the mix to apply. A voice command names the voice
        // by slot and generation, like an audio_voice_id; the other fields
        // are read according to the kind.
        struct command
        {
            command_kind kind{command_kind::stop};
            std::uint32_t index{0};
            std::uint32_t generation{0};
            const audio_clip* clip{nullptr};      // play
            audio_stream* stream{nullptr};        // play, a streamed clip's
            audio_graph_instance* graph{nullptr}; // play, a graph voice's
            std::uint32_t graph_index{0};         // set_graph_parameter, fire_graph_trigger
            float graph_value{0.0f};              // set_graph_parameter
            core::math::vec3 position{};          // play, set_position, set_listener
            core::math::vec3 right{};             // set_listener
            core::math::vec3 up{};                // set_listener
            core::math::vec3 velocity{};          // play, set_motion, set_listener
            core::math::vec3 direction{};         // play, set_motion
            audio_spatial_shape shape{};          // play, set_shape
            audio_doppler doppler{};              // set_doppler
            float gain{1.0f};                     // play, set_gain
            float pitch{1.0f};                    // play, set_pitch
            bool unscaled{false};                 // play
            float pan{0.0f};                      // play, set_pan
            float lfe_send{0.0f};                 // play, set_lfe_send
            audio_attenuation attenuation{};      // play, set_attenuation
            float occlusion_gain{1.0f};           // set_occlusion
            float occlusion_cutoff{0.0f};         // set_occlusion
            float time_scale{1.0f};               // set_time_scale
            bool suspended{false};                // set_suspended
            audio_spatialization spatialization{audio_spatialization::panning}; // set_spatialization
            audio_bus_id bus{0};      // play, set_voice_bus, add_bus, set_bus_volume, set_bus_muted
            audio_bus_id parent{0};   // add_bus
            float volume{1.0f};       // set_bus_volume
            bool muted{false};        // set_bus_muted
            audio_duck_params duck{}; // set_duck: the rule in slot index, or none when !duck_active
            bool duck_active{false};  // set_duck
            // set_bus_effects: bus's chain, in order, null past its end
            std::array<audio_effect*, k_max_bus_effects> effects{};
            audio_effect* effect{nullptr};       // set_effect_params
            audio_effect_params effect_params{}; // set_effect_params, without its responses
            // set_effect_params: the responses, which the main thread keeps alive for the mix
            std::array<const audio_impulse_response*, 2> responses{};
            double cursor{0.0};           // play: the source frame it starts at
            std::uint64_t start_frame{0}; // play: the mix frame it starts on
            std::uint64_t stop_frame{0};  // play, set_stop_frame: the mix frame it ends on (0: none)
            bool fade_in{false};          // play: from silence over a block
            bool loop{false};             // play
            bool spatial{false};          // play
            bool paused{false};           // play, set_paused
            bool has_listener{false};     // set_listener
        };

        // The main thread's mirror of one slot of the mix: the voice that
        // holds it (k_no_voice for none), whether it is fading out a voice
        // that lost it, the generation its current (or next) voice in the mix
        // carries, and the clip (and stream) the mix reads there, held here
        // until the mix lets go of them.
        struct voice_slot
        {
            std::uint32_t owner{k_no_voice};
            bool draining{false};
            std::uint32_t generation{1};
            std::shared_ptr<audio_clip> clip;
            std::shared_ptr<audio_stream> stream;
            std::shared_ptr<audio_graph_instance> graph;

            bool taken() const noexcept
            {
                return owner != k_no_voice || draining;
            }
        };

        // The main thread's record of one voice, real or virtual: how it
        // plays, as the last calls set it, the slot it holds (k_no_voice
        // while virtual) and, while virtual, its place in the clip.
        struct voice_record
        {
            bool active{false};
            std::uint32_t generation{1};
            std::shared_ptr<audio_clip> clip;
            // A real voice's stream, for a streamed clip.
            std::shared_ptr<audio_stream> stream;
            // A graph voice's instance, and its parameters as last set, handed to the mix again as it becomes real.
            std::shared_ptr<audio_graph_instance> graph;
            std::vector<float> graph_parameters;
            std::uint32_t slot{k_no_voice};
            // Source frames: where a virtual voice is, or where a real one started.
            double cursor{0.0};
            float gain{1.0f};
            float pitch{1.0f};
            float pan{0.0f};
            float lfe_send{0.0f};
            bool loop{false};
            // Whether it plays at real time whatever the game's time scale (audio_play_params::unscaled).
            bool unscaled{false};
            bool spatial{false};
            bool paused{false};
            core::math::vec3 position{};
            core::math::vec3 velocity{};
            core::math::vec3 direction{};
            audio_spatial_shape shape{};
            audio_attenuation attenuation{};
            audio_bus_id bus{0};
            float occlusion_gain{1.0f};
            float occlusion_cutoff{k_open_cutoff};
            std::uint8_t priority{128};
            audio_concurrency_id concurrency{0};
            // The order voices started in, oldest lowest.
            std::uint64_t serial{0};
            // The mix frames it starts and ends on (0: at once, and never).
            std::uint64_t start_frame{0};
            std::uint64_t stop_frame{0};
            // How loud it is at the active listener, as last weighed.
            float audibility{0.0f};
        };

        // One effect on a bus: its id, its parameters as the main thread
        // last set them, and the effect, which the mix runs.
        struct effect_record
        {
            audio_effect_id id{0};
            audio_effect_params params{};
            std::unique_ptr<audio_effect> effect;
        };

        // The main thread's record of one bus, its effects, and the snapshot
        // blend moving it: from a volume to one, a fraction of the way there
        // so far, and the mute to take at the end.
        struct bus_record
        {
            std::string name;
            audio_bus_id parent{audio_buses::none};
            float volume{1.0f};
            bool muted{false};
            bool blending{false};
            float blend_from{1.0f};
            float blend_to{1.0f};
            bool blend_mute{false};
            std::vector<effect_record> effects;
        };

        struct listener_record
        {
            listener_token token{0};
            core::math::vec3 position{};
            core::math::vec3 velocity{};
            core::math::vec3 right{};
            core::math::vec3 up{0.0f, 0.0f, 1.0f};
            bool enabled{true};
        };

        // The listener pose last posted to the mix, and, on the mix's side,
        // the head's frame the head model reads directions in: the right
        // axis, and the up axis made square to it, of unit length, and the
        // forward axis they make.
        struct listener_pose
        {
            bool present{false};
            core::math::vec3 position{};
            core::math::vec3 velocity{};
            core::math::vec3 right{};
            core::math::vec3 up{0.0f, 0.0f, 1.0f};
            core::math::vec3 head_right{0.0f, -1.0f, 0.0f};
            core::math::vec3 head_up{0.0f, 0.0f, 1.0f};
            core::math::vec3 head_forward{1.0f, 0.0f, 0.0f};
        };

        // --- The mix: owned by the thread that renders ------------------

        struct voice
        {
            bool active{false};
            std::uint32_t generation{0};
            const audio_clip* clip{nullptr};
            audio_stream* stream{nullptr};        // a streamed clip's frames
            audio_graph_instance* graph{nullptr}; // a graph voice's program, which renders its frames
            double cursor{0.0};                   // fractional read position, in source frames
            bool paused{false};
            float gain{1.0f};
            float pitch{1.0f};
            bool unscaled{false}; // plays at real time whatever the time scale
            float pan{0.0f};
            float lfe_send{0.0f};
            // In a layout of more than two channels, this block's gain of the
            // voice on each speaker (a spatial voice's) and on the LFE.
            std::array<float, k_max_audio_channels> speaker_gains{};
            bool surround_placed{false};
            float lfe_gain{0.0f};
            bool loop{false};
            bool spatial{false};
            core::math::vec3 position{};
            core::math::vec3 velocity{};
            core::math::vec3 direction{};
            audio_spatial_shape spatial_shape{};
            audio_attenuation attenuation{};
            audio_bus_id bus{0};
            // The gain and cutoff its cone and the air give it at the
            // listener this block, which its shaping eases to with its
            // occlusion's, and whether it has not been shaped yet (its first
            // block takes them at once).
            float spatial_gain{1.0f};
            float spatial_cutoff{k_open_cutoff};
            bool shaping_fresh{true};
            // Doppler's playback-rate ratio, eased towards where the
            // velocities put it; this block's ramps from one to the other.
            float doppler{1.0f};
            float doppler_from{1.0f};
            float doppler_to{1.0f};
            // How wide it sounds this block, 0 (a point) to 1 (all around).
            float spread{0.0f};
            // The occlusion the main thread asked for, the gain and cutoff
            // (its natural log) the mix has eased to so far, and the low-pass
            // filter's state per channel.
            float occlusion_gain_target{1.0f};
            float occlusion_cutoff_target{k_open_cutoff};
            float occlusion_gain{1.0f};
            float occlusion_log_cutoff{9.9034876f}; // ln(k_open_cutoff)
            std::array<float, 2> filter_state{};
            // This block's shaping: the gain ramps from one to the other
            // across its frames, and the filter's coefficient (1: open).
            float shaping_from{1.0f};
            float shaping_to{1.0f};
            float filter_coefficient{1.0f};
            std::size_t shaping_frames{1};
            // Voice management's fade: in from 0 over a block as a voice
            // becomes real, out to 0 over a block as it loses its slot, after
            // which it ends; this block ramps from one to the other.
            float fade{1.0f};
            float fade_from{1.0f};
            float fade_to{1.0f};
            bool fading_out{false};
            // The mix frames it starts and ends on (0: at once, and never).
            std::uint64_t start_frame{0};
            std::uint64_t stop_frame{0};
            // Binaural rendering (audio_spatialization::hrtf): the head
            // model's state; whether this block places the voice through it,
            // and whether the block before fed it; and how much of the voice
            // goes through it now, 0 (panned) to 1, which moves a step a
            // frame towards where the spatialization wants it.
            hrtf_renderer binaural;
            bool binaural_wanted{false};
            bool binaural_fed{false};
            float binaural_share{0.0f};
            // An ambisonic clip's decoding (audio_clip::ambisonic): this
            // block's gain of the field's W, X, Y and Z on each output
            // channel, or, through the head model, on each virtual speaker
            // around it, whose renderers place them, and whether they were
            // fed the block before.
            std::array<std::array<float, 4>, k_max_audio_channels> field_decode{};
            std::array<hrtf_renderer, k_field_speakers> field_ears;
            bool field_ears_fed{false};

            // The gain of frame @p frame of this block: the occlusion's
            // shaping times voice management's fade.
            float envelope(std::size_t frame) const noexcept
            {
                const float along = static_cast<float>(frame + 1) / static_cast<float>(shaping_frames);
                return (shaping_from + (shaping_to - shaping_from) * along) *
                       (fade_from + (fade_to - fade_from) * along);
            }

            // Low-passes and scales frame @p frame of this block's (@p left,
            // @p right) of the voice by its occlusion.
            void shape(float& left, float& right, std::size_t frame) noexcept
            {
                filter_state[0] += filter_coefficient * (left - filter_state[0]);
                filter_state[1] += filter_coefficient * (right - filter_state[1]);
                const float along = static_cast<float>(frame + 1) / static_cast<float>(shaping_frames);
                const float gain =
                    (shaping_from + (shaping_to - shaping_from) * along) * (fade_from + (fade_to - fade_from) * along);
                left = filter_state[0] * gain;
                right = filter_state[1] * gain;
            }

            // Adds frame @p frame of this block's (@p left, @p right) of the
            // voice to @p out: its mono sum through the head model by the
            // voice's share of it, and panned by @p left_gain and
            // @p right_gain for the rest.
            void place_binaurally(float left,
                                  float right,
                                  std::size_t frame,
                                  float left_gain,
                                  float right_gain,
                                  float centre_gain,
                                  float* out) noexcept
            {
                std::array<float, 2> ears{};
                binaural.render(0.5f * (left + right), frame, ears.data());
                // The share rises a step a frame once the head model holds
                // enough of the voice to read every delay, and falls a step a
                // frame once the voice leaves it: a move takes a block.
                constexpr float k_step = 1.0f / static_cast<float>(k_block_frames);
                if (!binaural_wanted)
                {
                    binaural_share = std::max(binaural_share - k_step, 0.0f);
                }
                else if (binaural.settled())
                {
                    binaural_share = std::min(binaural_share + k_step, 1.0f);
                }
                // A spread voice's width plays around the head rather than
                // through the model: centred, at the share the model has.
                const float panned = 1.0f - binaural_share;
                out[0] += ears[0] * binaural_share + left * (left_gain * panned + centre_gain * binaural_share);
                out[1] += ears[1] * binaural_share + right * (right_gain * panned + centre_gain * binaural_share);
            }
        };

        // One bus as the mix sees it: where it goes, its volume, the gain it
        // applied to the last block (the next one ramps from it) and the
        // block it sums its voices and children into.
        struct bus_mix
        {
            bool active{false};
            audio_bus_id parent{audio_buses::none};
            float volume{1.0f};
            bool muted{false};
            float gain{1.0f};
            // The peak of the last block, which ducking reads, and the gain
            // ducking gives this block.
            float level{0.0f};
            float duck_gain{1.0f};
            // The effects it runs on its sum, in order, null past the last.
            std::array<audio_effect*, k_max_bus_effects> effects{};
            std::array<float, k_block_frames * k_max_audio_channels> buffer{};
        };

        // One ducking rule as the mix sees it, with how far it is ducked now
        // (0 to 1).
        struct duck_mix
        {
            bool active{false};
            audio_duck_params params{};
            float envelope{0.0f};
        };

        // Everything the mix reads and writes: the device's thread while a
        // device is open, the main thread otherwise.
        struct mixer_state
        {
            std::array<voice, k_max_voices> voices;
            std::array<bus_mix, k_max_buses> buses;
            std::array<duck_mix, k_max_ducks> ducks;
            listener_pose listener;
            float time_scale{1.0f};
            bool suspended{false};
            audio_doppler doppler{};
            audio_spatialization spatialization{audio_spatialization::panning};
            // The layout the mix plays to, its channels and LFE channel, and
            // the channels it is written out in, folded by the downmix when
            // fewer; the mix's own block before it is folded.
            audio_speakers speakers{audio_speakers::stereo};
            std::uint32_t channels{2};
            std::uint32_t lfe{k_no_audio_channel};
            std::uint32_t output_channels{2};
            std::array<std::array<float, k_max_audio_channels>, k_max_audio_channels> downmix{};
            std::array<float, k_block_frames * k_max_audio_channels> unfolded{};
            // The voices the block being mixed places through the head model.
            std::size_t binaural_voices{0};
            std::vector<float> scratch; // the device-less advance's mix buffer
            // The frames rendered before the block being mixed.
            std::uint64_t frame{0};
        };

        // A streamed clip of @p path when it is long enough and in a format a
        // stream converts; null otherwise.
        std::shared_ptr<audio_clip>
        open_streamed(const std::filesystem::path& path, const std::string& label, std::uint32_t channels);
        // The same for an Ogg file of @p size bytes whose first bytes are @p header.
        std::shared_ptr<audio_clip> open_streamed_ogg(const std::filesystem::path& path,
                                                      const std::string& label,
                                                      const std::vector<std::byte>& header,
                                                      std::uint64_t size,
                                                      std::uint32_t channels);
        // Main thread: tops up the stream of every voice playing a streamed clip.
        void pump_streams();
        // Decodes @p bytes (a whole WAV file already read into memory) and
        // converts it to the mixer format, or returns nullptr and logs why.
        std::shared_ptr<audio_clip>
        decode_wav(const std::vector<std::byte>& bytes, const std::string& label, std::uint32_t channels);
        // Decodes @p bytes (a whole Ogg Vorbis or Opus file) to stereo float
        // at its own rate, or returns nullptr and logs why.
        std::shared_ptr<audio_clip>
        decode_ogg(const std::vector<std::byte>& bytes, const std::string& label, std::uint32_t channels);
        // Reads @p file and decodes the whole clip, whatever its length, as
        // @p label; null (logged) on failure.
        std::shared_ptr<audio_clip>
        decode_whole(const std::filesystem::path& file, const std::string& label, std::uint32_t channels = 2);
        // The file the path @p path is read from, through the resolver.
        std::filesystem::path resolve_path(const std::filesystem::path& path) const;

        // Main thread: the record @p id names, if its voice is still live —
        // not stopped, and not reported finished by the mix.
        const voice_record* resolve(audio_voice_id id) const noexcept;
        voice_record* resolve(audio_voice_id id) noexcept;
        // Main thread: a slot of the mix no voice holds or fades out in, or
        // k_max_voices.
        std::size_t find_free_slot() const noexcept;
        // Main thread: frees slot @p index. Its clip is dropped at once when
        // the mix has already let go of it, else once the mix has applied
        // every command posted so far.
        void free_slot(std::size_t index, bool mixer_released) noexcept;
        // Main thread: frees record @p index (not its slot).
        void free_voice(std::size_t index) noexcept;
        // Main thread: posts @p change for voice @p record when it is real,
        // naming its slot.
        void post_voice(const voice_record& record, command change);
        void reap_finished_voices() noexcept;
        // Main thread: the voices that hold a slot of the mix.
        std::size_t real_voice_count() const noexcept;
        // Main thread: how loud voice @p record is at the active listener
        // (its gain, distance curve, occlusion and buses' volumes; 0 while
        // paused, and for a spatial voice with no listener).
        float audibility_of(const voice_record& record) const noexcept;
        // Main thread: @p record's distance from the active listener; 0 for
        // a non-spatial voice or with no listener.
        float distance_of(const voice_record& record) const noexcept;
        // Main thread: how much voice @p record matters, its priority times its audibility.
        static float importance_of(const voice_record& record) noexcept;
        // Main thread: gives voice @p index a free slot of the mix, starting
        // it there at its place (from silence over a block with @p fade_in);
        // false, and nothing changed, with no slot free.
        bool make_real(std::size_t index, bool fade_in);
        // Main thread: takes voice @p index's slot, which fades it out over a
        // block, keeping its place in the clip.
        void make_virtual(std::size_t index);
        // Main thread: stops voice @p index, fading it out over a block when real.
        void steal(std::size_t index);
        // Main thread: holds a limit of @p limit voices by @p rule over the
        // voices @p member picks, against a new voice like @p incoming:
        // false when the new voice is refused.
        template<typename Member>
        bool hold_limit(std::size_t limit, audio_limit_rule rule, const voice_record& incoming, Member member);
        // Main thread: moves every virtual voice on by @p delta_seconds,
        // ending one that runs past the end of a clip it does not loop.
        void advance_virtual_voices(double delta_seconds) noexcept;
        // Main thread: makes the most important voices real and the rest virtual.
        void balance_voices();
        void release_retired_clips();
        void post_listener_pose();
        const listener_record* active_listener() const noexcept;

        // Main thread: queues @p change for the mix, holding it back in
        // m_overflow while the queue is full so no change is ever lost or
        // reordered.
        void post(const command& change);
        void pump_overflow();

        // The mix's side: apply every queued command, then mix a block.
        void apply_commands() noexcept;
        void apply(const command& change) noexcept;
        void render(float* out, std::size_t frame_count) noexcept;

        // Writes exactly frame_count mixed frames (k_mixer_channels floats
        // each) to out, advancing/looping/finishing every active voice by
        // that many frames, a block (k_block_frames) at a time.
        void mix_frames(float* out, std::size_t frame_count) noexcept;
        // Mixes one block of @p frame_count frames (at most k_block_frames)
        // through the buses into @p out.
        void mix_block(float* out, std::size_t frame_count) noexcept;
        // Mixes @p frame_count frames of voice @p v (slot @p index) into @p out.
        void mix_voice(voice& v, std::size_t index, float* out, std::size_t frame_count) noexcept;
        // Moves every ducking rule's envelope by a block of @p frame_count
        // frames and sets each bus's duck_gain from them.
        void update_ducks(std::size_t frame_count) noexcept;
        // The mix's buses as the main thread's records describe them; the
        // mix is the main thread's when this runs.
        void reset_mixer_buses() noexcept;
        // Main thread: moves every blending bus by @p delta_seconds.
        void step_snapshot_blend(double delta_seconds);
        // Main thread: posts bus @p bus's volume or mute as its record holds it.
        void post_bus_volume(audio_bus_id bus);
        void post_bus_muted(audio_bus_id bus);
        // Opens the device for the layout the mix plays to: the output's
        // channels and the downmix into them; false (logged) with none.
        bool open_output();
        // Sets the mix's layout, with no device running: its channels and the
        // effects made anew for them.
        void configure_speakers(audio_speakers speakers);
        // An effect of @p params for the mix's channels, playing its
        // convolution's responses without holding them.
        std::unique_ptr<audio_effect> make_effect(const audio_effect_params& params) const;
        // Mixes frames @p begin to @p end of this block (of @p frame_count
        // frames) of voice @p v (slot @p index), an ambisonic clip's, into
        // @p out at @p rate: the field turned by the listener's head and
        // decoded to the speakers, or to virtual ones through the head model.
        void mix_field(voice& v,
                       std::size_t index,
                       double rate,
                       float* out,
                       std::size_t begin,
                       std::size_t end,
                       std::size_t frame_count) noexcept;
        // Writes frame @p frame of this block's (@p left, @p right) of voice
        // @p v into @p out, by the placement the block worked out.
        void emit(voice& v,
                  float left,
                  float right,
                  std::size_t frame,
                  float left_gain,
                  float right_gain,
                  float centre_gain,
                  bool binaural,
                  float* out) const noexcept;
        // Main thread: posts bus @p bus's effect chain as its record holds it.
        void post_bus_effects(audio_bus_id bus);
        // Main thread: the record of effect @p id, or null.
        effect_record* find_effect(audio_effect_id id) noexcept;
        const effect_record* find_effect(audio_effect_id id) const noexcept;
        // Main thread: whether @p bus names a bus.
        bool valid_bus(audio_bus_id bus) const noexcept;
        // Renders graph voice @p v's block, at the mixer's rate shifted by its
        // Doppler, and places frames [begin, end) of it into @p out with the
        // given gains, through the head model as well when @p binaural.
        void mix_graph(voice& v,
                       std::size_t index,
                       float left_gain,
                       float right_gain,
                       bool binaural,
                       float centre_gain,
                       float* out,
                       std::size_t begin,
                       std::size_t end,
                       std::size_t frame_count) noexcept;
        // Mixes frames @p begin to @p end of this block of streamed voice
        // @p v (slot @p index) at @p rate into @p out with the given gains,
        // through the head model as well when @p binaural.
        void mix_stream(voice& v,
                        std::size_t index,
                        double rate,
                        float left_gain,
                        float right_gain,
                        bool binaural,
                        float centre_gain,
                        float* out,
                        std::size_t begin,
                        std::size_t end) noexcept;
        // Starts this block's binaural rendering of voice @p v, from
        // @p direction (in the listener's head) at @p gain: whether the head
        // model places it, wholly or in part; false, and nothing started,
        // when the voice is panned alone.
        bool begin_binaural(voice& v, const hrtf_direction& direction, float gain, std::size_t frame_count) noexcept;
        // Eases voice @p v's occlusion by a block of @p frame_count frames and sets that block's shaping.
        void ease_occlusion(voice& v, std::size_t frame_count) noexcept;
        // After a block of voice @p v (slot @p index): ends a voice that
        // faded out, and publishes the place of one that plays on.
        void end_block(voice& v, std::size_t index) noexcept;
        // Ends voice @p v (slot @p index) and reports it to the main thread.
        void finish(voice& v, std::size_t index) noexcept;

        std::unordered_map<std::string, std::weak_ptr<audio_clip>> m_clips;
        std::unordered_map<std::string, std::weak_ptr<const audio_impulse_response>> m_responses;

        std::unique_ptr<audio_output> m_output;
        std::unique_ptr<audio_decoder> m_decoder;
        std::function<std::filesystem::path(const std::filesystem::path&)> m_resolver;
        std::function<audio_clip_settings(const std::filesystem::path&)> m_clip_settings;

        // Main thread.
        std::array<voice_slot, k_max_voices> m_slots;
        std::vector<voice_record> m_voices;
        std::size_t m_max_real{k_default_max_voices};
        std::uint64_t m_next_serial{0};
        // The concurrency groups by id less 1.
        struct concurrency_record
        {
            std::string name;
            audio_concurrency rule{};
        };
        std::vector<concurrency_record> m_concurrency;
        std::vector<bus_record> m_buses;
        // The ducking rules by slot; a slot's id is its index plus 1.
        std::array<bool, k_max_ducks> m_ducks{};
        std::unordered_map<std::string, audio_snapshot> m_snapshots;
        // The snapshot blend: its length and how far it has run, in seconds.
        double m_blend_seconds{0.0};
        double m_blend_elapsed{0.0};
        bool m_available{false};
        bool m_voice_cap_warned{false};
        bool m_overflow_warned{false};
        std::vector<listener_record> m_listeners;
        // The world position the mix's frame is about (see set_origin).
        core::math::dvec3 m_origin{};
        listener_token m_next_listener_token{1};
        listener_pose m_posted_listener;
        float m_time_scale{1.0f};
        bool m_suspended{false};
        audio_spatialization m_spatialization{audio_spatialization::panning};
        audio_speakers m_speakers{audio_speakers::stereo};
        std::uint32_t m_output_channels{2};
        audio_doppler m_doppler{};
        std::uint64_t m_commands_posted{0};
        std::vector<command> m_overflow; // posted while the queue was full, oldest first
        // Clips (and streams) of stopped voices, each with the number of
        // commands the mix must have applied before it no longer reads them.
        struct retired_voice
        {
            std::uint64_t after{0};
            std::shared_ptr<audio_clip> clip;
            std::shared_ptr<audio_stream> stream;
            std::shared_ptr<audio_graph_instance> graph;
        };
        std::vector<retired_voice> m_retired_clips;
        // Effects taken off a bus, kept until the mix has applied the chain
        // that no longer holds them.
        struct retired_effect
        {
            std::uint64_t after{0};
            std::unique_ptr<audio_effect> effect;
            // Responses an effect played that the effect does not hold itself.
            std::shared_ptr<const audio_impulse_response> response;
            std::shared_ptr<const audio_impulse_response> second_response;
        };
        std::vector<retired_effect> m_retired_effects;
        audio_effect_id m_next_effect_id{1};
        double m_stream_threshold{10.0};
        async_io* m_io{nullptr};

        // Shared between the main thread and the mix.
        spsc_queue<command> m_commands;
        std::atomic<std::uint64_t> m_commands_applied{0};
        // Per slot, the generation of the last voice that reached its end in
        // the mix (0 for none yet).
        std::array<std::atomic<std::uint32_t>, k_max_voices> m_finished{};
        // Per slot, where the voice there is in its clip (source frames) as of
        // the last block, and the generation of that voice, stored after it.
        std::array<std::atomic<double>, k_max_voices> m_cursors{};
        std::array<std::atomic<std::uint32_t>, k_max_voices> m_cursor_generations{};
        // Per bus, the peak level of the last block the mix rendered.
        std::array<std::atomic<float>, k_max_buses> m_bus_levels{};
        // Per bus, the gain ducking gave the last block.
        std::array<std::atomic<float>, k_max_buses> m_bus_duck_gains{};
        // The voices the last block placed through the head model.
        std::atomic<std::size_t> m_binaural_voices{0};
        // The mix's clock as of its last block (mixer_state::frame after it).
        std::atomic<std::uint64_t> m_mix_frame{0};

        mixer_state m_mixer;
    };
} // namespace core
