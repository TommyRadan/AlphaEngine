// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file audio_speakers.hpp
 * @brief The speaker layouts the mixer plays to (the `audio.speakers`
 *        setting), where each speaker stands, how a spatial voice is placed
 *        over them (vector-base amplitude panning) and how a layout of more
 *        channels is folded into one of fewer (the standard downmix).
 *
 * Channels are in the order SDL and WAVE files use: stereo FL FR; quad
 * FL FR BL BR; 5.1 FL FR FC LFE BL BR; 7.1 FL FR FC LFE BL BR SL SR.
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
    /** @brief The most channels a speaker layout has, 7.1's eight. */
    inline constexpr std::uint32_t k_max_audio_channels = 8;

    /** @brief No channel: a layout's LFE channel when it has none. */
    inline constexpr std::uint32_t k_no_audio_channel = UINT32_MAX;

    /** @brief The speakers the mixer plays to. */
    enum class audio_speakers : std::uint8_t
    {
        stereo,      ///< two speakers, the default: a spatial voice is panned between them
        headphones,  ///< two channels through the head model (audio_spatialization::hrtf)
        quad,        ///< front left and right, back left and right
        surround_51, ///< 5.1: front left, right and centre, a low-frequency channel, back left and right
        surround_71, ///< 7.1: 5.1 with side left and right
    };

    /** @brief The name of @p speakers as the settings write it: "stereo", "headphones", "quad", "5.1" or "7.1". */
    ALPHA_API std::string_view to_string(audio_speakers speakers) noexcept;

    /** @brief The layout @p name names (see @ref to_string), or none. */
    ALPHA_API std::optional<audio_speakers> audio_speakers_from_string(std::string_view name) noexcept;

    /** @brief The channels of @p speakers. */
    ALPHA_API std::uint32_t channel_count(audio_speakers speakers) noexcept;

    /** @brief The low-frequency channel of @p speakers, or @ref k_no_audio_channel. */
    ALPHA_API std::uint32_t lfe_channel(audio_speakers speakers) noexcept;

    /**
     * @brief The azimuth of channel @p channel of @p speakers, in degrees
     *        from straight ahead, to the left positive: the front pair at
     *        30 degrees (quad's at 45), the back pair at 110 in 5.1 (quad's
     *        at 135, 7.1's at 150) and 7.1's sides at 90; 0 for the LFE.
     */
    ALPHA_API float speaker_azimuth(audio_speakers speakers, std::uint32_t channel) noexcept;

    /**
     * @brief The gains that place a point source at @p azimuth (degrees, to
     *        the left positive) over the speakers of @p speakers by
     *        vector-base amplitude panning: the two speakers either side of
     *        it, around the ring of every speaker but the LFE, share it at
     *        constant power, a source on a speaker playing from it alone.
     *        Channels past the layout's, and its LFE, get 0.
     */
    ALPHA_API std::array<float, k_max_audio_channels> vbap_gains(audio_speakers speakers, float azimuth) noexcept;

    /**
     * @brief The matrix that folds the channels of @p from into
     *        @p to_channels channels (1, 2, 4, 6 or 8, read as mono, stereo,
     *        quad, 5.1 and 7.1), the ITU-R BS.775 coefficients: a channel the
     *        target has stays where it is, the centre goes to the front pair
     *        at -3 dB (0.7071) each, a surround channel the target lacks goes
     *        to its side's nearest one at -3 dB (7.1's sides to the back pair
     *        whole, where it has one), the LFE is dropped where the target
     *        has none, and mono is the stereo fold's two at -3 dB.
     *        @c matrix[out][in] is input channel @c in's share of output
     *        channel @c out.
     */
    ALPHA_API std::array<std::array<float, k_max_audio_channels>, k_max_audio_channels>
    downmix_matrix(audio_speakers from, std::uint32_t to_channels) noexcept;

    /**
     * @brief The channels a device that offers @p device_channels plays a
     *        mix of @p speakers through: the layout's own when the device
     *        has as many or says nothing (0), else the largest of 8, 6, 4 and
     *        2 below both (1 for a mono device), which the mix is folded into
     *        (@ref downmix_matrix).
     */
    ALPHA_API std::uint32_t output_channels(audio_speakers speakers, std::uint32_t device_channels) noexcept;
} // namespace core
