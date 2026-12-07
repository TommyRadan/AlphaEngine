// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/model_animation.hpp>

#include <algorithm>
#include <utility>

#include <nlohmann/json.hpp>

namespace assets
{
    std::optional<model_animation_settings> read_model_animation_settings(const nlohmann::json& settings,
                                                                          std::string& error)
    {
        model_animation_settings read;
        if (!settings.is_object() || !settings.contains("animation"))
        {
            return read;
        }
        const nlohmann::json& animation = settings["animation"];
        if (!animation.is_object())
        {
            error = "\"animation\" is not an object";
            return std::nullopt;
        }
        if (animation.contains("events"))
        {
            const nlohmann::json& events = animation["events"];
            if (!events.is_object())
            {
                error = "\"animation.events\" is not an object of animations' events";
                return std::nullopt;
            }
            for (const auto& [clip, list] : events.items())
            {
                if (!list.is_array())
                {
                    error = "the events of the animation '" + clip + "' are not an array";
                    return std::nullopt;
                }
                std::vector<gltf_animation_event>& out = read.events[clip];
                for (const nlohmann::json& entry : list)
                {
                    const auto name = entry.is_object() ? entry.find("name") : entry.end();
                    const auto time = entry.is_object() ? entry.find("time") : entry.end();
                    const auto data = entry.is_object() ? entry.find("data") : entry.end();
                    if (name == entry.end() || !name->is_string() || name->get_ref<const std::string&>().empty())
                    {
                        error = "an event of the animation '" + clip + "' has no \"name\"";
                        return std::nullopt;
                    }
                    if (time == entry.end() || !time->is_number() || !(time->get<double>() >= 0.0))
                    {
                        error = "the event '" + name->get<std::string>() + "' of the animation '" + clip +
                                "' has no \"time\" of 0 seconds or more";
                        return std::nullopt;
                    }
                    if (data != entry.end() && !data->is_string())
                    {
                        error = "the \"data\" of the event '" + name->get<std::string>() + "' of the animation '" +
                                clip + "' is not a string";
                        return std::nullopt;
                    }
                    out.push_back(gltf_animation_event{time->get<float>(),
                                                       name->get<std::string>(),
                                                       data != entry.end() ? data->get<std::string>() : std::string{}});
                }
            }
        }
        if (animation.contains("compression"))
        {
            const nlohmann::json& compression = animation["compression"];
            if (compression.is_boolean() && !compression.get<bool>())
            {
                read.compression.enabled = false;
                return read;
            }
            if (!compression.is_object())
            {
                error = "\"animation.compression\" is neither false nor an object";
                return std::nullopt;
            }
            for (const auto& [key, target] : {std::pair{"max_error", &read.compression.max_error},
                                              std::pair{"shell_distance", &read.compression.shell_distance}})
            {
                const auto value = compression.find(key);
                if (value == compression.end())
                {
                    continue;
                }
                if (!value->is_number() || !(value->get<double>() > 0.0))
                {
                    error = std::string{"\"animation.compression."} + key + "\" is not a number more than 0";
                    return std::nullopt;
                }
                *target = value->get<float>();
            }
        }
        return read;
    }

    std::vector<std::string> apply_animation_events(gltf_document& document, const model_animation_settings& settings)
    {
        std::vector<std::string> unmatched;
        for (const auto& [clip, events] : settings.events)
        {
            const auto animation = std::find_if(document.animations.begin(),
                                                document.animations.end(),
                                                [&clip](const gltf_animation& a) { return a.name == clip; });
            if (animation == document.animations.end())
            {
                unmatched.push_back(clip);
                continue;
            }
            animation->events = events;
            std::stable_sort(animation->events.begin(),
                             animation->events.end(),
                             [](const gltf_animation_event& a, const gltf_animation_event& b)
                             { return a.time < b.time; });
        }
        return unmatched;
    }
} // namespace assets
