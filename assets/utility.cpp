// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/utility.hpp>
#include <assets/utility_json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/log.hpp>

namespace assets
{
    namespace
    {
        struct named_input
        {
            std::string_view name;
            utility_input input;
        };

        constexpr std::array<named_input, 4> k_inputs = {{
            {"blackboard", utility_input::blackboard},
            {"distance", utility_input::distance},
            {"perception", utility_input::perception},
            {"function", utility_input::function},
        }};

        // Whether @p json is a number a float holds (finite, within its range).
        bool in_float_range(const nlohmann::json& json)
        {
            if (!json.is_number())
            {
                return false;
            }
            const double number = json.get<double>();
            return std::isfinite(number) && std::fabs(number) <= static_cast<double>(std::numeric_limits<float>::max());
        }

        void warn_unknown(const nlohmann::json& object,
                          std::initializer_list<std::string_view> known,
                          const std::string& where,
                          std::string_view label)
        {
            for (const auto& [key, value] : object.items())
            {
                if (std::find(known.begin(), known.end(), key) == known.end())
                {
                    LOG_WRN("%.*s: %s has the key '%s', which the format does not list",
                            static_cast<int>(label.size()),
                            label.data(),
                            where.c_str(),
                            key.c_str());
                }
            }
        }

        bool read_curve(const nlohmann::json& json, const std::string& where, utility_curve& out, std::string& error)
        {
            if (json.is_string())
            {
                const std::optional<core::math::easing> ease = core::math::easing_from_name(json.get<std::string>());
                if (!ease.has_value())
                {
                    error = where + " names the easing '" + json.get<std::string>() + "', which there is none of";
                    return false;
                }
                out.ease = *ease;
                return true;
            }
            if (!json.is_array() || json.size() < 2 || json.size() > max_utility_curve_points)
            {
                error = where + " is neither an easing's name nor an array of 2 to " +
                        std::to_string(max_utility_curve_points) + " [x, y] points";
                return false;
            }
            for (std::size_t i = 0; i < json.size(); ++i)
            {
                const nlohmann::json& point = json[i];
                if (!point.is_array() || point.size() != 2 || !in_float_range(point[0]) || !in_float_range(point[1]))
                {
                    error = where + " point " + std::to_string(i + 1) + " is not an [x, y] pair of numbers";
                    return false;
                }
                core::math::keyframe<float> key;
                key.time = static_cast<float>(point[0].get<double>());
                key.value = static_cast<float>(point[1].get<double>());
                if (!out.keyed.keys.empty() && key.time <= out.keyed.keys.back().time)
                {
                    error = where + " point " + std::to_string(i + 1) + " does not come after the one before it";
                    return false;
                }
                out.keyed.keys.push_back(key);
            }
            out.keyed.mode = core::math::interpolation::linear;
            return true;
        }

        bool read_consideration(const nlohmann::json& json,
                                const std::string& where,
                                std::string_view label,
                                utility_consideration& out,
                                std::string& error)
        {
            if (!json.is_object())
            {
                error = where + " is not an object";
                return false;
            }
            warn_unknown(json, {"name", "input", "key", "range", "invert", "curve"}, where, label);
            if (const auto name = json.find("name"); name != json.end())
            {
                if (!name->is_string())
                {
                    error = where + " 'name' is not a string";
                    return false;
                }
                out.name = name->get<std::string>();
            }
            const std::string here = out.name.empty() ? where : where + " ('" + out.name + "')";
            const auto input = json.find("input");
            const std::optional<utility_input> kind = input != json.end() && input->is_string()
                                                          ? utility_input_from_name(input->get<std::string>())
                                                          : std::nullopt;
            if (!kind.has_value())
            {
                error = here + " needs 'input', one of \"blackboard\", \"distance\", \"perception\" and \"function\"";
                return false;
            }
            out.input = *kind;
            const auto key = json.find("key");
            if (key == json.end() || !key->is_string() || key->get<std::string>().empty())
            {
                error = here + " needs 'key', the name of what it reads";
                return false;
            }
            out.key = key->get<std::string>();
            if (const auto range = json.find("range"); range != json.end())
            {
                if (!range->is_array() || range->size() != 2 || !in_float_range((*range)[0]) ||
                    !in_float_range((*range)[1]) || (*range)[0].get<double>() == (*range)[1].get<double>())
                {
                    error = here + " 'range' is not [min, max], two different numbers";
                    return false;
                }
                out.range_min = static_cast<float>((*range)[0].get<double>());
                out.range_max = static_cast<float>((*range)[1].get<double>());
            }
            if (const auto invert = json.find("invert"); invert != json.end())
            {
                if (!invert->is_boolean())
                {
                    error = here + " 'invert' is not a boolean";
                    return false;
                }
                out.invert = invert->get<bool>();
            }
            if (const auto curve = json.find("curve"); curve != json.end())
            {
                return read_curve(*curve, here + " 'curve'", out.curve, error);
            }
            return true;
        }
    } // namespace

    std::string_view utility_input_name(utility_input input) noexcept
    {
        for (const named_input& entry : k_inputs)
        {
            if (entry.input == input)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::optional<utility_input> utility_input_from_name(std::string_view name) noexcept
    {
        for (const named_input& entry : k_inputs)
        {
            if (entry.name == name)
            {
                return entry.input;
            }
        }
        return std::nullopt;
    }

    float evaluate_utility_curve(const utility_curve& curve, float x) noexcept
    {
        const float t = std::clamp(std::isfinite(x) ? x : 0.0f, 0.0f, 1.0f);
        const float y = curve.keyed.empty() ? core::math::ease(curve.ease, t) : curve.keyed.sample(t);
        return std::clamp(std::isfinite(y) ? y : 0.0f, 0.0f, 1.0f);
    }

    float normalize_utility_input(const utility_consideration& consideration, double value) noexcept
    {
        const double span = static_cast<double>(consideration.range_max) - static_cast<double>(consideration.range_min);
        double t =
            span != 0.0 && std::isfinite(value) ? (value - static_cast<double>(consideration.range_min)) / span : 0.0;
        t = std::clamp(t, 0.0, 1.0);
        return static_cast<float>(consideration.invert ? 1.0 - t : t);
    }

    float respond(const utility_consideration& consideration, double value) noexcept
    {
        return evaluate_utility_curve(consideration.curve, normalize_utility_input(consideration, value));
    }

    float combine_utility_scores(std::span<const float> answers, float weight) noexcept
    {
        const float scaled_weight = std::max(weight, 0.0f);
        if (answers.empty())
        {
            return scaled_weight;
        }
        const float modification = 1.0f - 1.0f / static_cast<float>(answers.size());
        float score = 1.0f;
        for (const float raw : answers)
        {
            const float answer = std::clamp(std::isfinite(raw) ? raw : 0.0f, 0.0f, 1.0f);
            const float make_up = (1.0f - answer) * modification;
            score *= answer + make_up * answer;
        }
        return score * scaled_weight;
    }

    bool read_utility_option(const nlohmann::json& json,
                             const std::string& where,
                             std::string_view label,
                             utility_option& out,
                             std::string& error)
    {
        if (!json.is_object())
        {
            error = where + " is not an object";
            return false;
        }
        warn_unknown(json, {"weight", "considerations"}, where, label);
        out.present = true;
        if (const auto weight = json.find("weight"); weight != json.end())
        {
            if (!in_float_range(*weight) || weight->get<double>() < 0.0)
            {
                error = where + " 'weight' is not a number 0 or more";
                return false;
            }
            out.weight = static_cast<float>(weight->get<double>());
        }
        if (const auto considerations = json.find("considerations"); considerations != json.end())
        {
            if (!considerations->is_array() || considerations->size() > max_utility_considerations)
            {
                error = where + " 'considerations' is not an array of at most " +
                        std::to_string(max_utility_considerations) + " considerations";
                return false;
            }
            for (std::size_t i = 0; i < considerations->size(); ++i)
            {
                utility_consideration consideration;
                if (!read_consideration((*considerations)[i],
                                        where + " consideration " + std::to_string(i + 1),
                                        label,
                                        consideration,
                                        error))
                {
                    return false;
                }
                out.considerations.push_back(std::move(consideration));
            }
        }
        return true;
    }
} // namespace assets
