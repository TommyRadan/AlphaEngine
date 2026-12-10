// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/ui_animation.hpp>

#include <algorithm>
#include <cmath>
#include <exception>
#include <utility>

#include <nlohmann/json.hpp>

#include <rendering_engine/ui/stylesheet.hpp>

namespace rendering_engine::ui
{
    namespace
    {
        using json = nlohmann::json;
        using ordered_json = nlohmann::ordered_json;

        constexpr std::string_view file_format = "alphaengine.uianim";
        constexpr int file_version = 1;

        // A malformed file, with the place and the reason.
        struct read_error
        {
            std::string message;
        };

        [[noreturn]] void fail(const std::string& where, const std::string& why)
        {
            throw read_error{where + ": " + why};
        }

        bool is_color(std::string_view property)
        {
            return property == "color" || property == "background-color" || property == "background-tint" ||
                   property == "border-color";
        }

        float read_number(const json& value, const std::string& where)
        {
            if (!value.is_number())
            {
                fail(where, "expected a number");
            }
            const float number = value.get<float>();
            if (!std::isfinite(number))
            {
                fail(where, "expected a finite number");
            }
            return number;
        }

        std::string read_string(const json& value, const std::string& where)
        {
            if (!value.is_string())
            {
                fail(where, "expected a string");
            }
            return value.get<std::string>();
        }

        void check_keys(const json& object, std::initializer_list<std::string_view> allowed, const std::string& where)
        {
            for (const auto& [key, unused] : object.items())
            {
                if (std::find(allowed.begin(), allowed.end(), key) == allowed.end())
                {
                    fail(where, "unknown key '" + key + "'");
                }
            }
        }

        style_values read_value(const json& value, std::string_view property, const std::string& where)
        {
            style_values out{};
            if (is_color(property) && value.is_string())
            {
                const std::optional<assets::color> color = parse_style_color(value.get<std::string>());
                if (!color)
                {
                    fail(where, "expected a colour");
                }
                return style_values{static_cast<float>(color->r),
                                    static_cast<float>(color->g),
                                    static_cast<float>(color->b),
                                    static_cast<float>(color->a)};
            }
            if (value.is_number())
            {
                const float number = read_number(value, where);
                if (property == "scale")
                {
                    return style_values{number, number, 0.0f, 0.0f};
                }
                if (property == "padding")
                {
                    return style_values{number, number, number, number};
                }
                out[0] = number;
                return out;
            }
            if (!value.is_array() || value.empty() || value.size() > out.size())
            {
                fail(where, "expected a number, or an array of one to four numbers");
            }
            for (std::size_t index = 0; index < value.size(); ++index)
            {
                out[index] = read_number(value[index], where + "[" + std::to_string(index) + "]");
            }
            return out;
        }

        ui_animation read_animation(const json& value, const std::string& where)
        {
            if (!value.is_object())
            {
                fail(where, "expected an animation object");
            }
            check_keys(value, {"name", "duration", "loop", "tracks", "events"}, where);
            ui_animation animation;
            if (!value.contains("name"))
            {
                fail(where, "an animation names itself");
            }
            animation.name = read_string(value["name"], where + ".name");
            const std::string at = where + " '" + animation.name + "'";
            if (animation.name.empty())
            {
                fail(where + ".name", "a name is not empty");
            }
            if (value.contains("loop"))
            {
                if (!value["loop"].is_boolean())
                {
                    fail(at + ".loop", "expected true or false");
                }
                animation.loop = value["loop"].get<bool>();
            }
            if (value.contains("tracks"))
            {
                if (!value["tracks"].is_array())
                {
                    fail(at + ".tracks", "expected an array");
                }
                for (std::size_t index = 0; index < value["tracks"].size(); ++index)
                {
                    const std::string where_track = at + ".tracks[" + std::to_string(index) + "]";
                    const json& entry = value["tracks"][index];
                    if (!entry.is_object())
                    {
                        fail(where_track, "expected a track object");
                    }
                    check_keys(entry, {"widget", "property", "keys"}, where_track);
                    ui_animation_track track;
                    track.widget =
                        entry.contains("widget") ? read_string(entry["widget"], where_track + ".widget") : "";
                    track.property =
                        entry.contains("property") ? read_string(entry["property"], where_track + ".property") : "";
                    if (track.widget.empty())
                    {
                        fail(where_track + ".widget", "a track names its widget");
                    }
                    const auto properties = transitioned_properties();
                    if (std::find(properties.begin(), properties.end(), track.property) == properties.end())
                    {
                        fail(where_track + ".property", "'" + track.property + "' is not a property an animation keys");
                    }
                    if (!entry.contains("keys") || !entry["keys"].is_array() || entry["keys"].empty())
                    {
                        fail(where_track + ".keys", "a track has keys");
                    }
                    for (std::size_t key_index = 0; key_index < entry["keys"].size(); ++key_index)
                    {
                        const std::string where_key = where_track + ".keys[" + std::to_string(key_index) + "]";
                        const json& key_value = entry["keys"][key_index];
                        if (!key_value.is_object())
                        {
                            fail(where_key, "expected a key object");
                        }
                        check_keys(key_value, {"time", "value", "easing"}, where_key);
                        ui_animation_key key;
                        key.time = read_number(key_value.value("time", json(0.0)), where_key + ".time");
                        if (key.time < 0.0f)
                        {
                            fail(where_key + ".time", "a time is not negative");
                        }
                        if (!key_value.contains("value"))
                        {
                            fail(where_key, "a key has a value");
                        }
                        key.value = read_value(key_value["value"], track.property, where_key + ".value");
                        if (key_value.contains("easing"))
                        {
                            const std::string name = read_string(key_value["easing"], where_key + ".easing");
                            const std::optional<core::math::easing> curve = core::math::easing_from_name(name);
                            if (!curve)
                            {
                                fail(where_key + ".easing", "'" + name + "' is not a curve");
                            }
                            key.curve = *curve;
                        }
                        if (!track.keys.empty() && key.time < track.keys.back().time)
                        {
                            fail(where_key + ".time", "keys go in time order");
                        }
                        track.keys.push_back(key);
                    }
                    animation.tracks.push_back(std::move(track));
                }
            }
            if (value.contains("events"))
            {
                if (!value["events"].is_array())
                {
                    fail(at + ".events", "expected an array");
                }
                for (std::size_t index = 0; index < value["events"].size(); ++index)
                {
                    const std::string where_event = at + ".events[" + std::to_string(index) + "]";
                    const json& entry = value["events"][index];
                    if (!entry.is_object())
                    {
                        fail(where_event, "expected an event object");
                    }
                    check_keys(entry, {"time", "name"}, where_event);
                    ui_animation_event event;
                    event.time = read_number(entry.value("time", json(0.0)), where_event + ".time");
                    event.name = entry.contains("name") ? read_string(entry["name"], where_event + ".name") : "";
                    if (event.name.empty())
                    {
                        fail(where_event + ".name", "an event names itself");
                    }
                    animation.events.push_back(std::move(event));
                }
                std::stable_sort(animation.events.begin(),
                                 animation.events.end(),
                                 [](const ui_animation_event& a, const ui_animation_event& b)
                                 { return a.time < b.time; });
            }
            // The duration covers every key and event; without one it ends at the last.
            float last = 0.0f;
            for (const ui_animation_track& track : animation.tracks)
            {
                last = std::max(last, track.keys.back().time);
            }
            for (const ui_animation_event& event : animation.events)
            {
                last = std::max(last, event.time);
            }
            animation.duration = value.contains("duration") ? read_number(value["duration"], at + ".duration") : last;
            if (animation.duration < last)
            {
                fail(at + ".duration", "the duration covers every key and event");
            }
            return animation;
        }

        std::vector<ui_animation> read_list(const json& value, const std::string& where)
        {
            if (!value.is_array())
            {
                fail(where, "expected an array of animations");
            }
            std::vector<ui_animation> animations;
            for (std::size_t index = 0; index < value.size(); ++index)
            {
                ui_animation animation = read_animation(value[index], where + "[" + std::to_string(index) + "]");
                for (const ui_animation& earlier : animations)
                {
                    if (earlier.name == animation.name)
                    {
                        fail(where + "[" + std::to_string(index) + "]",
                             "another animation is named '" + animation.name + "'");
                    }
                }
                animations.push_back(std::move(animation));
            }
            return animations;
        }

        ordered_json write_value(const style_values& value, std::string_view property)
        {
            if (property == "scale" && value[0] == value[1])
            {
                return value[0];
            }
            std::size_t used = 1;
            if (is_color(property) || property == "padding")
            {
                used = 4;
            }
            else if (property == "translate" || property == "scale")
            {
                used = 2;
            }
            if (used == 1)
            {
                return value[0];
            }
            ordered_json out = ordered_json::array();
            for (std::size_t index = 0; index < used; ++index)
            {
                out.push_back(value[index]);
            }
            return out;
        }

        ordered_json write_list(const std::vector<ui_animation>& animations)
        {
            ordered_json out = ordered_json::array();
            for (const ui_animation& animation : animations)
            {
                ordered_json entry = ordered_json::object();
                entry["name"] = animation.name;
                entry["duration"] = animation.duration;
                if (animation.loop)
                {
                    entry["loop"] = true;
                }
                ordered_json tracks = ordered_json::array();
                for (const ui_animation_track& track : animation.tracks)
                {
                    ordered_json written = ordered_json::object();
                    written["widget"] = track.widget;
                    written["property"] = track.property;
                    ordered_json keys = ordered_json::array();
                    for (const ui_animation_key& key : track.keys)
                    {
                        ordered_json key_entry = ordered_json::object();
                        key_entry["time"] = key.time;
                        key_entry["value"] = write_value(key.value, track.property);
                        if (key.curve != core::math::easing::linear)
                        {
                            key_entry["easing"] = std::string{core::math::easing_name(key.curve)};
                        }
                        keys.push_back(std::move(key_entry));
                    }
                    written["keys"] = std::move(keys);
                    tracks.push_back(std::move(written));
                }
                entry["tracks"] = std::move(tracks);
                if (!animation.events.empty())
                {
                    ordered_json events = ordered_json::array();
                    for (const ui_animation_event& event : animation.events)
                    {
                        events.push_back(ordered_json{{"time", event.time}, {"name", event.name}});
                    }
                    entry["events"] = std::move(events);
                }
                out.push_back(std::move(entry));
            }
            return out;
        }
    } // namespace

    std::optional<std::vector<ui_animation>>
    parse_ui_animation_list(std::string_view text, std::string_view where, std::string& error)
    {
        try
        {
            return read_list(json::parse(text), std::string{where});
        }
        catch (const read_error& failure)
        {
            error = failure.message;
        }
        catch (const std::exception& failure)
        {
            error = std::string{where} + ": " + failure.what();
        }
        return std::nullopt;
    }

    std::optional<std::vector<ui_animation>> parse_ui_animations(std::string_view text, std::string& error)
    {
        try
        {
            const json root = json::parse(text);
            if (!root.is_object())
            {
                fail("animations", "expected an object");
            }
            check_keys(root, {"format", "version", "animations"}, "animations");
            if (root.value("format", std::string{}) != file_format)
            {
                fail("animations.format", "expected \"" + std::string{file_format} + "\"");
            }
            if (!root.contains("version") || !root["version"].is_number_integer() ||
                root["version"].get<int>() != file_version)
            {
                fail("animations.version", "expected " + std::to_string(file_version));
            }
            return read_list(root.value("animations", json::array()), "animations");
        }
        catch (const read_error& failure)
        {
            error = failure.message;
        }
        catch (const std::exception& failure)
        {
            error = std::string{"animations: "} + failure.what();
        }
        return std::nullopt;
    }

    std::string serialize_ui_animation_list(const std::vector<ui_animation>& animations)
    {
        return write_list(animations).dump(4);
    }

    std::string serialize_ui_animations(const std::vector<ui_animation>& animations)
    {
        ordered_json root = ordered_json::object();
        root["format"] = file_format;
        root["version"] = file_version;
        root["animations"] = write_list(animations);
        return root.dump(4) + "\n";
    }

    std::optional<style_values> sample_track(const ui_animation_track& track, float time)
    {
        if (track.keys.empty())
        {
            return std::nullopt;
        }
        if (time <= track.keys.front().time)
        {
            return track.keys.front().value;
        }
        for (std::size_t index = 1; index < track.keys.size(); ++index)
        {
            const ui_animation_key& next = track.keys[index];
            if (time < next.time)
            {
                const ui_animation_key& previous = track.keys[index - 1];
                const float span = next.time - previous.time;
                const float progress = span > 0.0f ? core::math::ease(next.curve, (time - previous.time) / span) : 1.0f;
                style_values out{};
                for (std::size_t channel = 0; channel < out.size(); ++channel)
                {
                    out[channel] = previous.value[channel] + (next.value[channel] - previous.value[channel]) * progress;
                }
                return out;
            }
        }
        return track.keys.back().value;
    }

    ui_animation_playhead::ui_animation_playhead(const ui_animation& animation, const ui_play_options& options)
        : m_animation{&animation}, m_speed{std::fabs(options.speed)}, m_loop{options.loop.value_or(animation.loop)},
          m_playing{true}
    {
        // A negative speed or a reverse play runs backwards; both together run forwards.
        if (options.reverse != (options.speed < 0.0f))
        {
            m_speed = -m_speed;
        }
        m_time = m_speed < 0.0f ? animation.duration : 0.0f;
    }

    void ui_animation_playhead::collect(float from, float to, std::vector<std::string>& events) const
    {
        const bool include_from = !m_started;
        if (to >= from)
        {
            for (const ui_animation_event& event : m_animation->events)
            {
                if ((event.time > from || (include_from && event.time == from)) && event.time <= to)
                {
                    events.push_back(event.name);
                }
            }
            return;
        }
        for (auto event = m_animation->events.rbegin(); event != m_animation->events.rend(); ++event)
        {
            if ((event->time < from || (include_from && event->time == from)) && event->time >= to)
            {
                events.push_back(event->name);
            }
        }
    }

    bool ui_animation_playhead::advance(float seconds, std::vector<std::string>& events)
    {
        if (!m_playing || m_animation == nullptr)
        {
            return false;
        }
        const float duration = m_animation->duration;
        const bool forwards = m_speed >= 0.0f;
        const float start = forwards ? 0.0f : duration;
        const float end = forwards ? duration : 0.0f;
        float left = std::fabs(seconds * m_speed);
        // A loop runs every pass the step covers; one of no length plays once and ends.
        for (int pass = 0; pass < 1024; ++pass)
        {
            const float room = std::fabs(end - m_time);
            if (left < room)
            {
                const float to = forwards ? m_time + left : m_time - left;
                collect(m_time, to, events);
                m_started = true;
                m_time = to;
                return false;
            }
            collect(m_time, end, events);
            left -= room;
            if (!m_loop || duration <= 0.0f)
            {
                m_time = end;
                m_playing = false;
                m_started = true;
                return true;
            }
            // Round again: the events at the start fire as the next pass leaves it.
            m_time = start;
            m_started = false;
        }
        return false;
    }

    bool ui_animation_playhead::finish(std::vector<std::string>& events)
    {
        if (!m_playing || m_animation == nullptr)
        {
            return false;
        }
        m_playing = false;
        if (m_loop)
        {
            return false;
        }
        const float end = m_speed >= 0.0f ? m_animation->duration : 0.0f;
        collect(m_time, end, events);
        m_time = end;
        m_started = true;
        return true;
    }
} // namespace rendering_engine::ui
