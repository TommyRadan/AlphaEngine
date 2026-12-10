// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/sequence.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        std::string concat(std::initializer_list<std::string_view> parts)
        {
            std::string text;
            for (const std::string_view part : parts)
            {
                text += part;
            }
            return text;
        }

        using json = nlohmann::json;
        namespace math = core::math;

        struct kind_name
        {
            sequence_track_kind kind;
            std::string_view name;
        };

        constexpr std::array<kind_name, 7> kind_names{{
            {sequence_track_kind::transform, "transform"},
            {sequence_track_kind::camera, "camera"},
            {sequence_track_kind::active, "active"},
            {sequence_track_kind::animation, "animation"},
            {sequence_track_kind::audio, "audio"},
            {sequence_track_kind::event, "event"},
            {sequence_track_kind::dialogue, "dialogue"},
        }};

        bool finite_number(const json& value)
        {
            return value.is_number() && std::isfinite(value.get<double>());
        }

        std::optional<math::vec3> read_vec3(const json& value)
        {
            if (!value.is_array() || value.size() != 3 || !std::all_of(value.begin(), value.end(), finite_number))
            {
                return std::nullopt;
            }
            return math::vec3{value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
        }

        std::optional<math::quat> read_quat(const json& value)
        {
            if (!value.is_array() || value.size() != 4 || !std::all_of(value.begin(), value.end(), finite_number))
            {
                return std::nullopt;
            }
            const math::quat q{
                value[0].get<float>(), value[1].get<float>(), value[2].get<float>(), value[3].get<float>()};
            if (math::dot(q, q) <= 1.0e-12f)
            {
                return std::nullopt;
            }
            return math::normalize(q);
        }

        // The fields a key of @p kind may carry, besides "time" and "editor".
        bool key_field_allowed(sequence_track_kind kind, const std::string& field)
        {
            switch (kind)
            {
            case sequence_track_kind::transform:
                return field == "position" || field == "rotation" || field == "scale";
            case sequence_track_kind::camera:
                return field == "camera";
            case sequence_track_kind::active:
                return field == "active";
            case sequence_track_kind::animation:
                return field == "clip" || field == "fade" || field == "loop";
            case sequence_track_kind::audio:
                return field == "sound";
            case sequence_track_kind::event:
                return field == "event";
            case sequence_track_kind::dialogue:
                return field == "line";
            }
            return false;
        }

        // Reads one key of a track of @p kind; false, with @p error, when it is not one.
        bool read_key(const json& entry, sequence_track_kind kind, float length, sequence_key& key, std::string& error)
        {
            if (!entry.is_object())
            {
                error = "a key is not an object";
                return false;
            }
            for (const auto& [field, value] : entry.items())
            {
                if (field != "time" && field != "editor" && !key_field_allowed(kind, field))
                {
                    error = "a key has the field '" + field + "', which a " +
                            std::string{sequence_track_kind_name(kind)} + " key does not take";
                    return false;
                }
            }
            const auto time = entry.find("time");
            if (time == entry.end() || !finite_number(*time))
            {
                error = "a key has no time";
                return false;
            }
            key.time = time->get<float>();
            if (key.time < 0.0f || key.time > length)
            {
                error = "a key's time " + std::to_string(key.time) + " is outside the sequence's length";
                return false;
            }
            switch (kind)
            {
            case sequence_track_kind::transform:
            {
                if (const auto found = entry.find("position"); found != entry.end())
                {
                    key.position = read_vec3(*found);
                    if (!key.position.has_value())
                    {
                        error = "a key's position is not three numbers";
                        return false;
                    }
                }
                if (const auto found = entry.find("rotation"); found != entry.end())
                {
                    key.rotation = read_quat(*found);
                    if (!key.rotation.has_value())
                    {
                        error = "a key's rotation is not a quaternion of four numbers, w first";
                        return false;
                    }
                }
                if (const auto found = entry.find("scale"); found != entry.end())
                {
                    key.scale = read_vec3(*found);
                    if (!key.scale.has_value())
                    {
                        error = "a key's scale is not three numbers";
                        return false;
                    }
                }
                if (!key.position && !key.rotation && !key.scale)
                {
                    error = "a transform key sets no position, rotation or scale";
                    return false;
                }
                return true;
            }
            case sequence_track_kind::camera:
            case sequence_track_kind::event:
            case sequence_track_kind::animation:
            case sequence_track_kind::dialogue:
            {
                const char* field = kind == sequence_track_kind::camera     ? "camera"
                                    : kind == sequence_track_kind::event    ? "event"
                                    : kind == sequence_track_kind::dialogue ? "line"
                                                                            : "clip";
                const auto found = entry.find(field);
                if (found == entry.end() || !found->is_string() || found->get<std::string>().empty())
                {
                    error = std::string{"a key has no "} + field;
                    return false;
                }
                key.name = found->get<std::string>();
                if (kind == sequence_track_kind::animation)
                {
                    const json fade = entry.value("fade", json(0.0));
                    const json loop = entry.value("loop", json(true));
                    if (!finite_number(fade) || fade.get<float>() < 0.0f || !loop.is_boolean())
                    {
                        error = "a key's fade is not a number of seconds, or its loop not a boolean";
                        return false;
                    }
                    key.fade = fade.get<float>();
                    key.flag = loop.get<bool>();
                }
                return true;
            }
            case sequence_track_kind::active:
            {
                const auto found = entry.find("active");
                if (found == entry.end() || !found->is_boolean())
                {
                    error = "a key has no active flag";
                    return false;
                }
                key.flag = found->get<bool>();
                return true;
            }
            case sequence_track_kind::audio:
            {
                const auto found = entry.find("sound");
                if (found == entry.end())
                {
                    return true;
                }
                if (!found->is_string() || found->get<std::string>().empty())
                {
                    error = "a key's sound is not a sound container's path or GUID";
                    return false;
                }
                key.name = found->get<std::string>();
                return true;
            }
            }
            return false;
        }

        float eased(float t, bool smooth)
        {
            return smooth ? t * t * (3.0f - 2.0f * t) : t;
        }

        // One channel of a transform track at @p time: between the last key holding it at or before the time and
        // the first after it, else the nearest one's, else nothing.
        template<typename Value, typename Blend>
        std::optional<Value>
        sample_channel(const sequence_track& track, float time, std::optional<Value> sequence_key::*member, Blend blend)
        {
            const sequence_key* before = nullptr;
            const sequence_key* after = nullptr;
            for (const sequence_key& key : track.keys)
            {
                if (!(key.*member).has_value())
                {
                    continue;
                }
                if (key.time <= time)
                {
                    before = &key;
                }
                else if (after == nullptr)
                {
                    after = &key;
                }
            }
            if (before == nullptr && after == nullptr)
            {
                return std::nullopt;
            }
            if (before == nullptr)
            {
                return after->*member;
            }
            if (after == nullptr || after->time <= before->time)
            {
                return before->*member;
            }
            const float t = eased((time - before->time) / (after->time - before->time), track.smooth);
            return blend(*(before->*member), *(after->*member), t);
        }
    } // namespace

    bool is_sequence_path(std::string_view path) noexcept
    {
        if (path.size() < sequence_extension.size())
        {
            return false;
        }
        const std::string_view ending = path.substr(path.size() - sequence_extension.size());
        return std::equal(ending.begin(),
                          ending.end(),
                          sequence_extension.begin(),
                          [](char a, char b) { return (a >= 'A' && a <= 'Z' ? char(a - 'A' + 'a') : a) == b; });
    }

    std::string_view sequence_track_kind_name(sequence_track_kind kind) noexcept
    {
        for (const kind_name& entry : kind_names)
        {
            if (entry.kind == kind)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::optional<sequence_track_kind> parse_sequence_track_kind(std::string_view name) noexcept
    {
        for (const kind_name& entry : kind_names)
        {
            if (entry.name == name)
            {
                return entry.kind;
            }
        }
        return std::nullopt;
    }

    bool sequence_track_holds_state(sequence_track_kind kind) noexcept
    {
        return kind == sequence_track_kind::transform || kind == sequence_track_kind::camera ||
               kind == sequence_track_kind::active;
    }

    std::optional<sequence> parse_sequence(std::string_view text, std::string_view label, std::string& error)
    {
        const auto fail = [&error, label](std::string message) -> std::optional<sequence>
        {
            error = std::string{label} + ": " + std::move(message);
            return std::nullopt;
        };
        const json document = json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            return fail("it is not JSON");
        }
        if (document.value("format", std::string{}) != "alphaengine.sequence")
        {
            return fail("it is not a sequence (its format is not \"alphaengine.sequence\")");
        }
        if (document.value("version", 0) != 1)
        {
            return fail("its version is not 1");
        }
        for (const auto& [field, value] : document.items())
        {
            if (field != "format" && field != "version" && field != "length" && field != "tracks" && field != "editor")
            {
                return fail("it has the unknown field '" + field + "'");
            }
        }
        const auto length = document.find("length");
        if (length == document.end() || !finite_number(*length) || length->get<float>() <= 0.0f)
        {
            return fail("its length is not a positive number of seconds");
        }
        sequence result;
        result.length = length->get<float>();
        const auto tracks = document.find("tracks");
        if (tracks == document.end() || !tracks->is_array())
        {
            return fail("its tracks are not an array");
        }
        for (std::size_t index = 0; index < tracks->size(); ++index)
        {
            const json& entry = (*tracks)[index];
            const std::string where = "track " + std::to_string(index + 1);
            if (!entry.is_object())
            {
                return fail(where + " is not an object");
            }
            for (const auto& [field, value] : entry.items())
            {
                if (field != "type" && field != "target" && field != "interpolation" && field != "keys" &&
                    field != "editor")
                {
                    return fail(concat({where, " has the unknown field '", field, "'"}));
                }
            }
            const std::optional<sequence_track_kind> kind =
                parse_sequence_track_kind(entry.value("type", std::string{}));
            if (!kind.has_value())
            {
                return fail(where + " has the unknown type '" + entry.value("type", std::string{}) + "'");
            }
            sequence_track track;
            track.kind = *kind;
            const bool targeted = *kind != sequence_track_kind::camera && *kind != sequence_track_kind::event &&
                                  *kind != sequence_track_kind::dialogue;
            track.target = entry.value("target", std::string{});
            if (targeted && track.target.empty())
            {
                return fail(where + " has no target node");
            }
            // A dialogue track's target, the node its lines are spoken from, is optional.
            if (!targeted && *kind != sequence_track_kind::dialogue && entry.contains("target"))
            {
                return fail(where + " is a " + std::string{sequence_track_kind_name(*kind)} +
                            " track, which names what it acts on in its keys and takes no target");
            }
            const std::string interpolation = entry.value("interpolation", std::string{"linear"});
            if (interpolation != "linear" && interpolation != "smooth")
            {
                return fail(concat({where, " has the interpolation '", interpolation, "', not linear or smooth"}));
            }
            if (interpolation == "smooth" && *kind != sequence_track_kind::transform)
            {
                return fail(where + " eases its keys, which only a transform track interpolates");
            }
            track.smooth = interpolation == "smooth";
            const auto keys = entry.find("keys");
            if (keys == entry.end() || !keys->is_array())
            {
                return fail(where + " has no keys array");
            }
            for (const json& key_entry : *keys)
            {
                sequence_key key;
                std::string problem;
                if (!read_key(key_entry, *kind, result.length, key, problem))
                {
                    return fail(concat({where, ": ", problem}));
                }
                track.keys.push_back(std::move(key));
            }
            std::stable_sort(track.keys.begin(),
                             track.keys.end(),
                             [](const sequence_key& a, const sequence_key& b) { return a.time < b.time; });
            result.tracks.push_back(std::move(track));
        }
        return result;
    }

    sequence_transform sample_sequence_transform(const sequence_track& track, float time)
    {
        sequence_transform sample;
        const auto vectors = [](const math::vec3& a, const math::vec3& b, float t) { return math::lerp(a, b, t); };
        const auto rotations = [](const math::quat& a, const math::quat& b, float t) { return math::slerp(a, b, t); };
        sample.position = sample_channel(track, time, &sequence_key::position, vectors);
        sample.rotation = sample_channel(track, time, &sequence_key::rotation, rotations);
        sample.scale = sample_channel(track, time, &sequence_key::scale, vectors);
        return sample;
    }

    const sequence_key* sequence_key_at(const sequence_track& track, float time) noexcept
    {
        const sequence_key* found = nullptr;
        for (const sequence_key& key : track.keys)
        {
            if (key.time > time)
            {
                break;
            }
            found = &key;
        }
        return found;
    }

    std::vector<const sequence_key*> sequence_keys_between(const sequence_track& track, float from, float to)
    {
        std::vector<const sequence_key*> keys;
        for (const sequence_key& key : track.keys)
        {
            if (key.time > from && key.time <= to)
            {
                keys.push_back(&key);
            }
        }
        return keys;
    }
} // namespace assets
