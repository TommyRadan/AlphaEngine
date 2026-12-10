// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/model_animation.hpp>

#include <algorithm>
#include <tuple>
#include <utility>

#include <core/math/constants.hpp>

#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        // A face joint's object of the meta's face: its node, its axes and its angle in degrees, @p angle by
        // default.
        bool
        read_face_joint(const nlohmann::json& entry, const char* key, float angle, face_joint& out, std::string& error)
        {
            const std::string where = std::string{"\"animation.face."} + key + "\"";
            if (!entry.is_object())
            {
                error = where + " is not an object";
                return false;
            }
            const auto joint = entry.find("joint");
            if (joint == entry.end() || !joint->is_string() || joint->get_ref<const std::string&>().empty())
            {
                error = where + " has no \"joint\" naming a node";
                return false;
            }
            out.joint = joint->get<std::string>();
            for (const auto& [name, axis] :
                 {std::pair{"pitch_axis", &out.pitch_axis}, std::pair{"yaw_axis", &out.yaw_axis}})
            {
                const auto value = entry.find(name);
                if (value == entry.end())
                {
                    continue;
                }
                if (!value->is_array() || value->size() != 3 ||
                    !std::all_of(value->begin(), value->end(), [](const nlohmann::json& v) { return v.is_number(); }))
                {
                    error = where + "'s \"" + name + "\" is not an array of three numbers";
                    return false;
                }
                const core::math::vec3 read{
                    (*value)[0].get<float>(), (*value)[1].get<float>(), (*value)[2].get<float>()};
                if (!(core::math::length(read) > 0.0f))
                {
                    error = where + "'s \"" + name + "\" has no length";
                    return false;
                }
                *axis = core::math::normalize(read);
            }
            const auto degrees = entry.find("angle");
            if (degrees != entry.end() && !degrees->is_number())
            {
                error = where + "'s \"angle\" is not a number";
                return false;
            }
            out.angle = (degrees != entry.end() ? degrees->get<float>() : angle) * core::math::pi / 180.0f;
            return true;
        }

        // The meta's face object into @p face.
        bool read_face(const nlohmann::json& entry, face_map& face, std::string& error)
        {
            if (!entry.is_object())
            {
                error = "\"animation.face\" is not an object";
                return false;
            }
            face.present = true;
            if (entry.contains("shapes"))
            {
                const nlohmann::json& shapes = entry["shapes"];
                if (!shapes.is_object())
                {
                    error = "\"animation.face.shapes\" is not an object of shapes' morph targets";
                    return false;
                }
                for (const auto& [shape_name, target] : shapes.items())
                {
                    const std::optional<face_shape> shape = find_face_shape(shape_name);
                    if (!shape.has_value())
                    {
                        error =
                            "\"animation.face.shapes\" names '" + shape_name + "', which is no shape of the face rig";
                        return false;
                    }
                    if (!target.is_string() || target.get_ref<const std::string&>().empty())
                    {
                        error = "the face shape '" + shape_name + "' is not mapped to a morph target's name";
                        return false;
                    }
                    face.targets[static_cast<std::size_t>(*shape)] = target.get<std::string>();
                }
            }
            for (const auto& [key, joint, angle] : {std::tuple{"jaw", &face.jaw, 25.0f},
                                                    std::tuple{"left_eye", &face.left_eye, 30.0f},
                                                    std::tuple{"right_eye", &face.right_eye, 30.0f}})
            {
                if (entry.contains(key) && !read_face_joint(entry[key], key, angle, *joint, error))
                {
                    return false;
                }
            }
            return true;
        }
    } // namespace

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
        if (animation.contains("humanoid"))
        {
            const nlohmann::json& humanoid = animation["humanoid"];
            if (!humanoid.is_object())
            {
                error = "\"animation.humanoid\" is not an object of humanoid bones' nodes";
                return std::nullopt;
            }
            for (const auto& [bone_name, node] : humanoid.items())
            {
                const std::optional<humanoid_bone> bone = find_humanoid_bone(bone_name);
                if (!bone.has_value())
                {
                    error = "\"animation.humanoid\" names '" + bone_name + "', which is no bone of the humanoid rig";
                    return std::nullopt;
                }
                if (!node.is_string() || node.get_ref<const std::string&>().empty())
                {
                    error = "the humanoid bone '" + bone_name + "' is not mapped to a node's name";
                    return std::nullopt;
                }
                const std::string& node_name = node.get_ref<const std::string&>();
                for (const auto& [other, other_node] : read.humanoid)
                {
                    if (other_node == node_name)
                    {
                        error = "the humanoid bones '";
                        error += humanoid_bone_name(other);
                        error += "' and '";
                        error += bone_name;
                        error += "' are both mapped to the node '";
                        error += node_name;
                        error += "'";
                        return std::nullopt;
                    }
                }
                read.humanoid.emplace_back(*bone, node_name);
            }
            std::stable_sort(read.humanoid.begin(),
                             read.humanoid.end(),
                             [](const auto& a, const auto& b) { return a.first < b.first; });
        }
        if (animation.contains("face") && !read_face(animation["face"], read.face, error))
        {
            return std::nullopt;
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

    std::vector<std::string> apply_humanoid_rig(gltf_document& document, const model_animation_settings& settings)
    {
        std::vector<std::string> unmatched;
        if (settings.humanoid.empty())
        {
            return unmatched;
        }
        humanoid_map rig;
        for (const auto& [bone, name] : settings.humanoid)
        {
            const auto node = std::find_if(
                document.nodes.begin(), document.nodes.end(), [&name](const gltf_node& n) { return n.name == name; });
            if (node == document.nodes.end())
            {
                unmatched.push_back(name);
                continue;
            }
            rig[bone] = static_cast<std::size_t>(node - document.nodes.begin());
        }
        document.humanoid = rig;
        return unmatched;
    }

    std::vector<std::string> apply_face_rig(gltf_document& document, const model_animation_settings& settings)
    {
        std::vector<std::string> unmatched;
        if (!settings.face.present)
        {
            return unmatched;
        }
        document.face = settings.face;
        for (face_joint* joint : {&document.face.jaw, &document.face.left_eye, &document.face.right_eye})
        {
            if (joint->joint.empty())
            {
                continue;
            }
            const bool found = std::any_of(document.nodes.begin(),
                                           document.nodes.end(),
                                           [joint](const gltf_node& n) { return n.name == joint->joint; });
            if (!found)
            {
                unmatched.push_back(joint->joint);
                *joint = face_joint{};
            }
        }
        return unmatched;
    }
} // namespace assets
