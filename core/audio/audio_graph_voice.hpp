// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_graph_voice.hpp
 * @brief A procedural sound as a flat program of steps (oscillators, noise,
 *        envelopes, filters, delays, math, clip players) that a voice runs
 *        block by block on the mix's thread, with no allocation; and an
 *        instance of one, the state a voice plays it with.
 *
 * A program is compiled from an audio graph asset on the main thread
 * (assets/audio_graph.hpp), its steps in the order their connections need
 * them. Every step's output is a register of one block's frames, every
 * input reads a register or a constant, and a delay is split into a read at
 * the start, from what it held a block or more ago, and a write at the end,
 * so a feedback loop through a delay needs nothing computed later. Signals
 * are audio-rate: a parameter ramps across a block to its new value, a
 * trigger is a pulse of 1 on one frame, and a node that takes a trigger
 * fires on each rising edge of its input.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace core
{
    struct audio_clip;

    /** @brief What a step of an audio graph program does. */
    enum class audio_graph_op : std::uint8_t
    {
        parameter,   ///< out: the parameter, ramped across the block
        trigger,     ///< out: a pulse on the block's first frame after the trigger fired
        clip,        ///< in: trigger, rate; out: left, right — a clip, from its start on each trigger
        sine,        ///< in: frequency, amplitude, sync; out
        saw,         ///< as sine
        square,      ///< as sine
        triangle,    ///< as sine
        noise,       ///< in: amplitude; out: white noise
        envelope,    ///< in: trigger, release, attack, decay, sustain, release_time, hold; out: 0 to 1
        lowpass,     ///< in: in, cutoff, q; out — a biquad, its coefficients set per block
        highpass,    ///< as lowpass
        bandpass,    ///< as lowpass
        delay_read,  ///< out: what the delay held its time ago (in: time, read with the write's input)
        delay_write, ///< in: in; writes the delay's history
        gain,        ///< in: in, gain; out: in times gain
        mix,         ///< in: up to six; out: their sum
        add,         ///< in: a, b; out: a + b
        multiply,    ///< in: a, b; out: a times b
        map_range,   ///< in: in, in_min, in_max, out_min, out_max; out: in mapped linearly
        clamp,       ///< in: in, min, max; out
        random,      ///< in: trigger, min, max; out: a value drawn on each trigger, held between
        timer,       ///< in: interval; out: a pulse every interval seconds
    };

    /** @brief An input of a step: the register it reads, or its constant when it reads none. */
    struct audio_graph_operand
    {
        static constexpr std::uint16_t k_constant = 0xffff;
        std::uint16_t reg{k_constant};
        float constant{0.0f};
    };

    /** @brief The most inputs a step reads. */
    inline constexpr std::size_t k_audio_graph_max_inputs = 7;

    /** @brief One step of a program. */
    struct audio_graph_step
    {
        audio_graph_op op{audio_graph_op::sine};
        std::array<audio_graph_operand, k_audio_graph_max_inputs> inputs{};
        /** @brief The registers it writes (a clip's two; one for most; none for a delay's write). */
        std::array<std::uint16_t, 2> outputs{audio_graph_operand::k_constant, audio_graph_operand::k_constant};
        /** @brief The parameter, trigger, clip or delay it names, by index into the program's lists. */
        std::uint16_t index{0};
        /** @brief A clip's looping and playing from the start; unused otherwise. */
        bool loop{false};
        bool autoplay{false};
    };

    /** @brief A parameter of a program: its name, its value until set, and its range. */
    struct audio_graph_parameter
    {
        std::string name;
        float initial{0.0f};
        float min{0.0f};
        float max{1.0f};
    };

    /** @brief A compiled audio graph: its steps, the registers and state they need, and what it is driven by. */
    struct audio_graph_program
    {
        std::vector<audio_graph_step> steps;
        std::uint16_t register_count{0};
        std::vector<audio_graph_parameter> parameters;
        std::vector<std::string> triggers;
        /** @brief The clips its clip players play, by VFS path or GUID, which the voice's maker loads. */
        std::vector<std::string> clips;
        /** @brief Each delay's longest time, in seconds. */
        std::vector<float> delays;
        /** @brief Whether it is stereo (@c left and @c right) or mono (@c left on both channels). */
        bool stereo{false};
        audio_graph_operand left{};
        audio_graph_operand right{};
        /** @brief The VFS canonical identity of the file it was compiled from; empty for one built in memory. */
        std::string key;

        /** @brief The index of parameter @p name, or -1. */
        ALPHA_API int parameter_index(std::string_view name) const noexcept;
        /** @brief The index of trigger @p name, or -1. */
        ALPHA_API int trigger_index(std::string_view name) const noexcept;
    };

    /**
     * @brief A program's state as one voice plays it: its registers, each
     *        step's oscillator phase, envelope, filter, random value or
     *        timer, its delays' histories, its parameters and the triggers
     *        fired since the last block. Made on the main thread with
     *        everything it will need, then rendered on the mix's thread
     *        (@ref render) with no allocation.
     */
    class ALPHA_API audio_graph_instance
    {
    public:
        /**
         * @param program The program; held while the instance lives.
         * @param clips   The program's clips, loaded, in its order (null where one did not load: it plays silence).
         * @param seed    Seeds its noise and random values.
         */
        audio_graph_instance(std::shared_ptr<const audio_graph_program> program,
                             std::vector<std::shared_ptr<audio_clip>> clips,
                             std::uint64_t seed);

        /** @brief Sets parameter @p index to @p value (clamped to its range) from the next block, ramped across it. */
        void set_parameter(std::size_t index, float value) noexcept;

        /** @brief The value parameter @p index ramps to. */
        float parameter(std::size_t index) const noexcept;

        /** @brief Fires trigger @p index: its pulse comes on the next block's first frame. */
        void fire(std::size_t index) noexcept;

        /**
         * @brief Renders @p frames frames (at most @ref k_block_frames) at
         *        @p sample_rate into @p left and @p right, replacing what they
         *        hold.
         */
        void render(float* left, float* right, std::size_t frames, float sample_rate) noexcept;

        /** @brief The program it runs. */
        const audio_graph_program& program() const noexcept
        {
            return *m_program;
        }

        /** @brief The frames a block holds at most, as the mix renders them. */
        static constexpr std::size_t k_block_frames = 256;

    private:
        // A step's running state.
        struct step_state
        {
            double phase{0.0};
            float last_trigger{0.0f};
            float last_release{0.0f};
            // An envelope's stage (0 idle, 1 attack, 2 decay, 3 sustain, 4 release), level and time in its stage.
            int stage{0};
            float level{0.0f};
            float stage_time{0.0f};
            float release_from{0.0f};
            // A biquad's history, per channel of its input.
            float x1{0.0f};
            float x2{0.0f};
            float y1{0.0f};
            float y2{0.0f};
            // A random value held, a timer's time, a clip's place and whether it plays.
            float held{0.0f};
            bool drawn{false};
            double elapsed{0.0};
            double cursor{0.0};
            bool playing{false};
        };

        float input(const audio_graph_operand& operand, std::size_t frame) const noexcept;
        float* output(std::uint16_t reg) noexcept;
        float next_random() noexcept;
        void run(const audio_graph_step& step, step_state& state, std::size_t frames, float sample_rate) noexcept;

        std::shared_ptr<const audio_graph_program> m_program;
        std::vector<std::shared_ptr<audio_clip>> m_clips;
        std::vector<float> m_registers;
        std::vector<step_state> m_states;
        std::vector<float> m_parameters;
        std::vector<float> m_parameter_targets;
        std::vector<std::uint8_t> m_fired;
        // Each delay's history: a ring of its longest time and a block, and where the next write goes.
        std::vector<std::vector<float>> m_delays;
        std::vector<std::size_t> m_delay_writes;
        std::uint64_t m_random{0};
        std::array<float, k_block_frames> m_discard{};
    };
} // namespace core
