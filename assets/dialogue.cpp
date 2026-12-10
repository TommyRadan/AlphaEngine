// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/dialogue.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <string>

#include <nlohmann/json.hpp>

#include <assets/string_table.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::json;

        bool fail(std::string& error, const std::string& message)
        {
            error = message;
            return false;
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

        // A line's audio pattern: absent keeps @p out, null or "" makes the line silent.
        bool read_audio(const json& entry, std::string& out, std::string& error)
        {
            const auto found = entry.find("audio");
            if (found == entry.end())
            {
                return true;
            }
            if (found->is_null())
            {
                out.clear();
                return true;
            }
            return read_string(entry, "audio", out, error);
        }

        bool read_line(const json& entry, const std::string& audio, dialogue_line& line, std::string& error)
        {
            if (!entry.is_object())
            {
                return fail(error, "a line is not an object");
            }
            line.audio = audio;
            if (!read_string(entry, "id", line.id, error) || !read_string(entry, "speaker", line.speaker, error) ||
                !read_string(entry, "text_key", line.text_key, error) ||
                !read_string(entry, "channel", line.channel, error) || !read_audio(entry, line.audio, error))
            {
                return false;
            }
            if (line.id.empty())
            {
                return fail(error, "a line has no id");
            }
            if (line.text_key.empty())
            {
                return fail(error, "the line '" + line.id + "' has no text_key");
            }
            if (line.channel.empty())
            {
                return fail(error, "the line '" + line.id + "' names an empty channel");
            }
            if (const auto found = entry.find("priority"); found != entry.end())
            {
                if (!found->is_number_integer() || found->get<long long>() < 0 || found->get<long long>() > 255)
                {
                    return fail(error,
                                "the line '" + line.id + "' has the priority " + found->dump() +
                                    ", not a whole number from 0 to 255");
                }
                line.priority = static_cast<std::uint8_t>(found->get<int>());
            }
            if (const auto found = entry.find("droppable"); found != entry.end())
            {
                if (!found->is_boolean())
                {
                    return fail(error, "the line '" + line.id + "' has droppable " + found->dump() + ", not a boolean");
                }
                line.droppable = found->get<bool>();
            }
            if (const auto found = entry.find("duration"); found != entry.end())
            {
                if (!found->is_number() || !std::isfinite(found->get<double>()) || found->get<double>() <= 0.0)
                {
                    return fail(error,
                                "the line '" + line.id + "' has the duration " + found->dump() +
                                    ", not a number of seconds above 0");
                }
                line.duration = found->get<float>();
            }
            return true;
        }

        void replace_all(std::string& text, std::string_view from, std::string_view to)
        {
            for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
            {
                text.replace(at, from.size(), to);
            }
        }
    } // namespace

    bool is_dialogue_path(std::string_view path) noexcept
    {
        if (path.size() < dialogue_extension.size())
        {
            return false;
        }
        const std::string_view ending = path.substr(path.size() - dialogue_extension.size());
        return std::equal(
            ending.begin(),
            ending.end(),
            dialogue_extension.begin(),
            [](char a, char b)
            { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
    }

    const dialogue_line* dialogue::find(std::string_view id) const noexcept
    {
        const auto found =
            std::find_if(lines.begin(), lines.end(), [id](const dialogue_line& line) { return line.id == id; });
        return found != lines.end() ? &*found : nullptr;
    }

    std::optional<dialogue> parse_dialogue(std::string_view text, std::string_view label, std::string& error)
    {
        const json document = json::parse(text, nullptr, false);
        const std::string name{label};
        if (document.is_discarded() || !document.is_object())
        {
            error = name + " is not a JSON object";
            return std::nullopt;
        }
        if (document.value("format", std::string{}) != "alphaengine.dialogue")
        {
            error = name + " is not dialogue (its format is not \"alphaengine.dialogue\")";
            return std::nullopt;
        }
        if (!document.contains("version") || !document["version"].is_number_integer() ||
            document["version"].get<int>() != 1)
        {
            error = name + " is of a dialogue version this build does not read (it reads 1)";
            return std::nullopt;
        }
        std::string message;
        std::string audio;
        if (!read_audio(document, audio, message))
        {
            error = name + ": " + message;
            return std::nullopt;
        }
        const auto lines = document.find("lines");
        if (lines != document.end() && !lines->is_array())
        {
            error = name + ": 'lines' is not an array";
            return std::nullopt;
        }
        dialogue result;
        std::set<std::string, std::less<>> ids;
        if (lines != document.end())
        {
            for (const json& entry : *lines)
            {
                dialogue_line line;
                if (!read_line(entry, audio, line, message))
                {
                    error = name;
                    error.append(": ").append(message);
                    return std::nullopt;
                }
                if (!ids.insert(line.id).second)
                {
                    error = name;
                    error.append(": two lines have the id '").append(line.id).append("'");
                    return std::nullopt;
                }
                result.lines.push_back(std::move(line));
            }
        }
        return result;
    }

    std::string dialogue_audio_path(std::string_view pattern, std::string_view id, std::string_view locale)
    {
        std::string path{pattern};
        replace_all(path, "{locale}", locale);
        replace_all(path, "{id}", id);
        return path;
    }

    std::vector<std::string> dialogue_audio_candidates(std::string_view pattern,
                                                       std::string_view id,
                                                       std::string_view locale,
                                                       std::string_view default_locale)
    {
        std::vector<std::string> candidates;
        if (pattern.empty())
        {
            return candidates;
        }
        const auto add_chain = [&](std::string_view first)
        {
            for (std::string current = normalize_locale(first); !current.empty(); current = parent_locale(current))
            {
                std::string path = dialogue_audio_path(pattern, id, current);
                if (std::find(candidates.begin(), candidates.end(), path) == candidates.end())
                {
                    candidates.push_back(std::move(path));
                }
            }
        };
        add_chain(locale);
        add_chain(default_locale);
        if (candidates.empty())
        {
            // A pattern without {locale}, or no locale at all: the pattern names the one file.
            candidates.push_back(dialogue_audio_path(pattern, id, ""));
        }
        return candidates;
    }

    double dialogue_text_seconds(std::string_view text) noexcept
    {
        std::size_t codepoints = 0;
        for (const char c : text)
        {
            // Every byte but a UTF-8 continuation byte starts a codepoint.
            if ((static_cast<unsigned char>(c) & 0xC0U) != 0x80U)
            {
                ++codepoints;
            }
        }
        return std::max(1.5, 0.5 + static_cast<double>(codepoints) / 15.0);
    }
} // namespace assets
