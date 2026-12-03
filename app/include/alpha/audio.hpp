// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio.hpp
 * @brief Sound: the @c core::audio mixer and its clips, and the audio source and listener components.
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

#include <core/audio/audio.hpp>
#include <core/audio/audio_clip.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/components/audio_source_component.hpp>

namespace alpha
{
    using core::audio;
    using core::audio_clip;
    using runtime::audio_listener_component;
    using runtime::audio_source_component;
} // namespace alpha
