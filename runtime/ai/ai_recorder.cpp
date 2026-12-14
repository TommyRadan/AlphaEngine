// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ai"

#include <runtime/ai/ai_recorder.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <utility>

#include <nlohmann/json.hpp>

#include <alpha/config.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <runtime/ai/env_query.hpp>
#include <runtime/ai/smart_objects.hpp>
#include <runtime/ai/state_tree.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/state_tree_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#if ALPHA_WITH_PHYSICS
#include <runtime/components/nav_agent_component.hpp>
#include <runtime/components/perception_component.hpp>
#include <runtime/navigation/navigation_world.hpp>
#endif

namespace runtime::ai
{
    namespace
    {
        constexpr std::array<std::string_view, record_category_count> k_category_names = {
            "tree", "state_tree", "perception", "navigation", "queries", "smart_objects", "log", "shapes"};

        constexpr std::array<std::string_view, 4> k_shape_names = {"line", "sphere", "point", "text"};

        // The most query candidates recorded as points.
        constexpr std::size_t max_query_points = 16;

        std::string vector_text(const core::math::dvec3& value)
        {
            char text[96]{};
            std::snprintf(text, sizeof(text), "(%.2f, %.2f, %.2f)", value.x, value.y, value.z);
            return text;
        }

        // ---- JSON ----

        nlohmann::json json_of(const core::math::dvec3& value)
        {
            return nlohmann::json::array({value.x, value.y, value.z});
        }

        bool read_dvec3(const nlohmann::json& json, core::math::dvec3& out)
        {
            if (!json.is_array() || json.size() != 3 || !json[0].is_number() || !json[1].is_number() ||
                !json[2].is_number())
            {
                return false;
            }
            out = core::math::dvec3{json[0].get<double>(), json[1].get<double>(), json[2].get<double>()};
            return true;
        }

        nlohmann::json json_of(const recorded_value& value)
        {
            return std::visit(
                [](const auto& held) -> nlohmann::json
                {
                    using held_type = std::decay_t<decltype(held)>;
                    if constexpr (std::is_same_v<held_type, std::monostate>)
                    {
                        return nullptr;
                    }
                    else if constexpr (std::is_same_v<held_type, core::math::vec3>)
                    {
                        return nlohmann::json::array({held.x, held.y, held.z});
                    }
                    else if constexpr (std::is_same_v<held_type, recorded_node>)
                    {
                        return nlohmann::json{{"node", held.name}};
                    }
                    else
                    {
                        return held;
                    }
                },
                value);
        }

        bool read_value(const nlohmann::json& json, recorded_value& out)
        {
            if (json.is_null())
            {
                out = std::monostate{};
            }
            else if (json.is_boolean())
            {
                out = json.get<bool>();
            }
            else if (json.is_number())
            {
                out = json.get<double>();
            }
            else if (json.is_string())
            {
                out = json.get<std::string>();
            }
            else if (json.is_array() && json.size() == 3 && json[0].is_number() && json[1].is_number() &&
                     json[2].is_number())
            {
                out = core::math::vec3{json[0].get<float>(), json[1].get<float>(), json[2].get<float>()};
            }
            else if (json.is_object() && json.contains("node") && json["node"].is_string())
            {
                out = recorded_node{json["node"].get<std::string>()};
            }
            else
            {
                return false;
            }
            return true;
        }

        nlohmann::json json_of(const std::vector<core::math::dvec3>& points)
        {
            nlohmann::json list = nlohmann::json::array();
            for (const core::math::dvec3& point : points)
            {
                list.push_back(json_of(point));
            }
            return list;
        }

        bool read_points(const nlohmann::json& json, std::vector<core::math::dvec3>& out)
        {
            if (!json.is_array())
            {
                return false;
            }
            out.clear();
            for (const nlohmann::json& point : json)
            {
                core::math::dvec3 read;
                if (!read_dvec3(point, read))
                {
                    return false;
                }
                out.push_back(read);
            }
            return true;
        }

        std::optional<status> status_from_name(std::string_view name)
        {
            for (const status each : {status::idle, status::running, status::success, status::failure})
            {
                if (status_name(each) == name)
                {
                    return each;
                }
            }
            return std::nullopt;
        }

        nlohmann::json json_of(const agent_snapshot& snapshot)
        {
            nlohmann::json json = nlohmann::json::object();
            json["tree_path"] = snapshot.tree_path;
            nlohmann::json statuses = nlohmann::json::array();
            for (const status each : snapshot.tree_statuses)
            {
                statuses.push_back(status_name(each));
            }
            json["tree_statuses"] = std::move(statuses);
            nlohmann::json board = nlohmann::json::object();
            for (const auto& [key, value] : snapshot.blackboard)
            {
                board[key] = json_of(value);
            }
            json["blackboard"] = std::move(board);
            json["states"] = snapshot.states;
            json["target"] = snapshot.target;
            json["destination"] = snapshot.destination.has_value() ? json_of(*snapshot.destination) : nullptr;
            json["path"] = json_of(snapshot.path);
            return json;
        }

        bool read_statuses(const nlohmann::json& json, std::vector<status>& out)
        {
            if (!json.is_array())
            {
                return false;
            }
            for (const nlohmann::json& each : json)
            {
                const std::optional<status> read =
                    each.is_string() ? status_from_name(each.get<std::string>()) : std::nullopt;
                if (!read.has_value())
                {
                    return false;
                }
                out.push_back(*read);
            }
            return true;
        }

        bool read_snapshot(const nlohmann::json& json, agent_snapshot& out)
        {
            if (!json.is_object())
            {
                return false;
            }
            try
            {
                out.tree_path = json.at("tree_path").get<std::vector<std::uint32_t>>();
                out.states = json.at("states").get<std::vector<std::string>>();
                out.target = json.at("target").get<std::string>();
            }
            catch (const nlohmann::json::exception&)
            {
                return false;
            }
            if (!read_statuses(json.value("tree_statuses", nlohmann::json::array()), out.tree_statuses))
            {
                return false;
            }
            const nlohmann::json board = json.value("blackboard", nlohmann::json::object());
            if (!board.is_object())
            {
                return false;
            }
            for (const auto& [key, value] : board.items())
            {
                recorded_value read;
                if (!read_value(value, read))
                {
                    return false;
                }
                out.blackboard.emplace(key, std::move(read));
            }
            const nlohmann::json destination = json.value("destination", nlohmann::json{});
            if (!destination.is_null())
            {
                core::math::dvec3 read;
                if (!read_dvec3(destination, read))
                {
                    return false;
                }
                out.destination = read;
            }
            return read_points(json.value("path", nlohmann::json::array()), out.path);
        }

        nlohmann::json json_of(const recorded_shape& shape)
        {
            nlohmann::json json = nlohmann::json::object();
            json["shape"] = k_shape_names[static_cast<std::size_t>(shape.shape)];
            json["from"] = json_of(shape.from);
            if (shape.shape == recorded_shape::kind::line)
            {
                json["to"] = json_of(shape.to);
            }
            if (shape.shape == recorded_shape::kind::sphere)
            {
                json["radius"] = shape.radius;
            }
            json["color"] = nlohmann::json::array({shape.color.x, shape.color.y, shape.color.z, shape.color.w});
            if (!shape.text.empty())
            {
                json["text"] = shape.text;
            }
            return json;
        }

        bool read_shape(const nlohmann::json& json, recorded_shape& out)
        {
            if (!json.is_object() || !json.contains("shape") || !json["shape"].is_string())
            {
                return false;
            }
            const auto kind = std::find(k_shape_names.begin(), k_shape_names.end(), json["shape"].get<std::string>());
            if (kind == k_shape_names.end() || !read_dvec3(json.value("from", nlohmann::json{}), out.from))
            {
                return false;
            }
            out.shape = static_cast<recorded_shape::kind>(kind - k_shape_names.begin());
            if (out.shape == recorded_shape::kind::line && !read_dvec3(json.value("to", nlohmann::json{}), out.to))
            {
                return false;
            }
            out.radius = json.value("radius", 0.0f);
            const nlohmann::json color = json.value("color", nlohmann::json::array({1.0, 1.0, 1.0, 1.0}));
            if (!color.is_array() || color.size() != 4)
            {
                return false;
            }
            out.color = core::math::vec4{
                color[0].get<float>(), color[1].get<float>(), color[2].get<float>(), color[3].get<float>()};
            out.text = json.value("text", std::string{});
            return true;
        }

        nlohmann::json json_of(const agent_delta& delta)
        {
            nlohmann::json json = nlohmann::json::object();
            json["frame"] = delta.frame;
            if (delta.tree_path.has_value())
            {
                json["tree_path"] = *delta.tree_path;
            }
            if (delta.tree_size.has_value())
            {
                json["tree_size"] = *delta.tree_size;
            }
            if (!delta.tree_statuses.empty())
            {
                nlohmann::json statuses = nlohmann::json::array();
                for (const auto& [index, value] : delta.tree_statuses)
                {
                    statuses.push_back(nlohmann::json::array({index, status_name(value)}));
                }
                json["tree_statuses"] = std::move(statuses);
            }
            if (!delta.blackboard.empty())
            {
                nlohmann::json board = nlohmann::json::array();
                for (const auto& [key, value] : delta.blackboard)
                {
                    board.push_back(value.has_value() ? nlohmann::json{{"key", key}, {"value", json_of(*value)}}
                                                      : nlohmann::json{{"key", key}, {"erased", true}});
                }
                json["blackboard"] = std::move(board);
            }
            if (delta.states.has_value())
            {
                json["states"] = *delta.states;
            }
            if (delta.target.has_value())
            {
                json["target"] = *delta.target;
            }
            if (delta.destination.has_value())
            {
                json["destination"] = delta.destination->has_value() ? json_of(**delta.destination) : nullptr;
            }
            if (delta.path.has_value())
            {
                json["path"] = json_of(*delta.path);
            }
            if (!delta.entries.empty())
            {
                nlohmann::json entries = nlohmann::json::array();
                for (const recorded_entry& entry : delta.entries)
                {
                    entries.push_back(nlohmann::json::array({record_category_name(entry.category), entry.text}));
                }
                json["entries"] = std::move(entries);
            }
            if (!delta.shapes.empty())
            {
                nlohmann::json shapes = nlohmann::json::array();
                for (const recorded_shape& shape : delta.shapes)
                {
                    shapes.push_back(json_of(shape));
                }
                json["shapes"] = std::move(shapes);
            }
            return json;
        }

        bool read_delta(const nlohmann::json& json, agent_delta& out)
        {
            if (!json.is_object() || !json.contains("frame") || !json["frame"].is_number_unsigned())
            {
                return false;
            }
            out.frame = json["frame"].get<std::uint64_t>();
            try
            {
                if (json.contains("tree_path"))
                {
                    out.tree_path = json["tree_path"].get<std::vector<std::uint32_t>>();
                }
                if (json.contains("tree_size"))
                {
                    out.tree_size = json["tree_size"].get<std::uint32_t>();
                }
                if (json.contains("states"))
                {
                    out.states = json["states"].get<std::vector<std::string>>();
                }
                if (json.contains("target"))
                {
                    out.target = json["target"].get<std::string>();
                }
                for (const nlohmann::json& each : json.value("tree_statuses", nlohmann::json::array()))
                {
                    const std::optional<status> read = status_from_name(each.at(1).get<std::string>());
                    if (!read.has_value())
                    {
                        return false;
                    }
                    out.tree_statuses.emplace_back(each.at(0).get<std::uint32_t>(), *read);
                }
                for (const nlohmann::json& each : json.value("blackboard", nlohmann::json::array()))
                {
                    std::string key = each.at("key").get<std::string>();
                    if (each.value("erased", false))
                    {
                        out.blackboard.emplace_back(std::move(key), std::nullopt);
                        continue;
                    }
                    recorded_value read;
                    if (!read_value(each.at("value"), read))
                    {
                        return false;
                    }
                    out.blackboard.emplace_back(std::move(key), std::move(read));
                }
                for (const nlohmann::json& each : json.value("entries", nlohmann::json::array()))
                {
                    const std::optional<record_category> category =
                        record_category_from_name(each.at(0).get<std::string>());
                    if (!category.has_value())
                    {
                        return false;
                    }
                    out.entries.push_back(recorded_entry{*category, each.at(1).get<std::string>()});
                }
            }
            catch (const nlohmann::json::exception&)
            {
                return false;
            }
            if (json.contains("destination"))
            {
                if (json["destination"].is_null())
                {
                    out.destination = std::optional<core::math::dvec3>{};
                }
                else
                {
                    core::math::dvec3 read;
                    if (!read_dvec3(json["destination"], read))
                    {
                        return false;
                    }
                    out.destination = std::optional<core::math::dvec3>{read};
                }
            }
            if (json.contains("path"))
            {
                std::vector<core::math::dvec3> read;
                if (!read_points(json["path"], read))
                {
                    return false;
                }
                out.path = std::move(read);
            }
            for (const nlohmann::json& each : json.value("shapes", nlohmann::json::array()))
            {
                recorded_shape read;
                if (!read_shape(each, read))
                {
                    return false;
                }
                out.shapes.push_back(std::move(read));
            }
            return true;
        }
    } // namespace

    std::string_view record_category_name(record_category category) noexcept
    {
        const auto index = static_cast<std::size_t>(category);
        return index < k_category_names.size() ? k_category_names[index] : std::string_view{};
    }

    std::optional<record_category> record_category_from_name(std::string_view name) noexcept
    {
        for (std::size_t index = 0; index < k_category_names.size(); ++index)
        {
            if (k_category_names[index] == name)
            {
                return static_cast<record_category>(index);
            }
        }
        return std::nullopt;
    }

    recorded_value record_value(const blackboard_value& value)
    {
        return std::visit(
            [](const auto& held) -> recorded_value
            {
                using held_type = std::decay_t<decltype(held)>;
                if constexpr (std::is_same_v<held_type, node_handle>)
                {
                    const node* target = held.get();
                    return recorded_node{target != nullptr ? std::string{target->name().view()} : std::string{}};
                }
                else
                {
                    return held;
                }
            },
            value);
    }

    std::string describe(const recorded_value& value)
    {
        if (const recorded_node* held = std::get_if<recorded_node>(&value))
        {
            return held->name.empty() ? "node (gone)" : "node '" + held->name + "'";
        }
        return std::visit(
            [](const auto& held) -> std::string
            {
                using held_type = std::decay_t<decltype(held)>;
                if constexpr (std::is_same_v<held_type, recorded_node>)
                {
                    return {};
                }
                else
                {
                    return ai::describe(blackboard_value{held});
                }
            },
            value);
    }

    bool agent_delta::empty() const noexcept
    {
        return !tree_path.has_value() && tree_statuses.empty() && !tree_size.has_value() && blackboard.empty() &&
               !states.has_value() && !target.has_value() && !destination.has_value() && !path.has_value() &&
               entries.empty() && shapes.empty();
    }

    agent_delta diff(const agent_snapshot& before, const agent_snapshot& after, std::uint64_t frame)
    {
        agent_delta delta;
        delta.frame = frame;
        if (before.tree_path != after.tree_path)
        {
            delta.tree_path = after.tree_path;
        }
        if (before.tree_statuses.size() != after.tree_statuses.size())
        {
            delta.tree_size = static_cast<std::uint32_t>(after.tree_statuses.size());
        }
        for (std::size_t index = 0; index < after.tree_statuses.size(); ++index)
        {
            const status was = index < before.tree_statuses.size() && !delta.tree_size.has_value()
                                   ? before.tree_statuses[index]
                                   : status::idle;
            if (was != after.tree_statuses[index])
            {
                delta.tree_statuses.emplace_back(static_cast<std::uint32_t>(index), after.tree_statuses[index]);
            }
        }
        for (const auto& [key, value] : after.blackboard)
        {
            const auto found = before.blackboard.find(key);
            if (found == before.blackboard.end() || found->second != value)
            {
                delta.blackboard.emplace_back(key, value);
            }
        }
        for (const auto& [key, value] : before.blackboard)
        {
            if (!after.blackboard.contains(key))
            {
                delta.blackboard.emplace_back(key, std::nullopt);
            }
        }
        if (before.states != after.states)
        {
            delta.states = after.states;
        }
        if (before.target != after.target)
        {
            delta.target = after.target;
        }
        if (before.destination != after.destination)
        {
            delta.destination = after.destination;
        }
        if (before.path != after.path)
        {
            delta.path = after.path;
        }
        return delta;
    }

    void apply(agent_snapshot& snapshot, const agent_delta& delta)
    {
        if (delta.tree_path.has_value())
        {
            snapshot.tree_path = *delta.tree_path;
        }
        if (delta.tree_size.has_value())
        {
            snapshot.tree_statuses.assign(*delta.tree_size, status::idle);
        }
        for (const auto& [index, value] : delta.tree_statuses)
        {
            if (index >= snapshot.tree_statuses.size())
            {
                snapshot.tree_statuses.resize(index + 1, status::idle);
            }
            snapshot.tree_statuses[index] = value;
        }
        for (const auto& [key, value] : delta.blackboard)
        {
            if (value.has_value())
            {
                snapshot.blackboard.insert_or_assign(key, *value);
            }
            else
            {
                snapshot.blackboard.erase(key);
            }
        }
        if (delta.states.has_value())
        {
            snapshot.states = *delta.states;
        }
        if (delta.target.has_value())
        {
            snapshot.target = *delta.target;
        }
        if (delta.destination.has_value())
        {
            snapshot.destination = *delta.destination;
        }
        if (delta.path.has_value())
        {
            snapshot.path = *delta.path;
        }
    }

    // ---- ai_recording ----

    const agent_track* ai_recording::find(std::uint32_t id) const noexcept
    {
        const auto found =
            std::find_if(agents.begin(), agents.end(), [id](const agent_track& track) { return track.agent.id == id; });
        return found != agents.end() ? &*found : nullptr;
    }

    const agent_track* ai_recording::find(std::string_view name) const noexcept
    {
        const auto found = std::find_if(
            agents.begin(), agents.end(), [name](const agent_track& track) { return track.agent.name == name; });
        return found != agents.end() ? &*found : nullptr;
    }

    std::optional<agent_frame> ai_recording::frame_of(std::uint32_t id, std::uint64_t frame) const
    {
        const agent_track* track = find(id);
        if (track == nullptr || frames.empty() || frame < frames.front().frame)
        {
            return std::nullopt;
        }
        agent_frame out;
        out.state = track->base;
        for (const agent_delta& delta : track->deltas)
        {
            if (delta.frame > frame)
            {
                break;
            }
            apply(out.state, delta);
            if (delta.frame == frame)
            {
                out.entries = delta.entries;
                out.shapes = delta.shapes;
            }
        }
        return out;
    }

    std::optional<std::uint64_t> ai_recording::frame_at(double seconds) const noexcept
    {
        if (frames.empty())
        {
            return std::nullopt;
        }
        std::uint64_t found = frames.front().frame;
        for (const frame_info& each : frames)
        {
            if (each.seconds > seconds)
            {
                break;
            }
            found = each.frame;
        }
        return found;
    }

    void ai_recording::drop_before(std::uint64_t frame)
    {
        while (!frames.empty() && frames.front().frame < frame)
        {
            frames.pop_front();
        }
        for (agent_track& track : agents)
        {
            while (!track.deltas.empty() && track.deltas.front().frame < frame)
            {
                apply(track.base, track.deltas.front());
                track.deltas.pop_front();
            }
        }
    }

    std::string ai_recording::to_json() const
    {
        nlohmann::json json = nlohmann::json::object();
        json["format"] = ai_recording_format;
        json["version"] = ai_recording_version;
        nlohmann::json frame_list = nlohmann::json::array();
        for (const frame_info& each : frames)
        {
            frame_list.push_back(nlohmann::json::array({each.frame, each.seconds}));
        }
        json["frames"] = std::move(frame_list);
        nlohmann::json agent_list = nlohmann::json::array();
        for (const agent_track& track : agents)
        {
            nlohmann::json agent = nlohmann::json::object();
            agent["id"] = track.agent.id;
            agent["name"] = track.agent.name;
            agent["tree"] = track.agent.tree;
            agent["state_tree"] = track.agent.state_tree;
            agent["base"] = json_of(track.base);
            nlohmann::json deltas = nlohmann::json::array();
            for (const agent_delta& delta : track.deltas)
            {
                deltas.push_back(json_of(delta));
            }
            agent["deltas"] = std::move(deltas);
            agent_list.push_back(std::move(agent));
        }
        json["agents"] = std::move(agent_list);
        return json.dump(1, '\t');
    }

    std::optional<ai_recording> ai_recording::from_json(std::string_view text, std::string* error)
    {
        const auto fail = [error](std::string message) -> std::optional<ai_recording>
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
            return std::nullopt;
        };
        const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
        if (json.is_discarded() || !json.is_object())
        {
            return fail("not a JSON object");
        }
        if (json.value("format", std::string{}) != ai_recording_format)
        {
            return fail("its 'format' is not \"" + std::string{ai_recording_format} + "\"");
        }
        if (!json.contains("version") || !json["version"].is_number_integer() ||
            json["version"].get<int>() != ai_recording_version)
        {
            return fail("its 'version' is not " + std::to_string(ai_recording_version));
        }
        ai_recording out;
        for (const nlohmann::json& each : json.value("frames", nlohmann::json::array()))
        {
            if (!each.is_array() || each.size() != 2 || !each[0].is_number_unsigned() || !each[1].is_number())
            {
                return fail("a frame is not [frame, seconds]");
            }
            out.frames.push_back(frame_info{each[0].get<std::uint64_t>(), each[1].get<double>()});
        }
        for (const nlohmann::json& each : json.value("agents", nlohmann::json::array()))
        {
            agent_track track;
            if (!each.is_object() || !each.contains("id") || !each["id"].is_number_unsigned() ||
                !each.contains("name") || !each["name"].is_string())
            {
                return fail("an agent has no id or name");
            }
            track.agent.id = each["id"].get<std::uint32_t>();
            track.agent.name = each["name"].get<std::string>();
            track.agent.tree = each.value("tree", std::string{});
            track.agent.state_tree = each.value("state_tree", std::string{});
            if (!read_snapshot(each.value("base", nlohmann::json{}), track.base))
            {
                return fail("the agent '" + track.agent.name + "' has no base state it reads");
            }
            for (const nlohmann::json& delta : each.value("deltas", nlohmann::json::array()))
            {
                agent_delta read;
                if (!read_delta(delta, read))
                {
                    return fail("the agent '" + track.agent.name + "' has a change it does not read");
                }
                track.deltas.push_back(std::move(read));
            }
            out.agents.push_back(std::move(track));
        }
        return out;
    }

    // ---- ai_recorder ----

    struct ai_recorder::impl
    {
        // An agent the recorder follows.
        struct agent_state
        {
            node_handle handle;
            std::size_t track{0};
            // Its state as the recording has it on the last frame captured.
            agent_snapshot recorded;
            // What was logged and drawn since the last capture.
            std::vector<recorded_entry> entries;
            std::vector<recorded_shape> shapes;
            // The navigation agent's destination changes its path was last found for.
            std::uint64_t destination_changes{std::numeric_limits<std::uint64_t>::max()};
            std::vector<core::math::dvec3> path;
            // The noise perception remembered at the last capture.
            std::optional<core::math::vec3> heard;
        };

        ai_recording recording;
        std::vector<agent_state> agents;
        record_categories categories{all_record_categories};
        double seconds{default_seconds};
        double clock{0.0};
        std::uint64_t next_frame{1};
        bool paused{false};

        bool records(record_category category) const noexcept
        {
            return (categories & record_bit(category)) != 0;
        }

        agent_state& agent_of(node& target)
        {
            const node_handle handle = target.handle();
            for (agent_state& agent : agents)
            {
                if (agent.handle == handle)
                {
                    return agent;
                }
            }
            agent_state& made = agents.emplace_back();
            made.handle = handle;
            made.track = recording.agents.size();
            agent_track& track = recording.agents.emplace_back();
            track.agent.id = static_cast<std::uint32_t>(recording.agents.size());
            track.agent.name = std::string{target.name().view()};
            return made;
        }

        // Drops the oldest frames while more than @ref seconds of game time are kept, one frame at least.
        void trim()
        {
            while (recording.frames.size() > 1 && clock - recording.frames[1].seconds >= seconds)
            {
                recording.drop_before(recording.frames[1].frame);
            }
        }

        // Finds the navigation agent's path again when its destination changed, and notes what perception
        // perceived anew, for @p agent on @p owner.
        void observe([[maybe_unused]] agent_state& agent,
                     [[maybe_unused]] node& owner,
                     [[maybe_unused]] agent_snapshot& snapshot)
        {
#if ALPHA_WITH_PHYSICS
            if (const nav_agent_component* walker = owner.get_component<nav_agent_component>();
                walker != nullptr && records(record_category::navigation))
            {
                if (!walker->has_destination())
                {
                    agent.path.clear();
                    agent.destination_changes = walker->destination_changes();
                }
                else if (walker->destination_changes() != agent.destination_changes)
                {
                    agent.destination_changes = walker->destination_changes();
                    const engine_services* services = services_of(owner);
                    agent.path = services != nullptr && services->navigation != nullptr
                                     ? services->navigation->find_path(
                                           owner.world_position(), walker->destination(), walker->filter())
                                     : std::vector<core::math::dvec3>{};
                }
                snapshot.path = agent.path;
            }
            if (const perception_component* perception = owner.get_component<perception_component>();
                perception != nullptr && records(record_category::perception))
            {
                const agent_snapshot& before = agent.recorded;
                if (snapshot.target != before.target)
                {
                    agent.entries.push_back(recorded_entry{record_category::perception,
                                                           snapshot.target.empty()
                                                               ? "lost sight of '" + before.target + "'"
                                                               : "sees '" + snapshot.target + "'"});
                }
                const std::optional<core::math::vec3> heard = perception->heard();
                if (heard.has_value() && heard != agent.heard)
                {
                    agent.entries.push_back(recorded_entry{
                        record_category::perception, "heard a noise at " + vector_text(core::math::dvec3{*heard})});
                }
                agent.heard = heard;
            }
#endif
        }
    };

    ai_recorder::ai_recorder() : m_impl{std::make_unique<impl>()} {}

    ai_recorder::~ai_recorder() = default;

    void ai_recorder::set_categories(record_categories categories) noexcept
    {
        m_impl->categories = categories & all_record_categories;
    }

    record_categories ai_recorder::categories() const noexcept
    {
        return m_impl->categories;
    }

    bool ai_recorder::records(record_category category) const noexcept
    {
        return m_impl->records(category);
    }

    void ai_recorder::set_seconds(double seconds) noexcept
    {
        m_impl->seconds = std::isfinite(seconds) ? std::max(seconds, 0.0) : default_seconds;
    }

    double ai_recorder::seconds() const noexcept
    {
        return m_impl->seconds;
    }

    void ai_recorder::set_paused(bool paused) noexcept
    {
        m_impl->paused = paused;
    }

    bool ai_recorder::paused() const noexcept
    {
        return m_impl->paused;
    }

    void ai_recorder::capture(scene_manager& scenes, double delta_seconds)
    {
        std::vector<node*> found;
        const auto add = [&found](node& owner)
        {
            if (owner.is_effective_active() && !owner.is_destroy_pending() &&
                std::find(found.begin(), found.end(), &owner) == found.end())
            {
                found.push_back(&owner);
            }
        };
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scene& each = scenes.scene_at(index);
            if (!scenes.is_enabled(each))
            {
                continue;
            }
            each.each<behavior_tree_component>([&add](node& owner, behavior_tree_component&) { add(owner); });
            each.each<state_tree_component>([&add](node& owner, state_tree_component&) { add(owner); });
#if ALPHA_WITH_PHYSICS
            each.each<perception_component>([&add](node& owner, perception_component&) { add(owner); });
            each.each<nav_agent_component>([&add](node& owner, nav_agent_component&) { add(owner); });
#endif
        }
        capture_agents(found, delta_seconds);
    }

    void ai_recorder::capture_agents(std::span<node* const> agents, double delta_seconds)
    {
        impl& self = *m_impl;
        if (self.paused)
        {
            for (impl::agent_state& agent : self.agents)
            {
                agent.entries.clear();
                agent.shapes.clear();
            }
            return;
        }
        self.clock += std::max(delta_seconds, 0.0);
        const std::uint64_t frame = self.next_frame++;
        self.recording.frames.push_back(ai_recording::frame_info{frame, self.clock});
        for (node* owner : agents)
        {
            if (owner == nullptr)
            {
                continue;
            }
            impl::agent_state& agent = self.agent_of(*owner);
            agent_track& track = self.recording.agents[agent.track];
            if (const behavior_tree_component* tree = owner->get_component<behavior_tree_component>())
            {
                track.agent.tree = tree->reference();
            }
            if (const state_tree_component* tree = owner->get_component<state_tree_component>())
            {
                track.agent.state_tree = tree->reference();
            }
            agent_snapshot snapshot = snapshot_of(*owner);
            self.observe(agent, *owner, snapshot);
            agent_delta delta = diff(agent.recorded, snapshot, frame);
            delta.entries = std::move(agent.entries);
            delta.shapes = std::move(agent.shapes);
            agent.entries.clear();
            agent.shapes.clear();
            agent.recorded = std::move(snapshot);
            if (!delta.empty())
            {
                track.deltas.push_back(std::move(delta));
            }
        }
        // What was logged about an agent not captured on this frame still lands on it.
        for (impl::agent_state& agent : self.agents)
        {
            if (agent.entries.empty() && agent.shapes.empty())
            {
                continue;
            }
            agent_delta delta;
            delta.frame = frame;
            delta.entries = std::move(agent.entries);
            delta.shapes = std::move(agent.shapes);
            agent.entries.clear();
            agent.shapes.clear();
            self.recording.agents[agent.track].deltas.push_back(std::move(delta));
        }
        self.trim();
    }

    agent_snapshot ai_recorder::snapshot_of(node& agent) const
    {
        const impl& self = *m_impl;
        agent_snapshot snapshot;
        const behavior_tree_component* tree = agent.get_component<behavior_tree_component>();
        const tree_instance* instance = tree != nullptr ? tree->instance() : nullptr;
        if (instance != nullptr && self.records(record_category::tree))
        {
            snapshot.tree_path = instance->active_path();
            for (const node_state& state : instance->node_states())
            {
                snapshot.tree_statuses.push_back(state.last);
            }
            for (const auto& [key, value] : instance->board().entries())
            {
                snapshot.blackboard.emplace(key, record_value(value));
            }
        }
        const state_tree_component* states = agent.get_component<state_tree_component>();
        const state_tree_instance* state_instance = states != nullptr ? states->instance() : nullptr;
        if (state_instance != nullptr && self.records(record_category::state_tree))
        {
            for (const std::uint32_t index : state_instance->active_path())
            {
                snapshot.states.push_back(state_instance->tree().states[index].name);
            }
            if (instance == nullptr)
            {
                for (const auto& [key, value] : state_instance->board().entries())
                {
                    snapshot.blackboard.emplace(key, record_value(value));
                }
            }
        }
#if ALPHA_WITH_PHYSICS
        if (const perception_component* perception = agent.get_component<perception_component>();
            perception != nullptr && self.records(record_category::perception))
        {
            if (const node* target = perception->target())
            {
                snapshot.target = std::string{target->name().view()};
            }
        }
        if (const nav_agent_component* walker = agent.get_component<nav_agent_component>();
            walker != nullptr && walker->has_destination() && self.records(record_category::navigation))
        {
            snapshot.destination = walker->destination();
        }
#endif
        return snapshot;
    }

    void ai_recorder::log(node& agent, std::string text, record_category category)
    {
        if (m_impl->records(category) && !m_impl->paused)
        {
            m_impl->agent_of(agent).entries.push_back(recorded_entry{category, std::move(text)});
        }
    }

    void ai_recorder::shape(node& agent, recorded_shape shape)
    {
        if (m_impl->records(record_category::shapes) && !m_impl->paused)
        {
            m_impl->agent_of(agent).shapes.push_back(std::move(shape));
        }
    }

    void ai_recorder::query_finished(node& owner, const query_result& result)
    {
        if (!m_impl->records(record_category::queries) || m_impl->paused)
        {
            return;
        }
        impl::agent_state& agent = m_impl->agent_of(owner);
        std::string text;
        if (result.items.empty())
        {
            text = "query found nothing among " + std::to_string(result.candidates) + " candidates";
        }
        else
        {
            char score[32]{};
            std::snprintf(score, sizeof(score), "%.3f", static_cast<double>(result.items.front().score));
            text = "query answered " + vector_text(result.items.front().position) + ", score " + score + ", of " +
                   std::to_string(result.candidates) + " candidates";
        }
        agent.entries.push_back(recorded_entry{record_category::queries, std::move(text)});
        for (std::size_t index = 0; index < result.items.size() && index < max_query_points; ++index)
        {
            recorded_shape point;
            point.shape = recorded_shape::kind::point;
            point.from = result.items[index].position;
            point.color =
                index == 0 ? core::math::vec4{0.2f, 1.0f, 0.2f, 1.0f} : core::math::vec4{1.0f, 0.8f, 0.2f, 1.0f};
            agent.shapes.push_back(point);
        }
    }

    void ai_recorder::smart_object(const smart_object_event& event)
    {
        if (event.user == nullptr || !m_impl->records(record_category::smart_objects) || m_impl->paused)
        {
            return;
        }
        std::string text =
            std::string{smart_object_event_name(event.kind)} + " the slot '" +
            (event.slot != nullptr ? std::string{event.slot->name().view()} : std::string{"?"}) + "' of '" +
            (event.object != nullptr ? std::string{event.object->name().view()} : std::string{"?"}) + "'";
        if (!event.action.empty())
        {
            text.append(" to ").append(event.action);
        }
        m_impl->agent_of(*event.user)
            .entries.push_back(recorded_entry{record_category::smart_objects, std::move(text)});
    }

    const ai_recording& ai_recorder::recording() const noexcept
    {
        return m_impl->recording;
    }

    std::uint64_t ai_recorder::frame() const noexcept
    {
        return m_impl->next_frame;
    }

    void ai_recorder::clear()
    {
        m_impl->recording = {};
        m_impl->agents.clear();
        m_impl->clock = 0.0;
        m_impl->next_frame = 1;
    }

    bool ai_recorder::save(const std::string& path, std::string* error) const
    {
        const std::string text = m_impl->recording.to_json();
        return core::os::write_file(core::os::utf8_path(path), text.data(), text.size(), error);
    }

    void record_log(node& agent, std::string text)
    {
        const engine_services* services = services_of(agent);
        if (services != nullptr && services->ai_recorder != nullptr)
        {
            services->ai_recorder->log(agent, std::move(text));
        }
    }

    void record_shape(node& agent, recorded_shape shape)
    {
        const engine_services* services = services_of(agent);
        if (services != nullptr && services->ai_recorder != nullptr)
        {
            services->ai_recorder->shape(agent, std::move(shape));
        }
    }

    std::optional<ai_recording> load_ai_recording(const std::string& path, std::string* error)
    {
        std::string text;
        std::string problem;
        if (!core::os::read_text_file(core::os::utf8_path(path), text, &problem))
        {
            if (error != nullptr)
            {
                *error = "cannot read " + path + ": " + problem;
            }
            return std::nullopt;
        }
        std::optional<ai_recording> read = ai_recording::from_json(text, &problem);
        if (!read.has_value() && error != nullptr)
        {
            *error = path + " is not an AI recording: " + problem;
        }
        return read;
    }
} // namespace runtime::ai
