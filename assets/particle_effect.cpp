// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/particle_effect.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <string>

#include <nlohmann/json.hpp>

#include <core/log.hpp>

namespace assets
{
    namespace
    {
        struct named_property
        {
            std::string_view name;
            particle_property property;
            particle_parameter_kind kind;
        };

        constexpr std::array<named_property, particle_property_count> k_properties = {{
            {"rate", particle_property::rate, particle_parameter_kind::number},
            {"burst", particle_property::burst, particle_parameter_kind::number},
            {"lifetime", particle_property::lifetime, particle_parameter_kind::number},
            {"speed", particle_property::speed, particle_parameter_kind::number},
            {"size", particle_property::size, particle_parameter_kind::number},
            {"gravity", particle_property::gravity, particle_parameter_kind::number},
            {"drag", particle_property::drag, particle_parameter_kind::number},
            {"wind", particle_property::wind, particle_parameter_kind::number},
            {"noise", particle_property::noise, particle_parameter_kind::number},
            {"attractor", particle_property::attractor, particle_parameter_kind::number},
            {"color", particle_property::color, particle_parameter_kind::color},
            {"attractor_position", particle_property::attractor_position, particle_parameter_kind::vector},
        }};

        // The largest magnitude a number of the format may have: past it a
        // value is a typo, and the GPU's floats would lose it anyway.
        constexpr double k_largest = 1.0e6;

        // Reads one file, keeping the reason the first error gave and the
        // path of the value it was found at ("emitters[1].shape.radius").
        struct reader
        {
            std::string_view label;
            std::string* error{nullptr};

            bool fail(const std::string& where, const std::string& message) const
            {
                if (error != nullptr)
                {
                    *error = where.empty() ? message : "'" + where + "' " + message;
                }
                return false;
            }

            // Warns about each key of @p object that @p known lacks.
            void warn_unknown(const nlohmann::json& object,
                              const std::string& where,
                              std::initializer_list<std::string_view> known) const
            {
                for (const auto& item : object.items())
                {
                    const std::string& key = item.key();
                    if (std::find(known.begin(), known.end(), key) == known.end())
                    {
                        LOG_WRN("particle effect %.*s: ignoring unknown key '%s%s%s'",
                                static_cast<int>(label.size()),
                                label.data(),
                                where.c_str(),
                                where.empty() ? "" : ".",
                                key.c_str());
                    }
                }
            }

            static std::string join(const std::string& where, std::string_view key)
            {
                return where.empty() ? std::string{key} : where + "." + std::string{key};
            }

            bool number(const nlohmann::json& value, const std::string& where, double min, double max, float& out) const
            {
                if (!value.is_number())
                {
                    return fail(where, "is not a number");
                }
                const double read = value.get<double>();
                if (!std::isfinite(read) || read < min || read > max)
                {
                    return fail(where, "is " + value.dump() + ", outside " + range_text(min, max));
                }
                out = static_cast<float>(read);
                return true;
            }

            bool optional_number(const nlohmann::json& object,
                                 const std::string& where,
                                 std::string_view key,
                                 double min,
                                 double max,
                                 float& out) const
            {
                const auto it = object.find(key);
                return it == object.end() || number(*it, join(where, key), min, max, out);
            }

            bool optional_count(const nlohmann::json& object,
                                const std::string& where,
                                std::string_view key,
                                uint32_t min,
                                uint32_t max,
                                uint32_t& out) const
            {
                const auto it = object.find(key);
                if (it == object.end())
                {
                    return true;
                }
                if (!it->is_number_integer() && !it->is_number_unsigned())
                {
                    return fail(join(where, key), "is not a whole number");
                }
                const int64_t read = it->get<int64_t>();
                if (read < static_cast<int64_t>(min) || read > static_cast<int64_t>(max))
                {
                    return fail(join(where, key),
                                "is " + it->dump() + ", outside " + std::to_string(min) + " to " + std::to_string(max));
                }
                out = static_cast<uint32_t>(read);
                return true;
            }

            bool
            optional_bool(const nlohmann::json& object, const std::string& where, std::string_view key, bool& out) const
            {
                const auto it = object.find(key);
                if (it == object.end())
                {
                    return true;
                }
                if (!it->is_boolean())
                {
                    return fail(join(where, key), "is not true or false");
                }
                out = it->get<bool>();
                return true;
            }

            bool optional_string(const nlohmann::json& object,
                                 const std::string& where,
                                 std::string_view key,
                                 std::string& out) const
            {
                const auto it = object.find(key);
                if (it == object.end())
                {
                    return true;
                }
                if (!it->is_string())
                {
                    return fail(join(where, key), "is not a string");
                }
                out = it->get<std::string>();
                return true;
            }

            // A number for a range of one value, or [min, max].
            bool optional_range(const nlohmann::json& object,
                                const std::string& where,
                                std::string_view key,
                                double min,
                                double max,
                                particle_range& out) const
            {
                const auto it = object.find(key);
                if (it == object.end())
                {
                    return true;
                }
                const std::string path = join(where, key);
                if (it->is_number())
                {
                    float value = 0.0f;
                    if (!number(*it, path, min, max, value))
                    {
                        return false;
                    }
                    out = {value, value};
                    return true;
                }
                if (!it->is_array() || it->size() != 2)
                {
                    return fail(path, "is not a number or a [min, max] pair");
                }
                particle_range read{};
                if (!number((*it)[0], path + "[0]", min, max, read.min) ||
                    !number((*it)[1], path + "[1]", min, max, read.max))
                {
                    return false;
                }
                if (read.max < read.min)
                {
                    return fail(path, "has its maximum below its minimum");
                }
                out = read;
                return true;
            }

            // An array of exactly @p size numbers into @p out.
            bool numbers(const nlohmann::json& value, const std::string& where, size_t size, float* out) const
            {
                if (!value.is_array() || value.size() != size)
                {
                    return fail(where, "is not an array of " + std::to_string(size) + " numbers");
                }
                for (size_t i = 0; i < size; ++i)
                {
                    if (!number(value[i], where + "[" + std::to_string(i) + "]", -k_largest, k_largest, out[i]))
                    {
                        return false;
                    }
                }
                return true;
            }

            bool optional_vec3(const nlohmann::json& object,
                               const std::string& where,
                               std::string_view key,
                               core::math::vec3& out) const
            {
                const auto it = object.find(key);
                std::array<float, 3> read{};
                if (it == object.end())
                {
                    return true;
                }
                if (!numbers(*it, join(where, key), 3, read.data()))
                {
                    return false;
                }
                out = {read[0], read[1], read[2]};
                return true;
            }

            // A linear RGBA colour: four numbers, the alpha 0 to 1 and the
            // rest 0 or more.
            bool color(const nlohmann::json& value, const std::string& where, core::math::vec4& out) const
            {
                std::array<float, 4> read{};
                if (!numbers(value, where, 4, read.data()))
                {
                    return false;
                }
                if (read[0] < 0.0f || read[1] < 0.0f || read[2] < 0.0f || read[3] < 0.0f || read[3] > 1.0f)
                {
                    return fail(where, "is " + value.dump() + ", not a colour with RGB 0 or more and alpha 0 to 1");
                }
                out = {read[0], read[1], read[2], read[3]};
                return true;
            }

            static std::string range_text(double min, double max)
            {
                const auto text = [](double value)
                {
                    std::string out = std::to_string(value);
                    out.erase(out.find_last_not_of('0') + 1);
                    if (!out.empty() && out.back() == '.')
                    {
                        out.pop_back();
                    }
                    return out;
                };
                return text(min) + " to " + text(max);
            }

            template<typename Key, typename ReadValue>
            bool curve(const nlohmann::json& object,
                       const std::string& where,
                       std::string_view key,
                       std::vector<Key>& out,
                       ReadValue read_value) const
            {
                const auto it = object.find(key);
                if (it == object.end())
                {
                    return true;
                }
                const std::string path = join(where, key);
                if (!it->is_array() || it->empty() || it->size() > max_particle_curve_keys)
                {
                    return fail(path, "is not an array of 1 to " + std::to_string(max_particle_curve_keys) + " keys");
                }
                out.clear();
                for (size_t i = 0; i < it->size(); ++i)
                {
                    const nlohmann::json& entry = (*it)[i];
                    const std::string entry_path = path + "[" + std::to_string(i) + "]";
                    if (!entry.is_object() || !entry.contains("value"))
                    {
                        return fail(entry_path, "is not an object with a 'value'");
                    }
                    Key read{};
                    if (!optional_number(entry, entry_path, "time", 0.0, 1.0, read.time) ||
                        !read_value(entry["value"], join(entry_path, "value"), read.value))
                    {
                        return false;
                    }
                    if (!out.empty() && read.time < out.back().time)
                    {
                        return fail(entry_path, "comes before the key ahead of it");
                    }
                    warn_unknown(entry, entry_path, {"time", "value"});
                    out.push_back(read);
                }
                return true;
            }

            template<typename Enum, size_t N>
            bool optional_enum(const nlohmann::json& object,
                               const std::string& where,
                               std::string_view key,
                               const std::array<std::pair<std::string_view, Enum>, N>& names,
                               Enum& out) const
            {
                const auto it = object.find(key);
                if (it == object.end())
                {
                    return true;
                }
                if (it->is_string())
                {
                    const std::string name = it->get<std::string>();
                    for (const auto& [text, value] : names)
                    {
                        if (text == name)
                        {
                            out = value;
                            return true;
                        }
                    }
                }
                std::string choices;
                for (const auto& entry : names)
                {
                    choices += (choices.empty() ? "" : "|") + std::string{entry.first};
                }
                return fail(join(where, key), "is " + it->dump() + ", not one of " + choices);
            }

            bool parameters(const nlohmann::json& document, particle_effect& effect) const;
            bool emitter(const nlohmann::json& value,
                         const std::string& where,
                         const particle_effect& effect,
                         particle_emitter& out) const;
            bool shape(const nlohmann::json& value, const std::string& where, particle_emission_shape& out) const;
            bool forces(const nlohmann::json& value, const std::string& where, particle_emitter& out) const;
            bool collision(const nlohmann::json& value, const std::string& where, particle_collision& out) const;
            bool render(const nlohmann::json& value, const std::string& where, particle_render_settings& out) const;
            bool bindings(const nlohmann::json& value,
                          const std::string& where,
                          const particle_effect& effect,
                          std::vector<particle_binding>& out) const;
        };

        constexpr std::array<std::pair<std::string_view, particle_shape>, 5> k_shapes = {{
            {"point", particle_shape::point},
            {"sphere", particle_shape::sphere},
            {"hemisphere", particle_shape::hemisphere},
            {"box", particle_shape::box},
            {"disc", particle_shape::disc},
        }};

        constexpr std::array<std::pair<std::string_view, particle_space>, 2> k_spaces = {{
            {"world", particle_space::world},
            {"local", particle_space::local},
        }};

        constexpr std::array<std::pair<std::string_view, particle_render_mode>, 4> k_modes = {{
            {"billboard", particle_render_mode::billboard},
            {"stretched", particle_render_mode::stretched},
            {"mesh", particle_render_mode::mesh},
            {"ribbon", particle_render_mode::ribbon},
        }};

        constexpr std::array<std::pair<std::string_view, particle_collision_mode>, 2> k_collision_modes = {{
            {"depth", particle_collision_mode::depth},
            {"distance_field", particle_collision_mode::distance_field},
        }};

        constexpr std::array<std::pair<std::string_view, particle_blend>, 3> k_blends = {{
            {"additive", particle_blend::additive},
            {"alpha", particle_blend::alpha},
            {"premultiplied", particle_blend::premultiplied},
        }};

        bool reader::parameters(const nlohmann::json& document, particle_effect& effect) const
        {
            const auto it = document.find("parameters");
            if (it == document.end())
            {
                return true;
            }
            if (!it->is_object() || it->size() > max_particle_parameters)
            {
                return fail("parameters",
                            "is not an object of up to " + std::to_string(max_particle_parameters) + " parameters");
            }
            for (const auto& item : it->items())
            {
                const std::string path = "parameters." + item.key();
                particle_parameter parameter{};
                parameter.name = item.key();
                const nlohmann::json& value = item.value();
                if (parameter.name.empty())
                {
                    return fail(path, "has no name");
                }
                if (value.is_number())
                {
                    parameter.kind = particle_parameter_kind::number;
                    if (!number(value, path, -k_largest, k_largest, parameter.value.x))
                    {
                        return false;
                    }
                }
                else if (value.is_array() && value.size() == 3)
                {
                    parameter.kind = particle_parameter_kind::vector;
                    if (!numbers(value, path, 3, parameter.value.data()))
                    {
                        return false;
                    }
                }
                else if (value.is_array() && value.size() == 4)
                {
                    parameter.kind = particle_parameter_kind::color;
                    if (!color(value, path, parameter.value))
                    {
                        return false;
                    }
                }
                else
                {
                    return fail(path, "is not a number, a vector of three numbers or a colour of four");
                }
                effect.parameters.push_back(std::move(parameter));
            }
            return true;
        }

        bool reader::shape(const nlohmann::json& value, const std::string& where, particle_emission_shape& out) const
        {
            if (!value.is_object())
            {
                return fail(where, "is not an object");
            }
            if (!optional_enum(value, where, "type", k_shapes, out.type) ||
                !optional_number(value, where, "radius", 0.0, k_largest, out.radius) ||
                !optional_vec3(value, where, "extents", out.extents) ||
                !optional_bool(value, where, "surface", out.surface) ||
                !optional_number(value, where, "spread", 0.0, 180.0, out.spread) ||
                !optional_bool(value, where, "radial", out.radial))
            {
                return false;
            }
            if (out.extents.x < 0.0f || out.extents.y < 0.0f || out.extents.z < 0.0f)
            {
                return fail(join(where, "extents"), "has a negative half size");
            }
            warn_unknown(value, where, {"type", "radius", "extents", "surface", "spread", "radial"});
            return true;
        }

        bool reader::forces(const nlohmann::json& value, const std::string& where, particle_emitter& out) const
        {
            if (!value.is_object())
            {
                return fail(where, "is not an object");
            }
            if (!optional_vec3(value, where, "gravity", out.gravity) ||
                !optional_number(value, where, "drag", 0.0, 1000.0, out.drag) ||
                !optional_number(value, where, "wind", 0.0, 1000.0, out.wind))
            {
                return false;
            }
            if (const auto noise = value.find("noise"); noise != value.end())
            {
                const std::string path = join(where, "noise");
                if (!noise->is_object())
                {
                    return fail(path, "is not an object");
                }
                if (!optional_number(*noise, path, "strength", -k_largest, k_largest, out.noise.strength) ||
                    !optional_number(*noise, path, "frequency", 0.0, 1000.0, out.noise.frequency) ||
                    !optional_number(*noise, path, "scroll", -k_largest, k_largest, out.noise.scroll))
                {
                    return false;
                }
                warn_unknown(*noise, path, {"strength", "frequency", "scroll"});
            }
            if (const auto attractors = value.find("attractors"); attractors != value.end())
            {
                const std::string path = join(where, "attractors");
                if (!attractors->is_array() || attractors->size() > max_particle_attractors)
                {
                    return fail(path,
                                "is not an array of up to " + std::to_string(max_particle_attractors) + " attractors");
                }
                for (size_t i = 0; i < attractors->size(); ++i)
                {
                    const nlohmann::json& entry = (*attractors)[i];
                    const std::string entry_path = path + "[" + std::to_string(i) + "]";
                    if (!entry.is_object())
                    {
                        return fail(entry_path, "is not an object");
                    }
                    particle_attractor attractor{};
                    if (!optional_vec3(entry, entry_path, "position", attractor.position) ||
                        !optional_number(entry, entry_path, "strength", -k_largest, k_largest, attractor.strength) ||
                        !optional_number(entry, entry_path, "radius", 0.0, k_largest, attractor.radius))
                    {
                        return false;
                    }
                    warn_unknown(entry, entry_path, {"position", "strength", "radius"});
                    out.attractors.push_back(attractor);
                }
            }
            warn_unknown(value, where, {"gravity", "drag", "wind", "noise", "attractors"});
            return true;
        }

        bool reader::collision(const nlohmann::json& value, const std::string& where, particle_collision& out) const
        {
            if (!value.is_object())
            {
                return fail(where, "is not an object");
            }
            // A collision in the file turns it on unless it says otherwise.
            out.enabled = true;
            if (!optional_bool(value, where, "enabled", out.enabled) ||
                !optional_enum(value, where, "mode", k_collision_modes, out.mode) ||
                !optional_number(value, where, "bounce", 0.0, 1.0, out.bounce) ||
                !optional_number(value, where, "friction", 0.0, 1.0, out.friction) ||
                !optional_number(value, where, "radius_scale", 0.0, 100.0, out.radius_scale))
            {
                return false;
            }
            warn_unknown(value, where, {"enabled", "mode", "bounce", "friction", "radius_scale"});
            return true;
        }

        bool reader::render(const nlohmann::json& value, const std::string& where, particle_render_settings& out) const
        {
            if (!value.is_object())
            {
                return fail(where, "is not an object");
            }
            if (!optional_enum(value, where, "mode", k_modes, out.mode) ||
                !optional_string(value, where, "texture", out.texture) ||
                !optional_string(value, where, "mesh", out.mesh) ||
                !optional_enum(value, where, "blend", k_blends, out.blend) ||
                !optional_bool(value, where, "lit", out.lit) ||
                !optional_number(value, where, "softness", 0.0, 1000.0, out.softness) ||
                !optional_bool(value, where, "sort", out.sort) ||
                !optional_number(value, where, "stretch", 0.0, 100.0, out.stretch))
            {
                return false;
            }
            if (const auto flipbook = value.find("flipbook"); flipbook != value.end())
            {
                const std::string path = join(where, "flipbook");
                if (!flipbook->is_object())
                {
                    return fail(path, "is not an object");
                }
                if (!optional_count(*flipbook, path, "columns", 1, 64, out.flipbook.columns) ||
                    !optional_count(*flipbook, path, "rows", 1, 64, out.flipbook.rows) ||
                    !optional_number(*flipbook, path, "fps", 0.0, 1000.0, out.flipbook.fps) ||
                    !optional_bool(*flipbook, path, "over_life", out.flipbook.over_life) ||
                    !optional_bool(*flipbook, path, "random_start", out.flipbook.random_start))
                {
                    return false;
                }
                warn_unknown(*flipbook, path, {"columns", "rows", "fps", "over_life", "random_start"});
            }
            if (out.mode == particle_render_mode::mesh && out.mesh.empty())
            {
                return fail(join(where, "mesh"), "is missing, and the mode is mesh");
            }
            if (out.mode == particle_render_mode::ribbon && out.sort)
            {
                return fail(join(where, "sort"), "is set on a ribbon, which draws in spawn order");
            }
            warn_unknown(
                value, where, {"mode", "texture", "mesh", "flipbook", "blend", "lit", "softness", "sort", "stretch"});
            return true;
        }

        bool reader::bindings(const nlohmann::json& value,
                              const std::string& where,
                              const particle_effect& effect,
                              std::vector<particle_binding>& out) const
        {
            if (!value.is_object())
            {
                return fail(where, "is not an object");
            }
            for (const auto& item : value.items())
            {
                const std::string path = join(where, item.key());
                const std::optional<particle_property> property = particle_property_from_name(item.key());
                if (!property.has_value())
                {
                    std::string choices;
                    for (const named_property& entry : k_properties)
                    {
                        choices += (choices.empty() ? "" : "|") + std::string{entry.name};
                    }
                    return fail(path, "is not a property, one of " + choices);
                }
                if (!item.value().is_string())
                {
                    return fail(path, "is not a parameter's name");
                }
                const std::string name = item.value().get<std::string>();
                const std::optional<uint32_t> parameter = find_particle_parameter(effect, name);
                if (!parameter.has_value())
                {
                    return fail(path, "names '" + name + "', which the effect's parameters lack");
                }
                const particle_parameter_kind wanted = particle_property_kind(*property);
                if (effect.parameters[*parameter].kind != wanted)
                {
                    static constexpr std::array<std::string_view, 3> kinds = {"number", "vector", "colour"};
                    return fail(path,
                                "names '" + name + "', which is not a " +
                                    std::string{kinds[static_cast<size_t>(wanted)]});
                }
                out.push_back({*property, *parameter});
            }
            // In the order of the properties, whatever order the object's
            // keys came in.
            std::sort(out.begin(),
                      out.end(),
                      [](const particle_binding& a, const particle_binding& b) { return a.property < b.property; });
            return true;
        }

        bool reader::emitter(const nlohmann::json& value,
                             const std::string& where,
                             const particle_effect& effect,
                             particle_emitter& out) const
        {
            if (!value.is_object())
            {
                return fail(where, "is not an object");
            }
            if (!optional_string(value, where, "name", out.name) ||
                !optional_count(value, where, "max_particles", 1, max_particles_per_emitter, out.max_particles) ||
                !optional_number(value, where, "duration", 0.001, k_largest, out.duration) ||
                !optional_bool(value, where, "looping", out.looping) ||
                !optional_number(value, where, "start_delay", 0.0, k_largest, out.start_delay) ||
                !optional_number(value, where, "rate", 0.0, k_largest, out.rate) ||
                !optional_range(value, where, "lifetime", 0.001, k_largest, out.lifetime) ||
                !optional_range(value, where, "speed", -k_largest, k_largest, out.speed) ||
                !optional_range(value, where, "size", 0.0, k_largest, out.size) ||
                !optional_range(value, where, "rotation", -k_largest, k_largest, out.rotation) ||
                !optional_range(value, where, "angular_velocity", -k_largest, k_largest, out.angular_velocity) ||
                !optional_enum(value, where, "space", k_spaces, out.space) ||
                !optional_count(value, where, "seed", 0, UINT32_MAX, out.seed))
            {
                return false;
            }
            if (const auto bursts = value.find("bursts"); bursts != value.end())
            {
                const std::string path = join(where, "bursts");
                if (!bursts->is_array() || bursts->size() > max_particle_bursts)
                {
                    return fail(path, "is not an array of up to " + std::to_string(max_particle_bursts) + " bursts");
                }
                for (size_t i = 0; i < bursts->size(); ++i)
                {
                    const nlohmann::json& entry = (*bursts)[i];
                    const std::string entry_path = path + "[" + std::to_string(i) + "]";
                    if (!entry.is_object())
                    {
                        return fail(entry_path, "is not an object");
                    }
                    particle_burst burst{};
                    if (!optional_number(entry, entry_path, "time", 0.0, k_largest, burst.time) ||
                        !optional_count(entry, entry_path, "count", 0, max_particles_per_emitter, burst.count) ||
                        !optional_count(entry, entry_path, "cycles", 1, 1000000, burst.cycles) ||
                        !optional_number(entry, entry_path, "interval", 0.0, k_largest, burst.interval))
                    {
                        return false;
                    }
                    warn_unknown(entry, entry_path, {"time", "count", "cycles", "interval"});
                    out.bursts.push_back(burst);
                }
            }
            if (const auto it = value.find("shape"); it != value.end() && !shape(*it, join(where, "shape"), out.shape))
            {
                return false;
            }
            if (const auto it = value.find("color"); it != value.end())
            {
                const std::string path = join(where, "color");
                if (it->is_array() && it->size() == 2 && (*it)[0].is_array())
                {
                    if (!color((*it)[0], path + "[0]", out.color_min) || !color((*it)[1], path + "[1]", out.color_max))
                    {
                        return false;
                    }
                }
                else if (!color(*it, path, out.color_min))
                {
                    return false;
                }
                else
                {
                    out.color_max = out.color_min;
                }
            }
            const auto read_color = [this](const nlohmann::json& v, const std::string& p, core::math::vec4& o)
            { return color(v, p, o); };
            const auto read_scalar = [this](const nlohmann::json& v, const std::string& p, float& o)
            { return number(v, p, 0.0, k_largest, o); };
            if (!curve(value, where, "color_over_life", out.color_over_life, read_color) ||
                !curve(value, where, "size_over_life", out.size_over_life, read_scalar))
            {
                return false;
            }
            if (const auto it = value.find("forces"); it != value.end() && !forces(*it, join(where, "forces"), out))
            {
                return false;
            }
            if (const auto it = value.find("collision");
                it != value.end() && !collision(*it, join(where, "collision"), out.collision))
            {
                return false;
            }
            if (const auto it = value.find("render");
                it != value.end() && !render(*it, join(where, "render"), out.render))
            {
                return false;
            }
            if (const auto it = value.find("bindings");
                it != value.end() && !bindings(*it, join(where, "bindings"), effect, out.bindings))
            {
                return false;
            }
            warn_unknown(value, where, {"name",
                                        "max_particles",
                                        "duration",
                                        "looping",
                                        "start_delay",
                                        "rate",
                                        "bursts",
                                        "shape",
                                        "lifetime",
                                        "speed",
                                        "size",
                                        "rotation",
                                        "angular_velocity",
                                        "color",
                                        "color_over_life",
                                        "size_over_life",
                                        "forces",
                                        "collision",
                                        "space",
                                        "render",
                                        "bindings",
                                        "seed"});
            return true;
        }

        template<typename Key, typename Value>
        Value sample_curve(std::span<const Key> curve, float time, Value fallback) noexcept
        {
            if (curve.empty())
            {
                return fallback;
            }
            time = std::clamp(time, 0.0f, 1.0f);
            if (time <= curve.front().time)
            {
                return curve.front().value;
            }
            for (size_t i = 1; i < curve.size(); ++i)
            {
                const Key& next = curve[i];
                if (time <= next.time)
                {
                    const Key& previous = curve[i - 1];
                    const float span = next.time - previous.time;
                    const float t = span > 0.0f ? (time - previous.time) / span : 1.0f;
                    return previous.value + (next.value - previous.value) * t;
                }
            }
            return curve.back().value;
        }
    } // namespace

    std::string_view particle_property_name(particle_property property) noexcept
    {
        for (const named_property& entry : k_properties)
        {
            if (entry.property == property)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::optional<particle_property> particle_property_from_name(std::string_view name) noexcept
    {
        for (const named_property& entry : k_properties)
        {
            if (entry.name == name)
            {
                return entry.property;
            }
        }
        return std::nullopt;
    }

    particle_parameter_kind particle_property_kind(particle_property property) noexcept
    {
        for (const named_property& entry : k_properties)
        {
            if (entry.property == property)
            {
                return entry.kind;
            }
        }
        return particle_parameter_kind::number;
    }

    std::optional<uint32_t> find_particle_parameter(const particle_effect& effect, std::string_view name) noexcept
    {
        for (size_t i = 0; i < effect.parameters.size(); ++i)
        {
            if (effect.parameters[i].name == name)
            {
                return static_cast<uint32_t>(i);
            }
        }
        return std::nullopt;
    }

    core::math::vec4 sample_particle_curve(std::span<const particle_color_key> curve, float time) noexcept
    {
        return sample_curve(curve, time, core::math::vec4{1.0f});
    }

    float sample_particle_curve(std::span<const particle_scalar_key> curve, float time) noexcept
    {
        return sample_curve(curve, time, 1.0f);
    }

    std::optional<particle_effect>
    parse_particle_effect(std::string_view text, std::string_view label, std::string* error)
    {
        const reader read{label, error};
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            read.fail({}, "not a JSON object");
            return std::nullopt;
        }
        particle_effect effect;
        if (!read.parameters(document, effect))
        {
            return std::nullopt;
        }
        const auto emitters = document.find("emitters");
        if (emitters == document.end() || !emitters->is_array() || emitters->empty() ||
            emitters->size() > max_particle_emitters)
        {
            read.fail("emitters", "is not an array of 1 to " + std::to_string(max_particle_emitters) + " emitters");
            return std::nullopt;
        }
        for (size_t i = 0; i < emitters->size(); ++i)
        {
            particle_emitter emitter{};
            if (!read.emitter((*emitters)[i], "emitters[" + std::to_string(i) + "]", effect, emitter))
            {
                return std::nullopt;
            }
            effect.emitters.push_back(std::move(emitter));
        }
        read.warn_unknown(document, {}, {"parameters", "emitters"});
        return effect;
    }
} // namespace assets
