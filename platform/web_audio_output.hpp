// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file web_audio_output.hpp
 * @brief The threaded web build's audio output: the mix pulled on an
 *        AudioWorklet's thread, Emscripten's Wasm Audio Worklets (web build
 *        with WebAssembly threads only).
 *
 * SDL's Emscripten audio plays through a ScriptProcessorNode, whose
 * callback runs on the browser's main thread between frames, so a long
 * frame starves the output. With WebAssembly threads the mix runs instead on
 * the audio rendering thread, as SDL's device thread runs it on the desktop:
 * @ref web_audio_output makes a Web Audio context, starts a worklet thread on
 * it, and plays an AudioWorkletNode whose process callback calls the
 * mixer's render function for each render quantum.
 *
 * Setting the worklet up is asynchronous, so @ref web_audio_output::open
 * returns once it has started and the render function is first called when
 * the node plays. A browser keeps the context suspended until a user
 * gesture: the output resumes it from within the first click, key or touch
 * (as the page's own listeners do, cmake/web/shell.html, which the context
 * is handed to as Module.alphaAudioContext), and
 * @ref platform::audio_output_unlocked reads its state.
 */

#pragma once

#include <memory>

#include <core/audio/audio_backend.hpp>

namespace platform
{
    /** @brief The audio output that plays the mix on an AudioWorklet (see the file comment). */
    std::unique_ptr<core::audio_output> make_web_audio_output();

    /**
     * @brief Whether the worklet's audio context runs; @c true when no
     *        worklet output has been opened.
     */
    bool web_audio_output_running() noexcept;
} // namespace platform
