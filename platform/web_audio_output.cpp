// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <platform/web_audio_output.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <emscripten/em_js.h>
#include <emscripten/html5.h>
#include <emscripten/webaudio.h>

#include <core/log.hpp>

// Hands the page the worklet's audio context (Module.alphaAudioContext), which its prompt watches and its gesture
// listeners resume (cmake/web/shell.html).
// clang-format off
EM_JS(void, alpha_expose_audio_context, (int handle), {
    if (typeof EmAudio !== 'undefined' && EmAudio[handle])
    {
        Module['alphaAudioContext'] = EmAudio[handle];
    }
});
// clang-format on

namespace platform
{
    namespace
    {
        // The worklet thread's stack.
        constexpr std::uint32_t k_stack_size = 64 * 1024;
        // The most frames one render quantum asks for; Web Audio's is 128.
        constexpr std::size_t k_max_quantum = 4096;

        // The context the open output plays on, for audio_output_unlocked(); 0 for none.
        std::atomic<EMSCRIPTEN_WEBAUDIO_T> g_context{0};

        // What the worklet thread reads. It outlives the output: a process
        // call already under way when the output closes still reads it, so
        // once the context exists it is never freed (one per open, and the
        // engine opens one).
        struct worklet_state
        {
            core::audio_output::render_function render;
            std::uint32_t channels{0};
            std::vector<float> interleaved;
            std::vector<std::uint8_t> stack;
            EMSCRIPTEN_WEBAUDIO_T context{0};
            EMSCRIPTEN_AUDIO_WORKLET_NODE_T node{0};
            // Set while the node may render; a process call counts itself in
            // rendering before it reads open, so close() waits out one that
            // saw it set.
            std::atomic<bool> open{false};
            std::atomic<int> rendering{0};
        };

        // The render quantum: the mix rendered interleaved, then spread
        // over the output's planar channels.
        bool process(int /*input_count*/,
                     const AudioSampleFrame* /*inputs*/,
                     int output_count,
                     AudioSampleFrame* outputs,
                     int /*parameter_count*/,
                     const AudioParamFrame* /*parameters*/,
                     void* user)
        {
            auto* const state = static_cast<worklet_state*>(user);
            if (output_count < 1)
            {
                return true;
            }
            AudioSampleFrame& output = outputs[0];
            const auto frames = static_cast<std::size_t>(output.samplesPerChannel);
            const auto channels = static_cast<std::size_t>(output.numberOfChannels);
            state->rendering.fetch_add(1);
            if (!state->open.load() || frames > k_max_quantum || channels != state->channels)
            {
                std::fill(output.data, output.data + frames * channels, 0.0f);
                state->rendering.fetch_sub(1);
                return true;
            }
            state->render(state->interleaved.data(), frames);
            for (std::size_t channel = 0; channel < channels; ++channel)
            {
                float* const planar = output.data + channel * frames;
                for (std::size_t frame = 0; frame < frames; ++frame)
                {
                    planar[frame] = state->interleaved[frame * channels + channel];
                }
            }
            state->rendering.fetch_sub(1);
            return true;
        }

        // A gesture resumes the suspended context from within its handler,
        // as a browser requires; the event goes on to everyone else.
        bool resume_on_gesture(int /*type*/, const void* /*event*/, void* user)
        {
            auto* const state = static_cast<worklet_state*>(user);
            if (state->context != 0 && emscripten_audio_context_state(state->context) != AUDIO_CONTEXT_STATE_RUNNING)
            {
                emscripten_resume_audio_context_sync(state->context);
            }
            return false;
        }

        bool resume_on_mouse(int type, const EmscriptenMouseEvent* event, void* user)
        {
            return resume_on_gesture(type, event, user);
        }

        bool resume_on_key(int type, const EmscriptenKeyboardEvent* event, void* user)
        {
            return resume_on_gesture(type, event, user);
        }

        bool resume_on_touch(int type, const EmscriptenTouchEvent* event, void* user)
        {
            return resume_on_gesture(type, event, user);
        }

        void on_processor_created(EMSCRIPTEN_WEBAUDIO_T context, bool success, void* user)
        {
            auto* const state = static_cast<worklet_state*>(user);
            if (!success)
            {
                LOG_ERR("Web audio: the AudioWorklet processor could not be created; the mix plays nothing");
                return;
            }
            // Web Audio copies the counts as the node is made.
            int output_channels[] = {static_cast<int>(state->channels)};
            EmscriptenAudioWorkletNodeCreateOptions options{};
            options.numberOfInputs = 0;
            options.numberOfOutputs = 1;
            options.outputChannelCounts = output_channels;
            state->node = emscripten_create_wasm_audio_worklet_node(context, "alpha_mixer", &options, &process, state);
            emscripten_audio_node_connect(state->node, context, 0, 0);
            LOG_INF("Web audio: the mix plays on an AudioWorklet, %u channel(s)", state->channels);
        }

        void on_thread_started(EMSCRIPTEN_WEBAUDIO_T context, bool success, void* user)
        {
            if (!success)
            {
                LOG_ERR("Web audio: the AudioWorklet thread did not start; the mix plays nothing");
                return;
            }
            WebAudioWorkletProcessorCreateOptions options{};
            options.name = "alpha_mixer";
            emscripten_create_wasm_audio_worklet_processor_async(context, &options, &on_processor_created, user);
        }

        class web_audio_output final : public core::audio_output
        {
        public:
            ~web_audio_output() override
            {
                close();
            }

            bool
            open(std::uint32_t sample_rate, std::uint32_t channels, render_function render, std::string& error) override
            {
                close();
                if (channels == 0)
                {
                    error = "no channels to play";
                    return false;
                }
                EmscriptenWebAudioCreateAttributes attributes{};
                attributes.latencyHint = "interactive";
                attributes.sampleRate = sample_rate;
                const EMSCRIPTEN_WEBAUDIO_T context = emscripten_create_audio_context(&attributes);
                if (context == 0)
                {
                    error = "the browser made no Web Audio context";
                    return false;
                }
                m_state = new worklet_state{};
                m_state->render = std::move(render);
                m_state->channels = channels;
                m_state->interleaved.assign(k_max_quantum * channels, 0.0f);
                m_state->stack.assign(k_stack_size, 0);
                m_state->context = context;
                m_state->open.store(true);
                m_rate = sample_rate;
                m_channels = channels;
                alpha_expose_audio_context(static_cast<int>(context));
                g_context.store(context);
                emscripten_set_mousedown_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, m_state, false, &resume_on_mouse);
                emscripten_set_keydown_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, m_state, false, &resume_on_key);
                emscripten_set_touchstart_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, m_state, false, &resume_on_touch);
                emscripten_start_wasm_audio_worklet_thread_async(
                    context, m_state->stack.data(), k_stack_size, &on_thread_started, m_state);
                return true;
            }

            void close() override
            {
                if (m_state == nullptr)
                {
                    return;
                }
                // No render call runs past this: one that counted itself in
                // before open was cleared is waited out, and every later one
                // sees it cleared.
                m_state->open.store(false);
                while (m_state->rendering.load() != 0)
                {
                }
                m_state->render = nullptr;
                g_context.store(0);
                emscripten_destroy_audio_context(m_state->context);
                m_state->context = 0;
                // The state stays for a process call the context still makes as it closes (worklet_state).
                m_state = nullptr;
            }

            std::string name() const override
            {
                return "Web Audio AudioWorklet (" + std::to_string(m_rate) + " Hz, " + std::to_string(m_channels) +
                       " channel(s))";
            }

        private:
            worklet_state* m_state{nullptr};
            std::uint32_t m_rate{0};
            std::uint32_t m_channels{0};
        };
    } // namespace

    std::unique_ptr<core::audio_output> make_web_audio_output()
    {
        return std::make_unique<web_audio_output>();
    }

    bool web_audio_output_running() noexcept
    {
        const EMSCRIPTEN_WEBAUDIO_T context = g_context.load();
        return context == 0 || emscripten_audio_context_state(context) == AUDIO_CONTEXT_STATE_RUNNING;
    }
} // namespace platform
