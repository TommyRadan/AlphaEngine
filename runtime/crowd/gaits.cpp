// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "crowd"

#include <runtime/crowd/gaits.hpp>

#include <algorithm>
#include <charconv>
#include <limits>
#include <optional>

#include <core/log.hpp>
#include <core/settings_parse.hpp>

namespace
{
    std::string_view trim(std::string_view text)
    {
        const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
        while (!text.empty() && space(text.front()))
        {
            text.remove_prefix(1);
        }
        while (!text.empty() && space(text.back()))
        {
            text.remove_suffix(1);
        }
        return text;
    }
} // namespace

std::vector<runtime::crowd::gait> runtime::crowd::parse_gaits(std::string_view text)
{
    std::vector<gait> gaits;
    while (!text.empty())
    {
        const std::size_t comma = text.find(',');
        const std::string_view entry = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        const std::size_t equals = entry.find('=');
        const std::string_view clip = trim(entry.substr(0, equals));
        if (clip.empty())
        {
            if (!trim(entry).empty())
            {
                LOG_WRN("crowd gaits: '%.*s' names no clip, left out",
                        static_cast<int>(trim(entry).size()),
                        trim(entry).data());
            }
            continue;
        }
        gait parsed{.clip = std::string{clip}};
        if (equals != std::string_view::npos)
        {
            const std::string_view number = trim(entry.substr(equals + 1));
            // Read in the C locale whatever locale the game set, as the settings read their numbers.
            const std::optional<float> speed = core::parse_float(number, 0.0f, std::numeric_limits<float>::max());
            if (!speed.has_value())
            {
                LOG_WRN("crowd gaits: '%.*s' has no speed of zero or more after its '=', left out",
                        static_cast<int>(trim(entry).size()),
                        trim(entry).data());
                continue;
            }
            parsed.speed = speed;
        }
        gaits.push_back(std::move(parsed));
    }
    return gaits;
}

std::string runtime::crowd::format_gaits(const std::vector<gait>& gaits)
{
    std::string text;
    for (const gait& entry : gaits)
    {
        if (!text.empty())
        {
            text += ", ";
        }
        text += entry.clip;
        if (entry.speed.has_value())
        {
            // The shortest digits that read back as the same float, with a full stop whatever the locale.
            char number[32];
            const std::to_chars_result written = std::to_chars(number, number + sizeof(number), *entry.speed);
            text += '=';
            text.append(number, written.ptr);
        }
    }
    return text;
}

std::size_t runtime::crowd::select_gait(float speed, std::span<const float> speeds, std::size_t previous)
{
    if (speeds.empty())
    {
        return 0;
    }
    // The nearest by speed, a speed on a midpoint to the faster: the first whose upper midpoint lies past it.
    std::size_t nearest = speeds.size() - 1;
    for (std::size_t index = 0; index + 1 < speeds.size(); ++index)
    {
        if (speed < 0.5f * (speeds[index] + speeds[index + 1]))
        {
            nearest = index;
            break;
        }
    }
    if (previous >= speeds.size() || nearest == previous)
    {
        return nearest;
    }
    // Leaving the gait played: only past the midpoint between them by a share of their gap.
    const float a = speeds[std::min(previous, nearest)];
    const float b = speeds[std::max(previous, nearest)];
    const float midpoint = 0.5f * (a + b);
    const float margin = gait_hysteresis * (b - a);
    const bool past = nearest > previous ? speed >= midpoint + margin : speed <= midpoint - margin;
    return past ? nearest : previous;
}

float runtime::crowd::gait_rate(float speed, float gait_speed)
{
    if (gait_speed <= 0.0f)
    {
        return 1.0f;
    }
    return std::clamp(speed / gait_speed, 0.5f, 2.0f);
}
