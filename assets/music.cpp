// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/music.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>

#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::json;

        struct named_boundary
        {
            std::string_view name;
            music_boundary boundary;
        };

        constexpr std::array<named_boundary, 4> k_boundaries = {{
            {"now", music_boundary::now},
            {"beat", music_boundary::beat},
            {"bar", music_boundary::bar},
            {"end", music_boundary::end},
        }};

        bool fail(std::string& error, const std::string& message)
        {
            error = message;
            return false;
        }

        // Reads @p entry's number @p key into @p out, from @p min to @p max.
        bool read_number(const json& entry, const char* key, double min, double max, double& out, std::string& error)
        {
            const auto found = entry.find(key);
            if (found == entry.end())
            {
                return true;
            }
            if (!found->is_number() || !std::isfinite(found->get<double>()) || found->get<double>() < min ||
                found->get<double>() > max)
            {
                return fail(error,
                            std::string{"'"} + key + "' is " + found->dump() + ", not a number from " +
                                std::to_string(min) + " to " + std::to_string(max));
            }
            out = found->get<double>();
            return true;
        }

        bool read_float(const json& entry, const char* key, double min, double max, float& out, std::string& error)
        {
            double value = out;
            if (!read_number(entry, key, min, max, value, error))
            {
                return false;
            }
            out = static_cast<float>(value);
            return true;
        }

        bool read_string(const json& entry, const char* key, std::string& out, std::string& error)
        {
            const auto found = entry.find(key);
            if (found == entry.end())
            {
                return true;
            }
            if (!found->is_string())
            {
                return fail(error, std::string{"'"} + key + "' is " + found->dump() + ", not a string");
            }
            out = found->get<std::string>();
            return true;
        }

        // Reads @p entry's pair @p key, [a, b] or one number for both, into @p first and @p second.
        bool read_pair(const json& entry, const char* key, float& first, float& second, std::string& error)
        {
            const auto found = entry.find(key);
            if (found == entry.end())
            {
                return true;
            }
            const auto finite = [](const json& value)
            { return value.is_number() && std::isfinite(value.get<double>()); };
            if (finite(*found))
            {
                first = second = found->get<float>();
                return true;
            }
            if (found->is_array() && found->size() == 2 && finite((*found)[0]) && finite((*found)[1]))
            {
                first = (*found)[0].get<float>();
                second = (*found)[1].get<float>();
                return true;
            }
            return fail(error,
                        std::string{"'"} + key + "' is " + found->dump() + ", not a number or a pair of numbers");
        }

        bool read_boundary(const json& entry, music_boundary& out, std::string& error)
        {
            std::string name{music_boundary_name(out)};
            if (!read_string(entry, "at", name, error))
            {
                return false;
            }
            for (const named_boundary& candidate : k_boundaries)
            {
                if (candidate.name == name)
                {
                    out = candidate.boundary;
                    return true;
                }
            }
            return fail(error, "'at' is \"" + name + "\", not now, beat, bar or end");
        }

        // The index of the segment named @p name in @p segments, or nothing.
        std::optional<std::size_t> segment_named(const std::vector<music_segment>& segments, std::string_view name)
        {
            for (std::size_t index = 0; index < segments.size(); ++index)
            {
                if (segments[index].name == name)
                {
                    return index;
                }
            }
            return std::nullopt;
        }

        // The array @p key of @p document, empty when absent; false when it is not an array.
        bool array_of(const json& document, const char* key, const json*& out, std::string& error)
        {
            static const json k_empty = json::array();
            const auto found = document.find(key);
            if (found == document.end())
            {
                out = &k_empty;
                return true;
            }
            if (!found->is_array())
            {
                return fail(error, std::string{"'"} + key + "' is not an array");
            }
            out = &*found;
            return true;
        }

        bool read_segments(const json& document, music& out, std::string& error)
        {
            const json* segments = nullptr;
            if (!array_of(document, "segments", segments, error))
            {
                return false;
            }
            for (const json& entry : *segments)
            {
                music_segment segment;
                double bars = 1.0;
                double entry_beats = 0.0;
                if (!entry.is_object() || !read_string(entry, "name", segment.name, error) ||
                    !read_number(entry, "bars", 1.0, 4096.0, bars, error) ||
                    !read_number(entry, "entry", 0.0, 64.0, entry_beats, error))
                {
                    return fail(error, "a segment: " + (error.empty() ? std::string{"is not an object"} : error));
                }
                if (segment.name.empty() || segment_named(out.segments, segment.name).has_value())
                {
                    return fail(error, "a segment has no name, or one another segment has");
                }
                segment.bars = static_cast<std::uint32_t>(bars);
                segment.entry_beats = static_cast<float>(entry_beats);
                const json* stems = nullptr;
                if (!array_of(entry, "stems", stems, error) || stems->empty())
                {
                    return fail(error, "segment '" + segment.name + "' has no stems");
                }
                for (const json& stem_entry : *stems)
                {
                    music_stem stem;
                    if (!stem_entry.is_object() || !read_string(stem_entry, "clip", stem.clip, error) ||
                        !read_float(stem_entry, "gain", 0.0, 16.0, stem.gain, error) ||
                        !read_string(stem_entry, "parameter", stem.parameter, error) ||
                        !read_pair(stem_entry, "range", stem.range_min, stem.range_max, error) ||
                        !read_pair(stem_entry, "fade", stem.fade_in, stem.fade_out, error))
                    {
                        return fail(error, "segment '" + segment.name + "': a stem: " + error);
                    }
                    if (stem.clip.empty() || stem.range_min > stem.range_max || stem.fade_in < 0.0f ||
                        stem.fade_out < 0.0f)
                    {
                        return fail(error,
                                    "segment '" + segment.name +
                                        "': a stem names no clip, or its range or fades are out of order");
                    }
                    segment.stems.push_back(std::move(stem));
                }
                out.segments.push_back(std::move(segment));
            }
            if (out.segments.empty())
            {
                return fail(error, "the music has no segments");
            }
            return true;
        }

        bool read_states(const json& document, music& out, std::string& error)
        {
            const json* states = nullptr;
            if (!array_of(document, "states", states, error))
            {
                return false;
            }
            for (const json& entry : *states)
            {
                music_state state;
                if (!entry.is_object() || !read_string(entry, "name", state.name, error) || state.name.empty() ||
                    out.find_state(state.name) != nullptr)
                {
                    return fail(error, "a state has no name, or one another state has");
                }
                const json* names = nullptr;
                if (!array_of(entry, "segments", names, error) || names->empty())
                {
                    return fail(error, "state '" + state.name + "' plays no segments");
                }
                for (const json& name : *names)
                {
                    const std::optional<std::size_t> index =
                        name.is_string() ? segment_named(out.segments, name.get<std::string>()) : std::nullopt;
                    if (!index.has_value())
                    {
                        return fail(error, "state '" + state.name + "' names " + name.dump() + ", no segment");
                    }
                    state.segments.push_back(*index);
                }
                out.states.push_back(std::move(state));
            }
            if (out.states.empty())
            {
                return fail(error, "the music has no states");
            }
            return true;
        }

        bool read_transitions(const json& document, music& out, std::string& error)
        {
            const json* transitions = nullptr;
            if (!array_of(document, "transitions", transitions, error))
            {
                return false;
            }
            for (const json& entry : *transitions)
            {
                music_transition transition;
                std::string segment;
                if (!entry.is_object() || !read_string(entry, "from", transition.from, error) ||
                    !read_string(entry, "to", transition.to, error) || !read_boundary(entry, transition.at, error) ||
                    !read_float(entry, "fade_out", 0.0, 60.0, transition.fade_out, error) ||
                    !read_float(entry, "fade_in", 0.0, 60.0, transition.fade_in, error) ||
                    !read_string(entry, "segment", segment, error))
                {
                    return fail(error, "a transition: " + error);
                }
                if (transition.from == "*")
                {
                    transition.from.clear();
                }
                if ((!transition.from.empty() && out.find_state(transition.from) == nullptr) ||
                    out.find_state(transition.to) == nullptr)
                {
                    return fail(error, "a transition names a state that is not there");
                }
                if (!segment.empty())
                {
                    transition.segment = segment_named(out.segments, segment);
                    if (!transition.segment.has_value())
                    {
                        return fail(error, "a transition names '" + segment + "', no segment");
                    }
                }
                out.transitions.push_back(std::move(transition));
            }
            return true;
        }

        bool read_stingers(const json& document, music& out, std::string& error)
        {
            const json* stingers = nullptr;
            if (!array_of(document, "stingers", stingers, error))
            {
                return false;
            }
            for (const json& entry : *stingers)
            {
                music_stinger stinger;
                if (!entry.is_object() || !read_string(entry, "name", stinger.name, error) ||
                    !read_string(entry, "clip", stinger.clip, error) || !read_boundary(entry, stinger.at, error) ||
                    !read_float(entry, "gain", 0.0, 16.0, stinger.gain, error))
                {
                    return fail(error, "a stinger: " + error);
                }
                if (stinger.name.empty() || stinger.clip.empty() || out.find_stinger(stinger.name) != nullptr ||
                    stinger.at == music_boundary::end)
                {
                    return fail(error,
                                "a stinger has no name or clip, the name of another, or lands on no beat or bar");
                }
                out.stingers.push_back(std::move(stinger));
            }
            return true;
        }
    } // namespace

    bool is_music_path(std::string_view path) noexcept
    {
        if (path.size() < music_extension.size())
        {
            return false;
        }
        const std::string_view ending = path.substr(path.size() - music_extension.size());
        return std::equal(
            ending.begin(),
            ending.end(),
            music_extension.begin(),
            [](char a, char b)
            { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
    }

    std::string_view music_boundary_name(music_boundary boundary) noexcept
    {
        for (const named_boundary& entry : k_boundaries)
        {
            if (entry.boundary == boundary)
            {
                return entry.name;
            }
        }
        return "bar";
    }

    const music_state* music::find_state(std::string_view name) const noexcept
    {
        const auto found =
            std::find_if(states.begin(), states.end(), [name](const music_state& state) { return state.name == name; });
        return found != states.end() ? &*found : nullptr;
    }

    const music_stinger* music::find_stinger(std::string_view name) const noexcept
    {
        const auto found = std::find_if(
            stingers.begin(), stingers.end(), [name](const music_stinger& stinger) { return stinger.name == name; });
        return found != stingers.end() ? &*found : nullptr;
    }

    const music_transition* music::find_transition(std::string_view from, std::string_view to) const noexcept
    {
        const music_transition* any = nullptr;
        for (const music_transition& transition : transitions)
        {
            if (transition.to != to)
            {
                continue;
            }
            if (transition.from == from)
            {
                return &transition;
            }
            if (transition.from.empty() && any == nullptr)
            {
                any = &transition;
            }
        }
        return any;
    }

    std::vector<std::string> music::clips() const
    {
        std::vector<std::string> named;
        const auto add = [&named](const std::string& clip)
        {
            if (std::find(named.begin(), named.end(), clip) == named.end())
            {
                named.push_back(clip);
            }
        };
        for (const music_segment& segment : segments)
        {
            for (const music_stem& stem : segment.stems)
            {
                add(stem.clip);
            }
        }
        for (const music_stinger& stinger : stingers)
        {
            add(stinger.clip);
        }
        return named;
    }

    std::optional<music> parse_music(std::string_view text, std::string_view label, std::string& error)
    {
        const json document = json::parse(text, nullptr, false);
        const std::string name{label};
        if (document.is_discarded() || !document.is_object())
        {
            error = name + " is not a JSON object";
            return std::nullopt;
        }
        if (document.value("format", std::string{}) != "alphaengine.music")
        {
            error = name + " is not music (its format is not \"alphaengine.music\")";
            return std::nullopt;
        }
        if (!document.contains("version") || !document["version"].is_number_integer() ||
            document["version"].get<int>() != 1)
        {
            error = name + " is of a music version this build does not read (it reads 1)";
            return std::nullopt;
        }
        music result;
        double beats_per_bar = 4.0;
        std::string message;
        if (!read_number(document, "tempo", 20.0, 400.0, result.tempo, message) ||
            !read_number(document, "beats_per_bar", 1.0, 32.0, beats_per_bar, message) ||
            !read_segments(document, result, message) || !read_states(document, result, message) ||
            !read_transitions(document, result, message) || !read_stingers(document, result, message))
        {
            error = name + ": " + message;
            return std::nullopt;
        }
        result.beats_per_bar = static_cast<std::uint32_t>(beats_per_bar);
        return result;
    }

    float music_stem_gain(const music_stem& stem, float value) noexcept
    {
        if (stem.parameter.empty())
        {
            return 1.0f;
        }
        if (!(value >= stem.range_min && value <= stem.range_max))
        {
            return 0.0f;
        }
        float gain = 1.0f;
        if (stem.fade_in > 0.0f)
        {
            gain = std::min(gain, (value - stem.range_min) / stem.fade_in);
        }
        if (stem.fade_out > 0.0f)
        {
            gain = std::min(gain, (stem.range_max - value) / stem.fade_out);
        }
        return std::clamp(gain, 0.0f, 1.0f);
    }

    double music_beat_frames(double tempo, std::uint32_t sample_rate) noexcept
    {
        return tempo > 0.0 ? 60.0 * static_cast<double>(sample_rate) / tempo : 0.0;
    }

    std::uint64_t next_music_boundary(std::uint64_t origin,
                                      double beat_frames,
                                      std::uint32_t beats_per_bar,
                                      std::uint64_t earliest,
                                      music_boundary boundary) noexcept
    {
        if (boundary == music_boundary::now || boundary == music_boundary::end || beat_frames <= 0.0 ||
            earliest <= origin)
        {
            return std::max(earliest, origin);
        }
        const double step = boundary == music_boundary::bar ? beat_frames * beats_per_bar : beat_frames;
        const double since = static_cast<double>(earliest - origin);
        // The grid point at or after earliest, rounded to a whole frame as every grid point is.
        auto index = static_cast<std::uint64_t>(std::ceil(since / step));
        std::uint64_t frame = origin + static_cast<std::uint64_t>(std::llround(static_cast<double>(index) * step));
        if (frame < earliest)
        {
            ++index;
            frame = origin + static_cast<std::uint64_t>(std::llround(static_cast<double>(index) * step));
        }
        return frame;
    }
} // namespace assets
