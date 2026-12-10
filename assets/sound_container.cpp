// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/sound_container.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::json;

        struct named_type
        {
            std::string_view name;
            sound_node_type type;
        };

        constexpr std::array<named_type, 5> k_types = {{
            {"clip", sound_node_type::clip},
            {"random", sound_node_type::random},
            {"sequence", sound_node_type::sequence},
            {"switch", sound_node_type::switched},
            {"blend", sound_node_type::blend},
        }};

        // The largest gain and pitch a node takes, and the longest delay,
        // gap, fade and start offset in seconds.
        constexpr float k_max_gain = 16.0f;
        constexpr float k_max_pitch = 16.0f;
        constexpr float k_max_seconds = 3600.0f;
        constexpr std::uint32_t k_max_avoid_repeat = 64;

        // The fields a node of any type may hold.
        constexpr std::array<std::string_view, 21> k_fields = {
            "type",         "name",     "clip",        "loop",   "gain",   "pitch",   "start_offset",
            "delay",        "priority", "concurrency", "weight", "case",   "range",   "fade",
            "avoid_repeat", "shuffle",  "mode",        "gap",    "switch", "default", "parameter",
        };

        // Reads @p entry's number @p key into @p out, from @p min to @p max.
        bool read_float(const json& entry, const char* key, float min, float max, float& out, std::string& error)
        {
            const auto found = entry.find(key);
            if (found == entry.end())
            {
                return true;
            }
            if (!found->is_number() || !std::isfinite(found->get<double>()) || found->get<double>() < min ||
                found->get<double>() > max)
            {
                error = std::string{"'"} + key + "' is " + found->dump() + ", not a number from " +
                        std::to_string(min) + " to " + std::to_string(max);
                return false;
            }
            out = found->get<float>();
            return true;
        }

        // Reads @p entry's range @p key, a number or [min, max], into @p out, each from @p min to @p max.
        bool read_range(const json& entry,
                        const char* key,
                        float min,
                        float max,
                        sound_range& out,
                        std::string& error,
                        bool ordered = true)
        {
            const auto found = entry.find(key);
            if (found == entry.end())
            {
                return true;
            }
            const auto in_bounds = [min, max](const json& value)
            {
                return value.is_number() && std::isfinite(value.get<double>()) && value.get<double>() >= min &&
                       value.get<double>() <= max;
            };
            if (in_bounds(*found))
            {
                out = {found->get<float>(), found->get<float>()};
                return true;
            }
            if (found->is_array() && found->size() == 2 && in_bounds((*found)[0]) && in_bounds((*found)[1]) &&
                (!ordered || (*found)[0].get<double>() <= (*found)[1].get<double>()))
            {
                out = {(*found)[0].get<float>(), (*found)[1].get<float>()};
                return true;
            }
            error = std::string{"'"} + key + "' is " + found->dump() + ", not a number or a pair of numbers" +
                    (ordered ? " [min, max]" : "") + " from " + std::to_string(min) + " to " + std::to_string(max);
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
                error = std::string{"'"} + key + "' is " + found->dump() + ", not a string";
                return false;
            }
            out = found->get<std::string>();
            return true;
        }

        bool read_bool(const json& entry, const char* key, bool& out, std::string& error)
        {
            const auto found = entry.find(key);
            if (found == entry.end())
            {
                return true;
            }
            if (!found->is_boolean())
            {
                error = std::string{"'"} + key + "' is " + found->dump() + ", not true or false";
                return false;
            }
            out = found->get<bool>();
            return true;
        }

        bool read_count(const json& entry, const char* key, std::uint32_t max, std::uint32_t& out, std::string& error)
        {
            const auto found = entry.find(key);
            if (found == entry.end())
            {
                return true;
            }
            if (!found->is_number_unsigned() || found->get<std::uint64_t>() > max)
            {
                error = std::string{"'"} + key + "' is " + found->dump() + ", not a whole number from 0 to " +
                        std::to_string(max);
                return false;
            }
            out = static_cast<std::uint32_t>(found->get<std::uint64_t>());
            return true;
        }

        // Reads the node @p entry at @p where (a path in the tree, for errors) into @p node.
        bool read_node(const json& entry, const std::string& where, sound_node& node, std::string& error)
        {
            const auto fail = [&error, &where](const std::string& message)
            {
                error = where + ": " + message;
                return false;
            };
            if (!entry.is_object())
            {
                return fail("a node is an object");
            }
            for (const auto& [key, value] : entry.items())
            {
                if (key != "editor" && key != "children" &&
                    std::find(k_fields.begin(), k_fields.end(), key) == k_fields.end())
                {
                    return fail("'" + key + "' is no field of a node");
                }
            }
            const auto type = entry.find("type");
            const auto named = type != entry.end() && type->is_string()
                                   ? std::find_if(k_types.begin(),
                                                  k_types.end(),
                                                  [&type](const named_type& candidate)
                                                  { return candidate.name == type->get<std::string>(); })
                                   : k_types.end();
            if (named == k_types.end())
            {
                return fail("'type' is " + (type != entry.end() ? type->dump() : std::string{"missing"}) +
                            ", not one of clip|random|sequence|switch|blend");
            }
            node.type = named->type;

            std::string message;
            std::uint32_t priority = 0;
            const bool has_priority = entry.contains("priority");
            std::string mode = "step";
            if (!read_string(entry, "name", node.name, message) || !read_string(entry, "clip", node.clip, message) ||
                !read_bool(entry, "loop", node.loop, message) ||
                !read_range(entry, "gain", 0.0f, k_max_gain, node.gain, message) ||
                !read_range(entry, "pitch", 0.01f, k_max_pitch, node.pitch, message) ||
                !read_range(entry, "start_offset", 0.0f, k_max_seconds, node.start_offset, message) ||
                !read_float(entry, "delay", 0.0f, k_max_seconds, node.delay, message) ||
                !read_count(entry, "priority", 255, priority, message) ||
                !read_string(entry, "concurrency", node.concurrency, message) ||
                !read_float(entry, "weight", 0.0f, 1.0e6f, node.weight, message) ||
                !read_string(entry, "case", node.case_value, message) ||
                !read_range(entry, "range", -1.0e6f, 1.0e6f, node.range, message) ||
                !read_range(entry, "fade", 0.0f, 1.0e6f, node.fade, message, false) ||
                !read_count(entry, "avoid_repeat", k_max_avoid_repeat, node.avoid_repeat, message) ||
                !read_bool(entry, "shuffle", node.shuffle, message) || !read_string(entry, "mode", mode, message) ||
                !read_float(entry, "gap", 0.0f, k_max_seconds, node.gap, message) ||
                !read_string(entry, "switch", node.switch_name, message) ||
                !read_string(entry, "default", node.default_case, message) ||
                !read_string(entry, "parameter", node.parameter, message))
            {
                return fail(message);
            }
            if (has_priority)
            {
                node.priority = static_cast<std::uint8_t>(priority);
            }
            if (mode == "step" || mode == "chain")
            {
                node.mode = mode == "step" ? sound_sequence_mode::step : sound_sequence_mode::chain;
            }
            else
            {
                return fail("'mode' is \"" + mode + "\", not step or chain");
            }

            const auto children = entry.find("children");
            if (children != entry.end())
            {
                if (!children->is_array())
                {
                    return fail("'children' is not an array");
                }
                node.children.resize(children->size());
                for (std::size_t i = 0; i < children->size(); ++i)
                {
                    if (!read_node(
                            (*children)[i], where + ".children[" + std::to_string(i) + "]", node.children[i], error))
                    {
                        return false;
                    }
                }
            }

            if (node.type == sound_node_type::clip)
            {
                if (node.clip.empty())
                {
                    return fail("a clip node names no clip");
                }
                if (!node.children.empty())
                {
                    return fail("a clip node has no children");
                }
            }
            else if (node.children.empty())
            {
                return fail("a " + std::string{named->name} + " node has no children");
            }
            if (node.type == sound_node_type::switched && node.switch_name.empty())
            {
                return fail("a switch node names no switch");
            }
            if (node.type == sound_node_type::blend && node.parameter.empty())
            {
                return fail("a blend node names no parameter");
            }
            if (node.type == sound_node_type::random &&
                std::all_of(node.children.begin(),
                            node.children.end(),
                            [](const sound_node& child) { return child.weight <= 0.0f; }))
            {
                return fail("every child of a random node weighs 0");
            }
            return true;
        }

        json range_json(const sound_range& range)
        {
            if (range.min == range.max)
            {
                return range.min;
            }
            return json::array({range.min, range.max});
        }

        json write_node(const sound_node& node)
        {
            const sound_node defaults;
            json entry = json::object();
            entry["type"] = std::string{sound_node_type_name(node.type)};
            if (!node.name.empty())
            {
                entry["name"] = node.name;
            }
            if (!node.case_value.empty())
            {
                entry["case"] = node.case_value;
            }
            if (node.weight != defaults.weight)
            {
                entry["weight"] = node.weight;
            }
            if (node.range != defaults.range)
            {
                entry["range"] = range_json(node.range);
            }
            if (node.fade != defaults.fade)
            {
                entry["fade"] = range_json(node.fade);
            }
            if (!node.clip.empty())
            {
                entry["clip"] = node.clip;
            }
            if (node.loop)
            {
                entry["loop"] = true;
            }
            if (node.gain != defaults.gain)
            {
                entry["gain"] = range_json(node.gain);
            }
            if (node.pitch != defaults.pitch)
            {
                entry["pitch"] = range_json(node.pitch);
            }
            if (node.start_offset != defaults.start_offset)
            {
                entry["start_offset"] = range_json(node.start_offset);
            }
            if (node.delay != defaults.delay)
            {
                entry["delay"] = node.delay;
            }
            if (node.priority.has_value())
            {
                entry["priority"] = *node.priority;
            }
            if (!node.concurrency.empty())
            {
                entry["concurrency"] = node.concurrency;
            }
            if (node.avoid_repeat != 0)
            {
                entry["avoid_repeat"] = node.avoid_repeat;
            }
            if (node.shuffle)
            {
                entry["shuffle"] = true;
            }
            if (node.mode != defaults.mode)
            {
                entry["mode"] = "chain";
            }
            if (node.gap != defaults.gap)
            {
                entry["gap"] = node.gap;
            }
            if (!node.switch_name.empty())
            {
                entry["switch"] = node.switch_name;
            }
            if (!node.default_case.empty())
            {
                entry["default"] = node.default_case;
            }
            if (!node.parameter.empty())
            {
                entry["parameter"] = node.parameter;
            }
            if (!node.children.empty())
            {
                json children = json::array();
                for (const sound_node& child : node.children)
                {
                    children.push_back(write_node(child));
                }
                entry["children"] = std::move(children);
            }
            return entry;
        }

        void collect_clips(const sound_node& node, std::vector<std::string>& clips)
        {
            if (!node.clip.empty() && std::find(clips.begin(), clips.end(), node.clip) == clips.end())
            {
                clips.push_back(node.clip);
            }
            for (const sound_node& child : node.children)
            {
                collect_clips(child, clips);
            }
        }
    } // namespace

    bool is_sound_container_path(std::string_view path) noexcept
    {
        if (path.size() < sound_container_extension.size())
        {
            return false;
        }
        const std::string_view ending = path.substr(path.size() - sound_container_extension.size());
        return std::equal(
            ending.begin(),
            ending.end(),
            sound_container_extension.begin(),
            [](char a, char b)
            { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
    }

    std::string_view sound_node_type_name(sound_node_type type) noexcept
    {
        for (const named_type& entry : k_types)
        {
            if (entry.type == type)
            {
                return entry.name;
            }
        }
        return "clip";
    }

    std::optional<sound_container>
    parse_sound_container(std::string_view text, std::string_view label, std::string& error)
    {
        const json document = json::parse(text, nullptr, false);
        const std::string name{label};
        if (document.is_discarded() || !document.is_object())
        {
            error = name + " is not a JSON object";
            return std::nullopt;
        }
        if (document.value("format", std::string{}) != "alphaengine.sound")
        {
            error = name + " is not a sound container (its format is not \"alphaengine.sound\")";
            return std::nullopt;
        }
        if (!document.contains("version") || !document["version"].is_number_integer() ||
            document["version"].get<int>() != 1)
        {
            error = name + " is of a sound container version this build does not read (it reads 1)";
            return std::nullopt;
        }
        const auto root = document.find("root");
        if (root == document.end())
        {
            error = name + " has no root node";
            return std::nullopt;
        }
        sound_container container;
        std::string message;
        if (!read_node(*root, "root", container.root, message))
        {
            error = name + ": " + message;
            return std::nullopt;
        }
        return container;
    }

    std::string write_sound_container(const sound_container& container)
    {
        json document = json::object();
        document["format"] = "alphaengine.sound";
        document["version"] = 1;
        document["root"] = write_node(container.root);
        return document.dump(4) + "\n";
    }

    float sound_blend_gain(const sound_node& child, float value) noexcept
    {
        const sound_range& range = child.range;
        if (!(value >= range.min && value <= range.max))
        {
            return 0.0f;
        }
        float gain = 1.0f;
        if (child.fade.min > 0.0f)
        {
            gain = std::min(gain, (value - range.min) / child.fade.min);
        }
        if (child.fade.max > 0.0f)
        {
            gain = std::min(gain, (range.max - value) / child.fade.max);
        }
        return std::clamp(gain, 0.0f, 1.0f);
    }

    std::vector<std::string> sound_container_clips(const sound_container& container)
    {
        std::vector<std::string> clips;
        collect_clips(container.root, clips);
        return clips;
    }
} // namespace assets
