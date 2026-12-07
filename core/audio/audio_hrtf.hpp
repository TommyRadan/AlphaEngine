// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_hrtf.hpp
 * @brief How the mix places a spatial voice (@ref core::audio_spatialization),
 *        and the head model that renders a mono voice binaurally: the cues of
 *        a direction (@ref core::compute_hrtf_cues) and the renderer that
 *        applies them to a voice block by block (@ref core::hrtf_renderer).
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include <core/export.hpp>

namespace core
{
    /**
     * @brief How the mix places a spatial voice against the listener: the
     *        `audio.spatialization` setting.
     */
    enum class audio_spatialization : std::uint8_t
    {
        /**
         * @brief Stereo panning by how far to the listener's side the voice
         *        is: no elevation, and front and back sound alike. The default.
         */
        panning,
        /**
         * @brief Binaural rendering through a model of the head and the
         *        outer ear (@ref compute_hrtf_cues), for headphones: a mono
         *        voice reaches each ear with its own delay and spectrum, so
         *        above, below, in front and behind sound apart. A stereo voice
         *        is panned as it is with @ref panning.
         */
        hrtf,
    };

    /** @brief The name of @p mode as a setting or a script writes it ("panning", "hrtf"). */
    ALPHA_API std::string_view to_string(audio_spatialization mode) noexcept;

    /** @brief The spatialization named @p name, or none for a name no mode has. */
    ALPHA_API std::optional<audio_spatialization> audio_spatialization_from_string(std::string_view name) noexcept;

    /**
     * @brief A direction from the centre of the listener's head, in the
     *        head's own frame, of unit length: how far it points to the
     *        listener's right, up and forward.
     */
    struct hrtf_direction
    {
        float right{0.0f};
        float up{0.0f};
        float forward{1.0f};
    };

    /**
     * @brief The binaural cues of one direction (@ref compute_hrtf_cues):
     *        what reaches each ear, left (0) then right (1), in frames at the
     *        rate they were computed for.
     */
    struct hrtf_cues
    {
        /** @brief The echoes the outer ear adds after the direct sound. */
        static constexpr std::size_t k_pinna_echoes = 5;

        /** @brief When the sound reaches each ear, in frames after it reaches the centre of the head. */
        std::array<float, 2> delay{};
        /**
         * @brief The gain the head-shadow filter gives each ear at high
         *        frequencies; at low frequencies it is 1. Above 1 the ear
         *        faces the sound, below 1 the head (or, behind the listener,
         *        the outer ear) shadows it.
         */
        std::array<float, 2> shadow{1.0f, 1.0f};
        /** @brief Each pinna echo's delay after the direct sound, in frames; the same at both ears. */
        std::array<float, k_pinna_echoes> echo_delay{};
    };

    /**
     * @brief The cues of a sound from @p direction, at @p sample_rate frames a
     *        second: a structural model of the head after Brown and Duda
     *        ("A structural model for binaural sound synthesis", 1998), which
     *        needs no measured data.
     *
     * - **Interaural time difference.** The head is a sphere of radius
     *   @ref k_hrtf_head_radius; the sound reaches an ear the angle @e t
     *   between the ear's axis and the direction allows, after
     *   (a / c)(1 - cos t) while the ear faces it and (a / c)(1 + t - pi / 2)
     *   round the head, so a sound on the left reaches the left ear first and
     *   one straight ahead reaches both at once.
     * - **Head shadow.** Each ear's one-pole, one-zero shelf (@ref
     *   hrtf_renderer) passes low frequencies as they are and scales high
     *   ones, above about 1.2 kHz, by alpha(t) = 1.05 + 0.95 cos(t * 180 / 150):
     *   twice as loud facing the ear, a tenth at 150 degrees from it. A sound
     *   behind the listener is scaled down further, by up to half straight
     *   behind, as the outer ear shadows it.
     * - **Pinna echoes.** The outer ear adds five echoes, of gains 0.5, -1,
     *   0.5, -0.25 and 0.25, whose delays, in frames at 44.1 kHz scaled to
     *   @p sample_rate, are A cos(lateral) sin(D (90 - elevation)) + B, with
     *   A = 1, 5, 5, 5, 5, B = 2, 4, 7, 11, 13 and D = 1, 0.5, 0.5, 0.5, 0.5.
     *   The lateral angle is the direction's angle out of the median plane,
     *   the vertical plane midway between the ears, and the elevation its
     *   angle round the axis through the ears, up from straight ahead; both
     *   are taken on the direction mirrored to the front. The echoes cut a
     *   comb of notches between 4 and 16 kHz that moves with the elevation,
     *   and a sound behind the listener is told from its mirror image in
     *   front by the outer ear's shadow.
     *
     * Every cue is a continuous function of the direction, so a sound moving
     * round the head moves its cues smoothly. @p direction need not be of unit
     * length; a zero one is taken as straight ahead.
     */
    ALPHA_API hrtf_cues compute_hrtf_cues(const hrtf_direction& direction, float sample_rate) noexcept;

    /** @brief The radius, in metres, of the sphere the head model takes the head for. */
    inline constexpr float k_hrtf_head_radius = 0.0875f;
    /** @brief The speed of sound, in metres a second, the head model's delays are computed with. */
    inline constexpr float k_hrtf_speed_of_sound = 343.0f;

    /**
     * @brief Renders one mono voice binaurally: keeps the voice's last frames
     *        and, per ear, delays them by that ear's cues, adds the pinna
     *        echoes and runs the head-shadow shelf.
     *
     * The mix hands it a block at a time (@ref begin_block) with the cues and
     * the gain of the voice's direction and distance in that block, then each
     * of the block's frames (@ref render). Every cue glides from the last
     * block's to the new one across the block, a delay read between frames,
     * so a sound or a listener moving, or turning, changes no sample abruptly;
     * the first block after @ref reset starts at its own cues. The shelf's
     * pole does not depend on the direction, so moving its gain keeps it
     * stable. The cost is the same for every block: twelve interpolated reads
     * and two first-order filters a frame, and no allocation.
     */
    class ALPHA_API hrtf_renderer
    {
    public:
        /** @brief The frames of the voice it keeps: more than the longest delay a cue gives at 48 kHz. */
        static constexpr std::size_t k_history_frames = 64;

        /** @brief A renderer at 48 kHz, the mixer's rate. */
        hrtf_renderer() noexcept : hrtf_renderer(48000.0f) {}

        /**
         * @param sample_rate The rate, in frames a second, of what it renders;
         *                    the shelf's corner frequency is fixed at it.
         */
        explicit hrtf_renderer(float sample_rate) noexcept;

        /** @brief Forgets the voice's frames and the filters' state: a voice that starts now. */
        void reset() noexcept;

        /**
         * @brief Starts a block of @p frame_count frames that glides from the
         *        last block's cues and gain to @p cues and @p gain. Delays past
         *        what the history holds are clamped to it.
         */
        void begin_block(const hrtf_cues& cues, float gain, std::size_t frame_count) noexcept;

        /**
         * @brief Takes frame @p frame of the block (counted from 0) of the
         *        voice, @p input, and adds what reaches the left ear to
         *        @p out[0] and the right ear to @p out[1].
         */
        void render(float input, std::size_t frame, float* out) noexcept;

        /**
         * @brief Whether it has been handed enough frames since @ref reset for
         *        every delay to read the voice: until then, the frames before
         *        the reset read as silence.
         */
        bool settled() const noexcept
        {
            return m_fed >= k_history_frames;
        }

    private:
        // One frame's read of the history, @p delay frames before the newest.
        float read(float delay) const noexcept;

        std::array<float, k_history_frames> m_history{};
        std::size_t m_newest{0};
        // The frames handed over since the last reset, up to the history's length.
        std::size_t m_fed{0};
        // The shelf's coefficients that do not move: its corner over the
        // sample rate, and its pole.
        float m_corner{0.0f};
        float m_pole{0.0f};
        // Per ear, the shelf's last input and output.
        std::array<float, 2> m_shelf_input{};
        std::array<float, 2> m_shelf_output{};
        // The cues and gain the block glides from and to, and the share of
        // the way one frame takes it.
        hrtf_cues m_from{};
        hrtf_cues m_to{};
        float m_gain_from{0.0f};
        float m_gain_to{0.0f};
        float m_frame_share{1.0f};
        bool m_primed{false};
    };
} // namespace core
