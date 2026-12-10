// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/ragdoll.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/log.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::json;

        template<typename Value>
        struct named
        {
            std::string_view name;
            Value value;
        };

        constexpr std::array<named<ragdoll_shape>, 3> k_shapes = {{
            {"capsule", ragdoll_shape::capsule},
            {"sphere", ragdoll_shape::sphere},
            {"box", ragdoll_shape::box},
        }};

        constexpr std::array<named<ragdoll_constraint>, 2> k_constraints = {{
            {"cone", ragdoll_constraint::cone},
            {"hinge", ragdoll_constraint::hinge},
        }};

        constexpr std::array<named<ragdoll_drive_mode>, 3> k_drive_modes = {{
            {"kinematic", ragdoll_drive_mode::kinematic},
            {"simulated", ragdoll_drive_mode::simulated},
            {"powered", ragdoll_drive_mode::powered},
        }};

        bool fail(std::string* error, std::string message)
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
            return false;
        }

        // The number at @p key, between @p min and @p max, into @p out; true
        // when the key is left out. @p where names the object in the error.
        bool read_number(const json& object,
                         const char* key,
                         double min,
                         double max,
                         float& out,
                         const std::string& where,
                         std::string* error)
        {
            const auto it = object.find(key);
            if (it == object.end())
            {
                return true;
            }
            if (!it->is_number())
            {
                return fail(error, where + "'" + key + "' is not a number");
            }
            const double value = it->get<double>();
            if (!std::isfinite(value) || value < min || value > max)
            {
                return fail(error,
                            where + "'" + key + "' is " + it->dump() + ", outside " + json(min).dump() + " to " +
                                json(max).dump());
            }
            out = static_cast<float>(value);
            return true;
        }

        // A number at @p key that has to be above 0.
        bool
        read_positive(const json& object, const char* key, float& out, const std::string& where, std::string* error)
        {
            const auto it = object.find(key);
            if (it != object.end() && it->is_number() && !(it->get<double>() > 0.0))
            {
                return fail(error, where + "'" + key + "' is " + it->dump() + ", not above 0");
            }
            return read_number(object, key, 0.0, 1.0e6, out, where, error);
        }

        // Three numbers at @p key into @p out; true when the key is left
        // out. With @p positive each has to be above 0, otherwise the three
        // must not all be 0 when @p direction is set.
        bool read_vec3(const json& object,
                       const char* key,
                       std::optional<core::math::vec3>& out,
                       bool positive,
                       bool direction,
                       const std::string& where,
                       std::string* error)
        {
            const auto it = object.find(key);
            if (it == object.end())
            {
                return true;
            }
            const bool numbers =
                it->is_array() && it->size() == 3 &&
                std::all_of(it->begin(),
                            it->end(),
                            [](const json& value) { return value.is_number() && std::isfinite(value.get<double>()); });
            if (!numbers)
            {
                return fail(error, where + "'" + key + "' is not three numbers");
            }
            const core::math::vec3 value{(*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>()};
            if (positive && !(value.x > 0.0f && value.y > 0.0f && value.z > 0.0f))
            {
                return fail(error, where + "'" + key + "' is " + it->dump() + ", not above 0 on every axis");
            }
            if (direction && value.x == 0.0f && value.y == 0.0f && value.z == 0.0f)
            {
                return fail(error, where + "'" + key + "' is no direction");
            }
            out = value;
            return true;
        }

        bool read_vec3(const json& object,
                       const char* key,
                       core::math::vec3& out,
                       bool positive,
                       bool direction,
                       const std::string& where,
                       std::string* error)
        {
            std::optional<core::math::vec3> value;
            if (!read_vec3(object, key, value, positive, direction, where, error))
            {
                return false;
            }
            if (value.has_value())
            {
                out = *value;
            }
            return true;
        }

        // The joint name at @p key into @p out; true when the key is left out.
        bool
        read_name(const json& object, const char* key, std::string& out, const std::string& where, std::string* error)
        {
            const auto it = object.find(key);
            if (it == object.end())
            {
                return true;
            }
            if (!it->is_string() || it->get<std::string>().empty())
            {
                return fail(error, where + "'" + key + "' is not a joint's name");
            }
            out = it->get<std::string>();
            return true;
        }

        template<typename Value, std::size_t Count>
        bool read_enum(const json& object,
                       const char* key,
                       const std::array<named<Value>, Count>& names,
                       Value& out,
                       const std::string& where,
                       std::string* error)
        {
            const auto it = object.find(key);
            if (it == object.end())
            {
                return true;
            }
            if (it->is_string())
            {
                for (const named<Value>& entry : names)
                {
                    if (entry.name == it->get<std::string>())
                    {
                        out = entry.value;
                        return true;
                    }
                }
            }
            std::string choices;
            for (const named<Value>& entry : names)
            {
                choices += (choices.empty() ? "" : "|") + std::string{entry.name};
            }
            return fail(error, where + "'" + key + "' is " + it->dump() + ", not one of " + choices);
        }

        void warn_unknown(const json& object,
                          std::initializer_list<std::string_view> known,
                          std::string_view label,
                          const std::string& where)
        {
            for (const auto& item : object.items())
            {
                if (std::find(known.begin(), known.end(), item.key()) == known.end())
                {
                    LOG_WRN("ragdoll %.*s: %signoring unknown key '%s'",
                            static_cast<int>(label.size()),
                            label.data(),
                            where.c_str(),
                            item.key().c_str());
                }
            }
        }

        bool
        read_part(const json& object, std::size_t index, ragdoll_part& part, std::string_view label, std::string* error)
        {
            std::string where = "part " + std::to_string(index) + ": ";
            if (!object.is_object())
            {
                return fail(error, where + "is not a JSON object");
            }
            if (!object.contains("joint"))
            {
                return fail(error, where + "names no 'joint'");
            }
            if (!read_name(object, "joint", part.joint, where, error))
            {
                return false;
            }
            where = "part '" + part.joint + "': ";
            float length = 0.0f;
            if (!read_name(object, "to", part.to, where, error) ||
                !read_enum(object, "shape", k_shapes, part.shape, where, error) ||
                !read_positive(object, "radius", part.radius, where, error) ||
                !read_vec3(object, "half_extents", part.half_extents, true, false, where, error) ||
                !read_vec3(object, "center", part.center, false, false, where, error) ||
                !read_number(object, "mass", 0.0, 1.0e6, part.mass, where, error) ||
                !read_enum(object, "constraint", k_constraints, part.constraint, where, error) ||
                !read_vec3(object, "axis", part.axis, false, true, where, error) ||
                !read_vec3(object, "normal", part.normal, false, true, where, error) ||
                !read_number(object, "cone_angle_y", 0.0, 180.0, part.cone_angle_y, where, error) ||
                !read_number(object, "cone_angle_z", 0.0, 180.0, part.cone_angle_z, where, error) ||
                !read_number(object, "twist_min", -180.0, 180.0, part.twist_min, where, error) ||
                !read_number(object, "twist_max", -180.0, 180.0, part.twist_max, where, error) ||
                !read_number(object, "limit_min", -180.0, 0.0, part.limit_min, where, error) ||
                !read_number(object, "limit_max", 0.0, 180.0, part.limit_max, where, error))
            {
                return false;
            }
            if (object.contains("length"))
            {
                if (!read_positive(object, "length", length, where, error))
                {
                    return false;
                }
                part.length = length;
            }
            if (part.twist_min > part.twist_max)
            {
                return fail(error, where + "'twist_min' is above 'twist_max'");
            }
            warn_unknown(object,
                         {"joint",
                          "to",
                          "shape",
                          "radius",
                          "length",
                          "half_extents",
                          "center",
                          "mass",
                          "constraint",
                          "axis",
                          "normal",
                          "cone_angle_y",
                          "cone_angle_z",
                          "twist_min",
                          "twist_max",
                          "limit_min",
                          "limit_max"},
                         label,
                         where);
            return true;
        }

        // A drive's values at @p object into @p drive, which holds the ones left out.
        bool read_drive(const json& object, ragdoll_drive& drive, const std::string& where, std::string* error)
        {
            return read_enum(object, "mode", k_drive_modes, drive.mode, where, error) &&
                   read_number(object, "strength", 0.0, 4.0, drive.strength, where, error) &&
                   read_number(object, "damping", 0.0, 10.0, drive.damping, where, error) &&
                   read_number(object, "blend", 0.0, 1.0, drive.blend, where, error);
        }

        bool read_profile(
            const json& object, std::size_t index, ragdoll_profile& profile, std::string_view label, std::string* error)
        {
            std::string where = "profile " + std::to_string(index) + ": ";
            if (!object.is_object())
            {
                return fail(error, where + "is not a JSON object");
            }
            const auto name = object.find("name");
            if (name == object.end() || !name->is_string() || name->get<std::string>().empty())
            {
                return fail(error, where + "has no 'name'");
            }
            profile.name = name->get<std::string>();
            where = "profile '" + profile.name + "': ";
            if (!read_drive(object, profile.drive, where, error))
            {
                return false;
            }
            if (const auto regions = object.find("regions"); regions != object.end())
            {
                if (!regions->is_array())
                {
                    return fail(error, where + "'regions' is not a list");
                }
                for (const json& entry : *regions)
                {
                    if (!entry.is_object() || !entry.contains("joint"))
                    {
                        return fail(error, where + "a region names no 'joint'");
                    }
                    ragdoll_region region;
                    region.drive = profile.drive;
                    if (!read_name(entry, "joint", region.joint, where, error))
                    {
                        return false;
                    }
                    const std::string at = where + "region '" + region.joint + "': ";
                    if (const auto children = entry.find("children"); children != entry.end())
                    {
                        if (!children->is_boolean())
                        {
                            return fail(error, at + "'children' is not true or false");
                        }
                        region.include_children = children->get<bool>();
                    }
                    if (!read_drive(entry, region.drive, at, error))
                    {
                        return false;
                    }
                    warn_unknown(entry, {"joint", "children", "mode", "strength", "damping", "blend"}, label, at);
                    profile.regions.push_back(std::move(region));
                }
            }
            warn_unknown(object, {"name", "mode", "strength", "damping", "blend", "regions"}, label, where);
            return true;
        }

        bool read_balance(const json& object, ragdoll_balance& balance, std::string_view label, std::string* error)
        {
            const std::string where = "balance: ";
            if (!object.is_object())
            {
                return fail(error, where + "is not a JSON object");
            }
            const auto feet = object.find("feet");
            if (feet == object.end() || !feet->is_array() || feet->empty())
            {
                return fail(error, where + "'feet' is not a list of one joint or more");
            }
            for (const json& foot : *feet)
            {
                if (!foot.is_string() || foot.get<std::string>().empty())
                {
                    return fail(error, where + "'feet' holds something not a joint's name");
                }
                balance.feet.push_back(foot.get<std::string>());
            }
            if (!read_name(object, "tilt_joint", balance.tilt_joint, where, error) ||
                !read_number(object, "margin", 0.0, 100.0, balance.margin, where, error) ||
                !read_number(object, "max_tilt", 0.0, 180.0, balance.max_tilt, where, error) ||
                !read_number(object, "rest_speed", 0.0, 100.0, balance.rest_speed, where, error) ||
                !read_number(object, "rest_seconds", 0.0, 1.0e3, balance.rest_seconds, where, error) ||
                !read_number(object, "recover_seconds", 0.0, 1.0e3, balance.recover_seconds, where, error))
            {
                return false;
            }
            if (const auto recover = object.find("recover"); recover != object.end())
            {
                if (!recover->is_boolean())
                {
                    return fail(error, where + "'recover' is not true or false");
                }
                balance.recover = recover->get<bool>();
            }
            warn_unknown(object,
                         {"feet",
                          "tilt_joint",
                          "margin",
                          "max_tilt",
                          "rest_speed",
                          "rest_seconds",
                          "recover_seconds",
                          "recover"},
                         label,
                         where);
            return true;
        }
    } // namespace

    const ragdoll_profile* find_ragdoll_profile(const ragdoll& asset, std::string_view name) noexcept
    {
        for (const ragdoll_profile& profile : asset.profiles)
        {
            if (profile.name == name)
            {
                return &profile;
            }
        }
        return nullptr;
    }

    std::string_view ragdoll_shape_name(ragdoll_shape shape) noexcept
    {
        for (const named<ragdoll_shape>& entry : k_shapes)
        {
            if (entry.value == shape)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::string_view ragdoll_constraint_name(ragdoll_constraint constraint) noexcept
    {
        for (const named<ragdoll_constraint>& entry : k_constraints)
        {
            if (entry.value == constraint)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::optional<ragdoll> parse_ragdoll(std::string_view text, std::string_view label, std::string* error)
    {
        const json document = json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            fail(error, "not a JSON object");
            return std::nullopt;
        }
        ragdoll result;
        const std::string top;
        // Restitution above 1 adds energy at every bounce; a friction or a
        // damping past 100 is a typo.
        if (!read_vec3(document, "forward", result.forward, false, true, top, error) ||
            !read_vec3(document, "up", result.up, false, true, top, error) ||
            !read_positive(document, "density", result.density, top, error) ||
            !read_number(document, "friction", 0.0, 100.0, result.friction, top, error) ||
            !read_number(document, "restitution", 0.0, 1.0, result.restitution, top, error) ||
            !read_number(document, "linear_damping", 0.0, 100.0, result.linear_damping, top, error) ||
            !read_number(document, "angular_damping", 0.0, 100.0, result.angular_damping, top, error) ||
            !read_number(document, "joint_friction", 0.0, 1.0e6, result.joint_friction, top, error))
        {
            return std::nullopt;
        }
        const auto parts = document.find("parts");
        if (parts == document.end() || !parts->is_array() || parts->empty())
        {
            fail(error, "'parts' is not a list of one part or more");
            return std::nullopt;
        }
        for (std::size_t index = 0; index < parts->size(); ++index)
        {
            ragdoll_part part;
            if (!read_part((*parts)[index], index, part, label, error))
            {
                return std::nullopt;
            }
            const bool taken = std::any_of(result.parts.begin(),
                                           result.parts.end(),
                                           [&part](const ragdoll_part& other) { return other.joint == part.joint; });
            if (taken)
            {
                fail(error, "two parts name the joint '" + part.joint + "'");
                return std::nullopt;
            }
            result.parts.push_back(std::move(part));
        }
        if (const auto profiles = document.find("profiles"); profiles != document.end())
        {
            if (!profiles->is_array())
            {
                fail(error, "'profiles' is not a list");
                return std::nullopt;
            }
            for (std::size_t index = 0; index < profiles->size(); ++index)
            {
                ragdoll_profile profile;
                if (!read_profile((*profiles)[index], index, profile, label, error))
                {
                    return std::nullopt;
                }
                if (find_ragdoll_profile(result, profile.name) != nullptr)
                {
                    fail(error, "two profiles are named '" + profile.name + "'");
                    return std::nullopt;
                }
                result.profiles.push_back(std::move(profile));
            }
        }
        if (const auto balance = document.find("balance"); balance != document.end())
        {
            if (!read_balance(*balance, result.balance, label, error))
            {
                return std::nullopt;
            }
        }
        warn_unknown(document,
                     {"forward",
                      "up",
                      "density",
                      "friction",
                      "restitution",
                      "linear_damping",
                      "angular_damping",
                      "joint_friction",
                      "parts",
                      "profiles",
                      "balance"},
                     label,
                     top);
        return result;
    }
} // namespace assets
