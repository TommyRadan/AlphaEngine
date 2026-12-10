// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/viseme_track.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <iterator>

#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        // Frames of 10 ms; gaps this many frames long or shorter are filled, runs shorter than this many dropped.
        constexpr float k_frame_seconds = 0.01f;
        constexpr std::size_t k_fill_frames = 8;
        constexpr std::size_t k_shortest_frames = 4;

        // The level below which nothing speaks, and the zero-crossing rate of a fricative's noise.
        constexpr float k_silence_db = -55.0f;
        constexpr float k_fricative_crossings = 0.3f;

        float percentile(std::vector<float> values, float fraction)
        {
            if (values.empty())
            {
                return 0.0f;
            }
            const auto at = static_cast<std::size_t>(fraction * static_cast<float>(values.size() - 1));
            std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(at), values.end());
            return values[at];
        }

        int to_milliseconds(float seconds) noexcept
        {
            return static_cast<int>(std::lround(std::max(seconds, 0.0f) * 1000.0f));
        }
    } // namespace

    bool is_viseme_track_path(std::string_view path) noexcept
    {
        if (path.size() < viseme_track_extension.size())
        {
            return false;
        }
        const std::string_view ending = path.substr(path.size() - viseme_track_extension.size());
        return std::equal(ending.begin(),
                          ending.end(),
                          viseme_track_extension.begin(),
                          [](char a, char b)
                          { return std::tolower(static_cast<unsigned char>(a)) == static_cast<unsigned char>(b); });
    }

    std::string viseme_track_path(std::string_view audio_path)
    {
        const std::size_t slash = audio_path.find_last_of('/');
        const std::size_t name = slash == std::string_view::npos ? 0 : slash + 1;
        const std::size_t dot = audio_path.find_last_of('.');
        const std::string_view stem =
            dot != std::string_view::npos && dot > name ? audio_path.substr(0, dot) : audio_path;
        return std::string{stem}.append(viseme_track_extension);
    }

    std::vector<speech_segment> find_speech_segments(std::span<const float> samples, std::uint32_t sample_rate)
    {
        std::vector<speech_segment> segments;
        const auto frame = static_cast<std::size_t>(std::lround(static_cast<float>(sample_rate) * k_frame_seconds));
        if (frame == 0 || samples.size() < frame)
        {
            return segments;
        }
        const std::size_t frames = samples.size() / frame;
        std::vector<float> levels(frames);
        std::vector<float> crossings(frames);
        for (std::size_t f = 0; f < frames; ++f)
        {
            const std::span<const float> part = samples.subspan(f * frame, frame);
            double energy = 0.0;
            std::size_t crossed = 0;
            for (std::size_t i = 0; i < part.size(); ++i)
            {
                energy += static_cast<double>(part[i]) * static_cast<double>(part[i]);
                if (i > 0 && (part[i] >= 0.0f) != (part[i - 1] >= 0.0f))
                {
                    ++crossed;
                }
            }
            levels[f] = static_cast<float>(10.0 * std::log10(energy / static_cast<double>(part.size()) + 1e-12));
            crossings[f] = static_cast<float>(crossed) / static_cast<float>(part.size());
        }
        const float quiet = percentile(levels, 0.1f);
        const float loud = percentile(levels, 0.95f);
        const float range = loud - quiet;
        // A clip with no quiet to speak of speaks wherever it is above silence.
        const float threshold = range < 6.0f ? k_silence_db : std::max(quiet + 0.3f * range, k_silence_db);
        const float fricative = range < 6.0f ? k_silence_db : std::max(quiet + 0.15f * range, k_silence_db);
        std::vector<bool> speaks(frames);
        for (std::size_t f = 0; f < frames; ++f)
        {
            speaks[f] = levels[f] > threshold || (levels[f] > fricative && crossings[f] > k_fricative_crossings);
        }
        // Fill short gaps between speech.
        for (std::size_t f = 0; f < frames;)
        {
            if (speaks[f])
            {
                ++f;
                continue;
            }
            std::size_t end = f;
            while (end < frames && !speaks[end])
            {
                ++end;
            }
            if (f > 0 && end < frames && end - f <= k_fill_frames)
            {
                std::fill(speaks.begin() + static_cast<std::ptrdiff_t>(f),
                          speaks.begin() + static_cast<std::ptrdiff_t>(end),
                          true);
            }
            f = end;
        }
        const float duration = static_cast<float>(samples.size()) / static_cast<float>(sample_rate);
        for (std::size_t f = 0; f < frames;)
        {
            if (!speaks[f])
            {
                ++f;
                continue;
            }
            std::size_t end = f;
            while (end < frames && speaks[end])
            {
                ++end;
            }
            if (end - f >= k_shortest_frames)
            {
                segments.push_back(speech_segment{static_cast<float>(f) * k_frame_seconds,
                                                  std::min(static_cast<float>(end) * k_frame_seconds, duration)});
            }
            f = end;
        }
        return segments;
    }

    viseme_track
    align_visemes(std::span<const speech_segment> segments, std::span<const std::vector<phoneme>> words, float duration)
    {
        viseme_track track;
        track.duration = std::max(duration, 0.0f);
        track.keys.push_back(viseme_key{0.0f, viseme::sil});
        const auto key = [&track](float time, viseme value)
        {
            if (track.keys.back().value == value)
            {
                return;
            }
            if (track.keys.back().time >= time)
            {
                track.keys.back().value = value;
                if (track.keys.size() > 1 && track.keys[track.keys.size() - 2].value == value)
                {
                    track.keys.pop_back();
                }
                return;
            }
            track.keys.push_back(viseme_key{time, value});
        };

        std::vector<float> weights;
        float total_weight = 0.0f;
        for (const std::vector<phoneme>& word : words)
        {
            float weight = 0.0f;
            for (const phoneme p : word)
            {
                weight += phoneme_weight(p);
            }
            weights.push_back(weight);
            total_weight += weight;
        }
        float total_speech = 0.0f;
        for (const speech_segment& segment : segments)
        {
            total_speech += std::max(segment.end - segment.start, 0.0f);
        }
        if (total_weight <= 0.0f || total_speech <= 0.0f)
        {
            return track;
        }

        // Each word goes to the segment its middle falls in.
        std::vector<std::vector<std::size_t>> words_of(segments.size());
        float before = 0.0f;
        for (std::size_t w = 0; w < words.size(); ++w)
        {
            if (weights[w] <= 0.0f)
            {
                continue;
            }
            const float middle = (before + weights[w] * 0.5f) / total_weight * total_speech;
            before += weights[w];
            float reached = 0.0f;
            std::size_t into = segments.size() - 1;
            for (std::size_t s = 0; s < segments.size(); ++s)
            {
                reached += std::max(segments[s].end - segments[s].start, 0.0f);
                if (middle < reached)
                {
                    into = s;
                    break;
                }
            }
            words_of[into].push_back(w);
        }

        for (std::size_t s = 0; s < segments.size(); ++s)
        {
            if (words_of[s].empty())
            {
                continue;
            }
            float weight = 0.0f;
            for (const std::size_t w : words_of[s])
            {
                weight += weights[w];
            }
            const float length = std::max(segments[s].end - segments[s].start, 0.0f);
            float at = segments[s].start;
            for (const std::size_t w : words_of[s])
            {
                for (const phoneme p : words[w])
                {
                    key(at, phoneme_viseme(p));
                    at += phoneme_weight(p) / weight * length;
                }
            }
            key(segments[s].end, viseme::sil);
        }
        return track;
    }

    viseme_track make_viseme_track(std::span<const float> samples,
                                   std::uint32_t channels,
                                   std::uint32_t sample_rate,
                                   std::string_view transcript)
    {
        const std::size_t stride = std::max<std::uint32_t>(channels, 1);
        std::vector<float> mono(samples.size() / stride);
        for (std::size_t f = 0; f < mono.size(); ++f)
        {
            float sum = 0.0f;
            for (std::size_t c = 0; c < stride; ++c)
            {
                sum += samples[f * stride + c];
            }
            mono[f] = sum / static_cast<float>(stride);
        }
        std::vector<std::vector<phoneme>> words;
        for (const std::string& word : transcript_words(transcript))
        {
            words.push_back(word_phonemes(word));
        }
        const float duration =
            sample_rate > 0 ? static_cast<float>(mono.size()) / static_cast<float>(sample_rate) : 0.0f;
        return align_visemes(find_speech_segments(mono, sample_rate), words, duration);
    }

    viseme_weights estimate_visemes(std::span<const float> samples,
                                    std::uint32_t channels,
                                    std::uint32_t sample_rate,
                                    float time) noexcept
    {
        viseme_weights weights{};
        const std::size_t stride = std::max<std::uint32_t>(channels, 1);
        const std::size_t frames = samples.size() / stride;
        if (sample_rate == 0 || frames == 0 || !std::isfinite(time))
        {
            return weights;
        }
        const auto half = static_cast<std::ptrdiff_t>(0.015f * static_cast<float>(sample_rate));
        const auto centre = static_cast<std::ptrdiff_t>(std::lround(time * static_cast<float>(sample_rate)));
        const std::ptrdiff_t first = std::max<std::ptrdiff_t>(centre - half, 0);
        const std::ptrdiff_t last = std::min<std::ptrdiff_t>(centre + half, static_cast<std::ptrdiff_t>(frames));
        if (last - first < 2)
        {
            return weights;
        }
        // The level and the brightness: the energy of the first difference
        // against the signal's, which a tone's low pitch keeps near 0 and a
        // fricative's noise lifts towards 2.
        double energy = 0.0;
        double change = 0.0;
        float previous = 0.0f;
        for (std::ptrdiff_t f = first; f < last; ++f)
        {
            float value = 0.0f;
            for (std::size_t c = 0; c < stride; ++c)
            {
                value += samples[static_cast<std::size_t>(f) * stride + c];
            }
            value /= static_cast<float>(stride);
            energy += static_cast<double>(value) * value;
            if (f > first)
            {
                change += static_cast<double>(value - previous) * (value - previous);
            }
            previous = value;
        }
        const double count = static_cast<double>(last - first);
        const auto level = static_cast<float>(10.0 * std::log10(energy / count + 1e-12));
        const float open = std::clamp((level + 45.0f) / 30.0f, 0.0f, 1.0f);
        if (open <= 0.0f)
        {
            return weights;
        }
        const auto bright = static_cast<float>(energy > 0.0 ? change / energy : 0.0);
        if (bright > 0.5f)
        {
            weights[static_cast<std::size_t>(viseme::ss)] = std::min(open * 2.0f, 1.0f);
            return weights;
        }
        const float front = std::clamp(bright / 0.05f, 0.0f, 1.0f);
        weights[static_cast<std::size_t>(viseme::aa)] = open * (1.0f - front);
        weights[static_cast<std::size_t>(viseme::e)] = open * front * 0.6f;
        weights[static_cast<std::size_t>(viseme::ih)] = open * front * 0.4f;
        return weights;
    }

    viseme viseme_at(const viseme_track& track, float time) noexcept
    {
        const auto after = std::upper_bound(
            track.keys.begin(), track.keys.end(), time, [](float t, const viseme_key& k) { return t < k.time; });
        return after == track.keys.begin() ? viseme::sil : std::prev(after)->value;
    }

    std::string write_viseme_track(const viseme_track& track)
    {
        nlohmann::ordered_json document;
        document["format"] = "alphaengine.visemes";
        document["version"] = 1;
        document["duration_ms"] = to_milliseconds(track.duration);
        nlohmann::ordered_json keys = nlohmann::ordered_json::array();
        for (const viseme_key& k : track.keys)
        {
            keys.push_back(nlohmann::ordered_json::array({to_milliseconds(k.time), std::string{viseme_name(k.value)}}));
        }
        document["keys"] = std::move(keys);
        return document.dump() + "\n";
    }

    std::optional<viseme_track> parse_viseme_track(std::string_view text, std::string_view label, std::string& error)
    {
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        const std::string name{label};
        if (document.is_discarded() || !document.is_object())
        {
            error = name + " is not a JSON object";
            return std::nullopt;
        }
        if (document.value("format", std::string{}) != "alphaengine.visemes")
        {
            error = name + " is not a viseme track (its format is not \"alphaengine.visemes\")";
            return std::nullopt;
        }
        if (!document.contains("version") || !document["version"].is_number_integer() ||
            document["version"].get<int>() != 1)
        {
            error = name + " is of a viseme track version this build does not read (it reads 1)";
            return std::nullopt;
        }
        const auto duration = document.find("duration_ms");
        if (duration == document.end() || !duration->is_number_integer() || duration->get<long long>() < 0)
        {
            error = name + ": \"duration_ms\" is not a whole number of 0 or more";
            return std::nullopt;
        }
        viseme_track track;
        track.duration = static_cast<float>(duration->get<long long>()) / 1000.0f;
        const auto keys = document.find("keys");
        if (keys == document.end() || !keys->is_array() || keys->empty())
        {
            error = name + ": \"keys\" is not an array of keys";
            return std::nullopt;
        }
        long long last = -1;
        for (const nlohmann::json& entry : *keys)
        {
            if (!entry.is_array() || entry.size() != 2 || !entry[0].is_number_integer() || !entry[1].is_string())
            {
                error = name + ": a key is not a millisecond and a viseme's name";
                return std::nullopt;
            }
            const long long at = entry[0].get<long long>();
            if ((last < 0 && at != 0) || at < last)
            {
                error = name + ": the keys are not in order of time from 0";
                return std::nullopt;
            }
            last = at;
            const std::optional<viseme> value = find_viseme(entry[1].get_ref<const std::string&>());
            if (!value.has_value())
            {
                error = std::string{name}.append(": '").append(entry[1].get<std::string>()).append("' is no viseme");
                return std::nullopt;
            }
            track.keys.push_back(viseme_key{static_cast<float>(at) / 1000.0f, *value});
        }
        return track;
    }
} // namespace assets
