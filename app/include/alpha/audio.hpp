// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio.hpp
 * @brief Sound: the @c core::audio mixer, its clips and buses (volume, mute, effects, ducking, snapshots), the
 *        audio settings, distance attenuation, how a spatial voice is placed (stereo panning or the head model),
 *        the audio source, listener, reverb zone, room, portal and event components (rooms and portals propagating
 *        sound, runtime/components/audio_propagation.hpp), sound containers and their player
 *        (assets/sound_container.hpp, runtime/sound_player.hpp), interactive music and its player
 *        (assets/music.hpp, runtime/music_player.hpp), spoken dialogue (assets/dialogue.hpp, runtime/dialogue.hpp),
 *        procedural sounds (assets/audio_graph.hpp, core/audio/audio_graph_voice.hpp),
 *        and the audio middleware a plugin plays in place of the
 *        mixer (runtime/audio_middleware.hpp).
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <alpha/config.hpp>

#if !ALPHA_WITH_AUDIO
#error "<alpha/audio.hpp>: this build of the engine has no audio (ALPHAENGINE_WITH_AUDIO is off)"
#endif

#include <assets/audio_graph.hpp>
#include <assets/dialogue.hpp>
#include <assets/music.hpp>
#include <assets/sound_container.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_attenuation.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_effects.hpp>
#include <core/audio/audio_graph_voice.hpp>
#include <core/audio/audio_hrtf.hpp>
#include <core/audio/audio_settings.hpp>
#include <core/audio/audio_types.hpp>
#include <runtime/audio_middleware.hpp>
#include <runtime/components/audio_event_component.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_propagation.hpp>
#include <runtime/components/audio_reverb_zone_component.hpp>
#include <runtime/components/audio_room_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/dialogue.hpp>
#include <runtime/music_player.hpp>
#include <runtime/sound_player.hpp>

namespace alpha
{
    using core::audio;
    using core::audio_attenuation;
    using core::audio_bus_id;
    using core::audio_clip;
    using core::audio_concurrency;
    using core::audio_concurrency_id;
    using core::audio_curve_point;
    using core::audio_distance_curve;
    using core::audio_duck_id;
    using core::audio_duck_params;
    using core::audio_effect;
    using core::audio_effect_id;
    using core::audio_effect_params;
    using core::audio_effect_type;
    using core::audio_graph_instance;
    using core::audio_graph_program;
    using core::audio_limit_rule;
    using core::audio_play_params;
    using core::audio_settings;
    using core::audio_snapshot;
    using core::audio_spatialization;
    using core::audio_voice_counts;
    using core::audio_voice_id;
    namespace audio_buses = core::audio_buses;
    using assets::audio_graph;
    using assets::compile_audio_graph;
    using assets::dialogue;
    using assets::dialogue_line;
    using assets::music;
    using assets::music_boundary;
    using assets::parse_audio_graph;
    using assets::parse_dialogue;
    using assets::parse_music;
    using assets::parse_sound_container;
    using assets::sound_container;
    using assets::sound_node;
    using assets::sound_node_type;
    using assets::sound_range;
    using assets::sound_sequence_mode;
    using assets::write_sound_container;
    using runtime::audio_3d_attributes;
    using runtime::audio_event_component;
    using runtime::audio_event_handle;
    using runtime::audio_event_parameter;
    using runtime::audio_listener_component;
    using runtime::audio_middleware;
    using runtime::audio_middleware_context;
    using runtime::audio_middleware_factory;
    using runtime::audio_portal_component;
    using runtime::audio_reverb_zone_component;
    using runtime::audio_room_component;
    using runtime::audio_source_component;
    using runtime::dialogue_line_finished;
    using runtime::dialogue_line_interrupted;
    using runtime::dialogue_line_started;
    using runtime::dialogue_say_options;
    using runtime::dialogue_system;
    using runtime::find_propagation_path;
    using runtime::music_bar;
    using runtime::music_beat;
    using runtime::music_player;
    using runtime::propagation_path;
    using runtime::propagation_portal;
    using runtime::propagation_room;
    using runtime::reverb_preset;
    using runtime::reverb_settings;
    using runtime::reverb_zone_shape;
    using runtime::sound_controls;
    using runtime::sound_instance_id;
    using runtime::sound_player;
    using runtime::sound_selection;
} // namespace alpha
