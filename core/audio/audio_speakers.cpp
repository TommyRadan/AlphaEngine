// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/audio/audio_speakers.hpp>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include <core/math/constants.hpp>

namespace core
{
    namespace
    {
        // What a channel carries.
        enum class role : std::uint8_t
        {
            front_left,
            front_right,
            centre,
            lfe,
            back_left,
            back_right,
            side_left,
            side_right,
        };

        constexpr float k_minus_3_db = 0.70710678f;

        struct layout_info
        {
            audio_speakers speakers;
            std::string_view name;
            std::uint32_t channels;
            std::array<role, k_max_audio_channels> roles;
            std::array<float, k_max_audio_channels> azimuths;
        };

        constexpr std::array<layout_info, 5> k_layouts{{
            {audio_speakers::stereo, "stereo", 2, {role::front_left, role::front_right}, {30.0f, -30.0f}},
            {audio_speakers::headphones, "headphones", 2, {role::front_left, role::front_right}, {30.0f, -30.0f}},
            {audio_speakers::quad,
             "quad",
             4,
             {role::front_left, role::front_right, role::back_left, role::back_right},
             {45.0f, -45.0f, 135.0f, -135.0f}},
            {audio_speakers::surround_51,
             "5.1",
             6,
             {role::front_left, role::front_right, role::centre, role::lfe, role::back_left, role::back_right},
             {30.0f, -30.0f, 0.0f, 0.0f, 110.0f, -110.0f}},
            {audio_speakers::surround_71,
             "7.1",
             8,
             {role::front_left,
              role::front_right,
              role::centre,
              role::lfe,
              role::back_left,
              role::back_right,
              role::side_left,
              role::side_right},
             {30.0f, -30.0f, 0.0f, 0.0f, 150.0f, -150.0f, 90.0f, -90.0f}},
        }};

        const layout_info& info(audio_speakers speakers) noexcept
        {
            for (const layout_info& layout : k_layouts)
            {
                if (layout.speakers == speakers)
                {
                    return layout;
                }
            }
            return k_layouts[0];
        }

        // The layout a device of @p channels channels plays: stereo for 2 (and for mono, folded further).
        audio_speakers layout_of(std::uint32_t channels) noexcept
        {
            switch (channels)
            {
            case 4:
                return audio_speakers::quad;
            case 6:
                return audio_speakers::surround_51;
            case 8:
                return audio_speakers::surround_71;
            default:
                return audio_speakers::stereo;
            }
        }

        // The channel of @p layout that carries @p wanted, or k_no_audio_channel.
        std::uint32_t channel_of(const layout_info& layout, role wanted) noexcept
        {
            for (std::uint32_t channel = 0; channel < layout.channels; ++channel)
            {
                if (layout.roles[channel] == wanted)
                {
                    return channel;
                }
            }
            return k_no_audio_channel;
        }

        // An angle in degrees, wrapped into [-180, 180).
        float wrapped(float degrees) noexcept
        {
            float angle = std::fmod(degrees + 180.0f, 360.0f);
            if (angle < 0.0f)
            {
                angle += 360.0f;
            }
            return angle - 180.0f;
        }

        float radians(float degrees) noexcept
        {
            return degrees * core::math::pi / 180.0f;
        }
    } // namespace

    std::string_view to_string(audio_speakers speakers) noexcept
    {
        return info(speakers).name;
    }

    std::optional<audio_speakers> audio_speakers_from_string(std::string_view name) noexcept
    {
        for (const layout_info& layout : k_layouts)
        {
            if (layout.name == name)
            {
                return layout.speakers;
            }
        }
        return std::nullopt;
    }

    std::uint32_t channel_count(audio_speakers speakers) noexcept
    {
        return info(speakers).channels;
    }

    std::uint32_t lfe_channel(audio_speakers speakers) noexcept
    {
        return channel_of(info(speakers), role::lfe);
    }

    float speaker_azimuth(audio_speakers speakers, std::uint32_t channel) noexcept
    {
        const layout_info& layout = info(speakers);
        return channel < layout.channels ? layout.azimuths[channel] : 0.0f;
    }

    std::array<float, k_max_audio_channels> vbap_gains(audio_speakers speakers, float azimuth) noexcept
    {
        const layout_info& layout = info(speakers);
        std::array<float, k_max_audio_channels> gains{};
        // The ring: every speaker but the LFE, by azimuth.
        std::array<std::pair<float, std::uint32_t>, k_max_audio_channels> ring{};
        std::size_t count = 0;
        for (std::uint32_t channel = 0; channel < layout.channels; ++channel)
        {
            if (layout.roles[channel] != role::lfe)
            {
                ring[count++] = {wrapped(layout.azimuths[channel]), channel};
            }
        }
        if (count == 0)
        {
            return gains;
        }
        // An insertion sort of the few speakers in the ring; std::sort's threshold of sixteen
        // elements reads past the eight a ring holds, as GCC's bounds analysis sees it.
        for (std::size_t index = 1; index < count; ++index)
        {
            const std::pair<float, std::uint32_t> speaker = ring[index];
            std::size_t at = index;
            for (; at > 0 && speaker < ring[at - 1]; --at)
            {
                ring[at] = ring[at - 1];
            }
            ring[at] = speaker;
        }
        const float source = std::isfinite(azimuth) ? wrapped(azimuth) : 0.0f;
        for (std::size_t index = 0; index < count; ++index)
        {
            const auto [from, first] = ring[index];
            const auto [to_raw, second] = ring[(index + 1) % count];
            // The arc from this speaker anticlockwise to the next, wrapping round at the back.
            const float to = index + 1 < count ? to_raw : to_raw + 360.0f;
            float at = source;
            if (at < from)
            {
                at += 360.0f;
            }
            if (at > to || count == 1)
            {
                continue;
            }
            const float arc = to - from;
            float g1 = 0.0f;
            float g2 = 0.0f;
            if (arc < 179.0f)
            {
                // Vector-base amplitude panning: the source's direction as a
                // sum of the two speakers', normalised to constant power.
                const float x1 = std::cos(radians(from));
                const float y1 = std::sin(radians(from));
                const float x2 = std::cos(radians(to));
                const float y2 = std::sin(radians(to));
                const float px = std::cos(radians(at));
                const float py = std::sin(radians(at));
                const float det = x1 * y2 - y1 * x2;
                g1 = (px * y2 - py * x2) / det;
                g2 = (x1 * py - y1 * px) / det;
            }
            else
            {
                // An arc of half the circle or more (the back of a stereo
                // pair) has no base of two directions: the source crosses it
                // at constant power by its share of the arc.
                const float share = (at - from) / arc;
                g1 = std::cos(share * core::math::half_pi);
                g2 = std::sin(share * core::math::half_pi);
            }
            g1 = std::max(g1, 0.0f);
            g2 = std::max(g2, 0.0f);
            const float norm = std::sqrt(g1 * g1 + g2 * g2);
            if (norm > 0.0f)
            {
                gains[first] += g1 / norm;
                gains[second] += g2 / norm;
            }
            return gains;
        }
        // A single speaker plays everything.
        gains[ring[0].second] = 1.0f;
        return gains;
    }

    std::array<std::array<float, k_max_audio_channels>, k_max_audio_channels>
    downmix_matrix(audio_speakers from, std::uint32_t to_channels) noexcept
    {
        std::array<std::array<float, k_max_audio_channels>, k_max_audio_channels> matrix{};
        const layout_info& source = info(from);
        const layout_info& target = info(layout_of(to_channels));
        for (std::uint32_t in = 0; in < source.channels; ++in)
        {
            const role carried = source.roles[in];
            if (const std::uint32_t out = channel_of(target, carried); out != k_no_audio_channel)
            {
                matrix[out][in] = 1.0f;
                continue;
            }
            const auto add = [&](role wanted, float gain)
            {
                if (const std::uint32_t out = channel_of(target, wanted); out != k_no_audio_channel)
                {
                    matrix[out][in] += gain;
                    return true;
                }
                return false;
            };
            switch (carried)
            {
            case role::centre:
                add(role::front_left, k_minus_3_db);
                add(role::front_right, k_minus_3_db);
                break;
            case role::lfe:
                break;
            case role::back_left:
                if (!add(role::side_left, 1.0f))
                {
                    add(role::front_left, k_minus_3_db);
                }
                break;
            case role::back_right:
                if (!add(role::side_right, 1.0f))
                {
                    add(role::front_right, k_minus_3_db);
                }
                break;
            case role::side_left:
                if (!add(role::back_left, 1.0f))
                {
                    add(role::front_left, k_minus_3_db);
                }
                break;
            case role::side_right:
                if (!add(role::back_right, 1.0f))
                {
                    add(role::front_right, k_minus_3_db);
                }
                break;
            case role::front_left:
            case role::front_right:
                break;
            }
        }
        if (to_channels == 1)
        {
            // Mono: the stereo fold's two channels at -3 dB each.
            std::array<float, k_max_audio_channels> mono{};
            for (std::uint32_t in = 0; in < k_max_audio_channels; ++in)
            {
                mono[in] = k_minus_3_db * (matrix[0][in] + matrix[1][in]);
            }
            matrix = {};
            matrix[0] = mono;
        }
        return matrix;
    }

    std::uint32_t output_channels(audio_speakers speakers, std::uint32_t device_channels) noexcept
    {
        const std::uint32_t wanted = channel_count(speakers);
        if (device_channels == 0 || device_channels >= wanted)
        {
            return wanted;
        }
        if (device_channels == 1)
        {
            return 1;
        }
        for (const std::uint32_t candidate : {8u, 6u, 4u, 2u})
        {
            if (candidate <= device_channels && candidate <= wanted)
            {
                return candidate;
            }
        }
        return 2;
    }
} // namespace core
