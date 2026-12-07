// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/foliage_layer.hpp>

#include <cmath>
#include <initializer_list>
#include <limits>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        constexpr std::string_view k_format = "alphaengine.foliage_layer";
        constexpr int k_version = 1;

        // Reports @p message, prefixed with @p where, through @p error.
        bool fail(std::string* error, const std::string& where, const std::string& message)
        {
            if (error != nullptr)
            {
                *error = where.empty() ? message : where + ": " + message;
            }
            return false;
        }

        // Fails on a key of @p object that @p known does not list.
        bool check_keys(const nlohmann::json& object,
                        std::initializer_list<std::string_view> known,
                        const std::string& where,
                        std::string* error)
        {
            for (const auto& [key, value] : object.items())
            {
                bool listed = false;
                for (const std::string_view name : known)
                {
                    listed = listed || key == name;
                }
                if (!listed)
                {
                    return fail(error, where, "'" + key + "' is not a key of the format");
                }
            }
            return true;
        }

        // Reads the number at @p key, when there is one, into @p out, which
        // has to lie in [@p min, @p max].
        bool read_number(const nlohmann::json& object,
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
                return fail(error, where, std::string{"'"} + key + "' is not a number");
            }
            const double value = it->get<double>();
            if (!std::isfinite(value) || value < min || value > max)
            {
                return fail(error,
                            where,
                            std::string{"'"} + key + "' is " + it->dump() + ", outside " + std::to_string(min) +
                                " to " + std::to_string(max));
            }
            out = static_cast<float>(value);
            return true;
        }

        // Reads the integer at @p key, when there is one, into @p out, which
        // has to lie in [@p min, @p max].
        template<typename T>
        bool read_integer(const nlohmann::json& object,
                          const char* key,
                          int64_t min,
                          int64_t max,
                          T& out,
                          const std::string& where,
                          std::string* error)
        {
            const auto it = object.find(key);
            if (it == object.end())
            {
                return true;
            }
            if (!it->is_number_integer())
            {
                return fail(error, where, std::string{"'"} + key + "' is not an integer");
            }
            const int64_t value = it->get<int64_t>();
            if (value < min || value > max)
            {
                return fail(error, where, std::string{"'"} + key + "' is " + it->dump() + ", out of range");
            }
            out = static_cast<T>(value);
            return true;
        }

        // Reads the array of @p count numbers at @p key, when there is one,
        // into @p out.
        bool read_numbers(const nlohmann::json& object,
                          const char* key,
                          std::size_t count,
                          float* out,
                          const std::string& where,
                          std::string* error)
        {
            const auto it = object.find(key);
            if (it == object.end())
            {
                return true;
            }
            if (!it->is_array() || it->size() != count)
            {
                return fail(error, where, std::string{"'"} + key + "' is not an array of " + std::to_string(count));
            }
            for (std::size_t i = 0; i < count; ++i)
            {
                const nlohmann::json& value = (*it)[i];
                if (!value.is_number() || !std::isfinite(value.get<double>()))
                {
                    return fail(error, where, std::string{"'"} + key + "' holds " + value.dump() + ", not a number");
                }
                out[i] = static_cast<float>(value.get<double>());
            }
            return true;
        }

        bool read_string(const nlohmann::json& object,
                         const char* key,
                         std::string& out,
                         const std::string& where,
                         std::string* error)
        {
            const auto it = object.find(key);
            if (it == object.end())
            {
                return true;
            }
            if (!it->is_string())
            {
                return fail(error, where, std::string{"'"} + key + "' is not a string");
            }
            out = it->get<std::string>();
            return true;
        }

        bool read_boolean(
            const nlohmann::json& object, const char* key, bool& out, const std::string& where, std::string* error)
        {
            const auto it = object.find(key);
            if (it == object.end())
            {
                return true;
            }
            if (!it->is_boolean())
            {
                return fail(error, where, std::string{"'"} + key + "' is not a boolean");
            }
            out = it->get<bool>();
            return true;
        }

        bool read_scatter(const nlohmann::json& object,
                          uint32_t type,
                          foliage_scatter_rule& rule,
                          const std::string& where,
                          std::string* error)
        {
            if (!object.is_object())
            {
                return fail(error, where, "'scatter' is not an object");
            }
            if (!check_keys(object, {"density", "scale", "height", "max_slope", "layer", "sink", "seed"}, where, error))
            {
                return false;
            }
            rule.type = type;
            float scale[2] = {rule.min_scale, rule.max_scale};
            float height[2] = {rule.min_height, rule.max_height};
            if (!read_number(object, "density", 0.0, 1000.0, rule.density, where, error) ||
                !read_numbers(object, "scale", 2, scale, where, error) ||
                !read_numbers(object, "height", 2, height, where, error) ||
                !read_number(object, "max_slope", 0.0, 90.0, rule.max_slope, where, error) ||
                !read_integer(object, "layer", -1, 3, rule.layer, where, error) ||
                !read_number(object, "sink", -1000.0, 1000.0, rule.sink, where, error) ||
                !read_integer(object, "seed", 0, std::numeric_limits<uint32_t>::max(), rule.seed, where, error))
            {
                return false;
            }
            if (!(scale[0] > 0.0f) || scale[1] < scale[0])
            {
                return fail(error, where, "'scale' is not a positive range, its least first");
            }
            if (height[1] < height[0])
            {
                return fail(error, where, "'height' is not a range, its lowest first");
            }
            rule.min_scale = scale[0];
            rule.max_scale = scale[1];
            rule.min_height = height[0];
            rule.max_height = height[1];
            return true;
        }

        bool read_type(const nlohmann::json& object, uint32_t index, foliage_layer_type& type, std::string* error)
        {
            const std::string where = "type " + std::to_string(index);
            if (!object.is_object())
            {
                return fail(error, where, "not an object");
            }
            if (!check_keys(object,
                            {"name",
                             "levels",
                             "cull_distance",
                             "hysteresis",
                             "albedo",
                             "color",
                             "roughness",
                             "alpha_cutoff",
                             "height",
                             "flutter",
                             "casts_shadow",
                             "tint_variation",
                             "scatter",
                             "collision"},
                            where,
                            error))
            {
                return false;
            }
            if (!read_string(object, "name", type.name, where, error))
            {
                return false;
            }

            const auto levels = object.find("levels");
            if (levels == object.end() || !levels->is_array() || levels->empty() ||
                levels->size() > foliage_layer_max_levels)
            {
                return fail(error,
                            where,
                            "'levels' is not an array of 1 to " + std::to_string(foliage_layer_max_levels) +
                                " levels of detail");
            }
            for (std::size_t i = 0; i < levels->size(); ++i)
            {
                const nlohmann::json& entry = (*levels)[i];
                const std::string level_where = where + ", level " + std::to_string(i);
                if (!entry.is_object())
                {
                    return fail(error, level_where, "not an object");
                }
                foliage_layer_level level{};
                if (!check_keys(entry, {"mesh", "lod", "distance", "billboard", "albedo"}, level_where, error) ||
                    !read_string(entry, "mesh", level.mesh, level_where, error) ||
                    !read_integer(entry, "lod", 0, 255, level.lod, level_where, error) ||
                    !read_number(entry, "distance", 0.0, 1.0e6, level.distance, level_where, error) ||
                    !read_boolean(entry, "billboard", level.billboard, level_where, error) ||
                    !read_string(entry, "albedo", level.albedo, level_where, error))
                {
                    return false;
                }
                if (level.mesh.empty())
                {
                    return fail(error, level_where, "it names no mesh");
                }
                if (i == 0 && level.distance != 0.0f)
                {
                    return fail(error, level_where, "the first level begins at 0");
                }
                if (i > 0 && !(level.distance > type.levels.back().distance))
                {
                    return fail(error, level_where, "its distance is not beyond the level before");
                }
                type.levels.push_back(std::move(level));
            }

            float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
            const auto color_entry = object.find("color");
            const std::size_t color_count =
                color_entry != object.end() && color_entry->is_array() && color_entry->size() == 3 ? 3 : 4;
            if (!read_number(object, "cull_distance", 0.0, 1.0e6, type.cull_distance, where, error) ||
                !read_number(object, "hysteresis", 0.0, 0.5, type.hysteresis, where, error) ||
                !read_string(object, "albedo", type.albedo, where, error) ||
                !read_numbers(object, "color", color_count, color, where, error) ||
                !read_number(object, "roughness", 0.0, 1.0, type.roughness, where, error) ||
                !read_number(object, "alpha_cutoff", 0.0, 1.0, type.alpha_cutoff, where, error) ||
                !read_number(object, "height", 1.0e-3, 1.0e4, type.height, where, error) ||
                !read_number(object, "flutter", 0.0, 100.0, type.flutter, where, error) ||
                !read_number(object, "tint_variation", 0.0, 1.0, type.tint_variation, where, error))
            {
                return false;
            }
            type.color = core::math::vec4{color[0], color[1], color[2], color[3]};
            if (!(type.cull_distance > type.levels.back().distance))
            {
                return fail(error, where, "'cull_distance' is not beyond the last level's distance");
            }
            if (!read_boolean(object, "casts_shadow", type.casts_shadow, where, error))
            {
                return false;
            }
            if (const auto scatter = object.find("scatter"); scatter != object.end())
            {
                foliage_scatter_rule rule{};
                if (!read_scatter(*scatter, index, rule, where + ", scatter", error))
                {
                    return false;
                }
                type.scatter = rule;
            }
            if (const auto collision = object.find("collision"); collision != object.end())
            {
                const std::string collision_where = where + ", collision";
                if (!collision->is_object())
                {
                    return fail(error, where, "'collision' is not an object");
                }
                foliage_collision capsule{};
                if (!check_keys(*collision, {"radius", "height"}, collision_where, error) ||
                    !read_number(*collision, "radius", 1.0e-3, 1.0e3, capsule.radius, collision_where, error) ||
                    !read_number(*collision, "height", 1.0e-3, 1.0e4, capsule.height, collision_where, error))
                {
                    return false;
                }
                type.collision = capsule;
            }
            return true;
        }
    } // namespace

    std::vector<foliage_scatter_rule> foliage_layer::scatter_rules() const
    {
        std::vector<foliage_scatter_rule> rules;
        for (const foliage_layer_type& type : types)
        {
            if (type.scatter.has_value())
            {
                rules.push_back(*type.scatter);
            }
        }
        return rules;
    }

    std::optional<foliage_layer> parse_foliage_layer(std::string_view text, std::string* error)
    {
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            fail(error, {}, "not a JSON object");
            return std::nullopt;
        }
        if (!check_keys(document, {"format", "version", "cell_size", "area", "collision_layer", "types"}, {}, error))
        {
            return std::nullopt;
        }
        const auto format = document.find("format");
        if (format == document.end() || !format->is_string() || format->get<std::string>() != k_format)
        {
            fail(error, {}, "its format is not '" + std::string{k_format} + "'");
            return std::nullopt;
        }
        const auto version = document.find("version");
        if (version == document.end() || !version->is_number_integer() || version->get<int64_t>() != k_version)
        {
            fail(error, {}, "its version is not " + std::to_string(k_version));
            return std::nullopt;
        }

        foliage_layer layer;
        if (!read_number(document, "cell_size", 1.0, 4096.0, layer.cell_size, {}, error) ||
            !read_integer(document, "collision_layer", 0, 31, layer.collision_layer, {}, error))
        {
            return std::nullopt;
        }
        if (const auto area = document.find("area"); area != document.end())
        {
            float min[2] = {0.0f, 0.0f};
            float max[2] = {0.0f, 0.0f};
            if (!area->is_object() || !check_keys(*area, {"min", "max"}, "area", error) ||
                !read_numbers(*area, "min", 2, min, "area", error) ||
                !read_numbers(*area, "max", 2, max, "area", error))
            {
                if (!area->is_object())
                {
                    fail(error, {}, "'area' is not an object");
                }
                return std::nullopt;
            }
            if (!(max[0] > min[0]) || !(max[1] > min[1]))
            {
                fail(error, "area", "'max' is not beyond 'min' along both axes");
                return std::nullopt;
            }
            layer.area = foliage_area{core::math::vec2{min[0], min[1]}, core::math::vec2{max[0], max[1]}};
        }

        const auto types = document.find("types");
        if (types == document.end() || !types->is_array() || types->empty() || types->size() > foliage_layer_max_types)
        {
            fail(error, {}, "'types' is not an array of 1 to " + std::to_string(foliage_layer_max_types) + " types");
            return std::nullopt;
        }
        for (std::size_t i = 0; i < types->size(); ++i)
        {
            foliage_layer_type type{};
            if (!read_type((*types)[i], static_cast<uint32_t>(i), type, error))
            {
                return std::nullopt;
            }
            layer.types.push_back(std::move(type));
        }
        return layer;
    }
} // namespace assets
