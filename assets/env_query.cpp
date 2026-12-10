// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/env_query.hpp>

#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/log.hpp>

namespace assets
{
    namespace
    {
        struct named_generator
        {
            std::string_view name;
            env_generator_type type;
        };

        constexpr std::array<named_generator, 5> k_generators = {{
            {"grid", env_generator_type::grid},
            {"rings", env_generator_type::rings},
            {"navmesh", env_generator_type::navmesh},
            {"nodes", env_generator_type::nodes},
            {"smart_objects", env_generator_type::smart_objects},
        }};

        struct named_test
        {
            std::string_view name;
            env_test_type type;
        };

        constexpr std::array<named_test, 5> k_tests = {{
            {"distance", env_test_type::distance},
            {"path", env_test_type::path},
            {"direction", env_test_type::direction},
            {"line_of_sight", env_test_type::line_of_sight},
            {"overlap", env_test_type::overlap},
        }};

        // Reads one query file, keeping where the error is and warning about
        // keys the format does not list.
        struct reader
        {
            std::string_view label;
            env_query query;
            std::string error;

            bool fail(std::string message)
            {
                error = std::move(message);
                return false;
            }

            void warn_unknown(const nlohmann::json& object,
                              std::initializer_list<std::string_view> known,
                              const std::string& where) const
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
                        LOG_WRN("%.*s: %s has the key '%s', which the format does not list",
                                static_cast<int>(label.size()),
                                label.data(),
                                where.c_str(),
                                key.c_str());
                    }
                }
            }

            static bool in_float_range(const nlohmann::json& json)
            {
                if (!json.is_number())
                {
                    return false;
                }
                const double number = json.get<double>();
                return std::isfinite(number) &&
                       std::fabs(number) <= static_cast<double>(std::numeric_limits<float>::max());
            }

            // Reads the number @p key of @p object into @p out when present;
            // an error when it is not a number a float holds at least
            // @p minimum (or above it, with @p exclusive).
            bool read_float(const nlohmann::json& object,
                            std::string_view key,
                            const std::string& where,
                            float& out,
                            float minimum = -std::numeric_limits<float>::max(),
                            bool exclusive = false)
            {
                const auto it = object.find(key);
                if (it == object.end())
                {
                    return true;
                }
                if (!in_float_range(*it))
                {
                    return fail(where + " '" + std::string{key} + "' is " + it->dump() + ", not a number");
                }
                const float value = static_cast<float>(it->get<double>());
                if (exclusive ? value <= minimum : value < minimum)
                {
                    return fail(where + " '" + std::string{key} + "' is " + it->dump() + ", not " +
                                (exclusive ? "above " : "at least ") + std::to_string(minimum));
                }
                out = value;
                return true;
            }

            bool read_int(const nlohmann::json& object,
                          std::string_view key,
                          const std::string& where,
                          int& out,
                          int minimum,
                          int maximum)
            {
                const auto it = object.find(key);
                if (it == object.end())
                {
                    return true;
                }
                if (!it->is_number_integer() || it->get<long long>() < minimum || it->get<long long>() > maximum)
                {
                    return fail(where + " '" + std::string{key} + "' is " + it->dump() + ", not a whole number from " +
                                std::to_string(minimum) + " to " + std::to_string(maximum));
                }
                out = it->get<int>();
                return true;
            }

            bool
            read_name(const nlohmann::json& object, std::string_view key, const std::string& where, std::string& out)
            {
                const auto it = object.find(key);
                if (it == object.end())
                {
                    return true;
                }
                if (!it->is_string() || it->get<std::string>().empty())
                {
                    return fail(where + " '" + std::string{key} + "' is " + it->dump() + ", not a name");
                }
                out = it->get<std::string>();
                return true;
            }

            bool read_generator(const nlohmann::json& json)
            {
                const std::string where = "the generator";
                if (!json.is_object())
                {
                    return fail(where + " is not an object");
                }
                const auto type = json.find("type");
                if (type == json.end() || !type->is_string())
                {
                    return fail(where + " has no 'type'");
                }
                const named_generator* found = nullptr;
                for (const named_generator& entry : k_generators)
                {
                    found = entry.name == type->get<std::string>() ? &entry : found;
                }
                if (found == nullptr)
                {
                    return fail(where + " has the type " + type->dump() + ", which the format does not list");
                }
                env_generator& out = query.generator;
                out.type = found->type;
                if (!read_name(json, "around", where, out.around))
                {
                    return false;
                }
                std::size_t candidates = 0;
                switch (out.type)
                {
                case env_generator_type::grid:
                {
                    warn_unknown(json, {"type", "around", "extent", "spacing", "project_to_navmesh"}, where);
                    if (!read_float(json, "extent", where, out.extent, 0.0f) ||
                        !read_float(json, "spacing", where, out.spacing, 0.0f, true))
                    {
                        return false;
                    }
                    const double across = std::floor(static_cast<double>(out.extent) / out.spacing) * 2.0 + 1.0;
                    candidates = across * across > static_cast<double>(max_env_query_candidates)
                                     ? max_env_query_candidates + 1
                                     : static_cast<std::size_t>(across * across);
                    break;
                }
                case env_generator_type::rings:
                    warn_unknown(
                        json, {"type", "around", "radius", "rings", "points_per_ring", "project_to_navmesh"}, where);
                    if (!read_float(json, "radius", where, out.radius, 0.0f, true) ||
                        !read_int(json, "rings", where, out.rings, 1, 1024) ||
                        !read_int(json, "points_per_ring", where, out.points_per_ring, 1, 4096))
                    {
                        return false;
                    }
                    candidates = static_cast<std::size_t>(out.rings) * static_cast<std::size_t>(out.points_per_ring);
                    break;
                case env_generator_type::navmesh:
                {
                    warn_unknown(json, {"type", "around", "radius", "count", "seed"}, where);
                    int seed = static_cast<int>(out.seed);
                    if (!read_float(json, "radius", where, out.radius, 0.0f, true) ||
                        !read_int(json, "count", where, out.count, 1, static_cast<int>(max_env_query_candidates)) ||
                        !read_int(json, "seed", where, seed, 0, std::numeric_limits<int>::max()))
                    {
                        return false;
                    }
                    out.seed = static_cast<std::uint32_t>(seed);
                    break;
                }
                case env_generator_type::nodes:
                    warn_unknown(json, {"type", "around", "component", "radius"}, where);
                    if (!read_float(json, "radius", where, out.radius, 0.0f))
                    {
                        return false;
                    }
                    if (!json.contains("component"))
                    {
                        return fail(where + " needs 'component', the name of a registered component");
                    }
                    if (!read_name(json, "component", where, out.component))
                    {
                        return false;
                    }
                    break;
                case env_generator_type::smart_objects:
                    warn_unknown(json, {"type", "around", "action", "tags", "radius"}, where);
                    if (!read_float(json, "radius", where, out.radius, 0.0f) ||
                        !read_name(json, "action", where, out.action))
                    {
                        return false;
                    }
                    if (const auto tags = json.find("tags"); tags != json.end())
                    {
                        if (!tags->is_string())
                        {
                            return fail(where + " 'tags' is not a string of comma-separated tags");
                        }
                        out.tags = tags->get<std::string>();
                    }
                    break;
                }
                if (candidates > max_env_query_candidates)
                {
                    return fail(where + " makes more than " + std::to_string(max_env_query_candidates) + " candidates");
                }
                if (const auto project = json.find("project_to_navmesh"); project != json.end())
                {
                    if (!project->is_boolean())
                    {
                        return fail(where + " 'project_to_navmesh' is not a boolean");
                    }
                    out.project_to_navmesh = project->get<bool>();
                }
                return true;
            }

            bool read_filter(const nlohmann::json& json, const std::string& where, env_test& test)
            {
                env_filter filter;
                if (is_boolean_test(test.type))
                {
                    if (!json.is_boolean())
                    {
                        return fail(where + " 'filter' is " + json.dump() + ", not the boolean a candidate keeps");
                    }
                    filter.expect = json.get<bool>();
                    test.filter = filter;
                    return true;
                }
                if (!json.is_object())
                {
                    return fail(where + " 'filter' is not an object of a 'min' and / or a 'max'");
                }
                warn_unknown(json, {"min", "max"}, where + " filter");
                for (const char* key : {"min", "max"})
                {
                    float value = 0.0f;
                    if (json.contains(key))
                    {
                        if (!read_float(json, key, where + " filter", value))
                        {
                            return false;
                        }
                        (std::string_view{key} == "min" ? filter.min : filter.max) = value;
                    }
                }
                if (!filter.min.has_value() && !filter.max.has_value())
                {
                    return fail(where + " 'filter' has neither a 'min' nor a 'max'");
                }
                test.filter = filter;
                return true;
            }

            bool read_score(const nlohmann::json& json, const std::string& where, env_test& test)
            {
                if (!json.is_object())
                {
                    return fail(where + " 'score' is not an object");
                }
                const std::string here = where + " score";
                warn_unknown(json, {"weight", "prefer", "normalize", "min", "max"}, here);
                env_score score;
                if (!read_float(json, "weight", here, score.weight))
                {
                    return false;
                }
                if (const auto prefer = json.find("prefer"); prefer != json.end())
                {
                    if (!prefer->is_string() || (*prefer != "high" && *prefer != "low"))
                    {
                        return fail(here + " 'prefer' is " + prefer->dump() + ", not \"high\" or \"low\"");
                    }
                    score.prefer_low = *prefer == "low";
                }
                if (const auto normalize = json.find("normalize"); normalize != json.end())
                {
                    if (!normalize->is_string() || (*normalize != "range" && *normalize != "fixed"))
                    {
                        return fail(here + " 'normalize' is " + normalize->dump() + ", not \"range\" or \"fixed\"");
                    }
                    score.normalization = *normalize == "fixed" ? env_normalization::fixed : env_normalization::range;
                }
                if (score.normalization == env_normalization::fixed)
                {
                    if (!json.contains("min") || !json.contains("max"))
                    {
                        return fail(here + " normalizes \"fixed\" and needs a 'min' and a 'max'");
                    }
                    if (!read_float(json, "min", here, score.min) || !read_float(json, "max", here, score.max))
                    {
                        return false;
                    }
                    if (!(score.max > score.min))
                    {
                        return fail(here + " 'max' is not above its 'min'");
                    }
                }
                test.score = score;
                return true;
            }

            bool read_test(const nlohmann::json& json, std::size_t index)
            {
                const std::string where = "test " + std::to_string(index + 1);
                if (!json.is_object())
                {
                    return fail(where + " is not an object");
                }
                const auto type = json.find("type");
                if (type == json.end() || !type->is_string())
                {
                    return fail(where + " has no 'type'");
                }
                const named_test* found = nullptr;
                for (const named_test& entry : k_tests)
                {
                    found = entry.name == type->get<std::string>() ? &entry : found;
                }
                if (found == nullptr)
                {
                    return fail(where + " has the type " + type->dump() + ", which the format does not list");
                }
                const std::string here = where + " (" + std::string{found->name} + ")";
                env_test test;
                test.type = found->type;
                bool read = true;
                switch (test.type)
                {
                case env_test_type::distance:
                    warn_unknown(json, {"type", "to", "filter", "score"}, here);
                    read = read_name(json, "to", here, test.context);
                    break;
                case env_test_type::path:
                    warn_unknown(json, {"type", "from", "tolerance", "filter", "score"}, here);
                    read = read_name(json, "from", here, test.context) &&
                           read_float(json, "tolerance", here, test.radius, 0.0f, true);
                    break;
                case env_test_type::direction:
                    warn_unknown(json, {"type", "from", "toward", "filter", "score"}, here);
                    read = read_name(json, "from", here, test.context) && read_name(json, "toward", here, test.toward);
                    break;
                case env_test_type::line_of_sight:
                    warn_unknown(json, {"type", "from", "height", "target_height", "filter", "score"}, here);
                    read = read_name(json, "from", here, test.context) &&
                           read_float(json, "height", here, test.height) &&
                           read_float(json, "target_height", here, test.target_height);
                    break;
                case env_test_type::overlap:
                    test.height = 1.0f;
                    warn_unknown(json, {"type", "radius", "height", "filter", "score"}, here);
                    read = read_float(json, "radius", here, test.radius, 0.0f, true) &&
                           read_float(json, "height", here, test.height);
                    break;
                }
                if (!read)
                {
                    return false;
                }
                if (const auto filter = json.find("filter"); filter != json.end() && !read_filter(*filter, here, test))
                {
                    return false;
                }
                if (const auto score = json.find("score"); score != json.end() && !read_score(*score, here, test))
                {
                    return false;
                }
                if (!test.filter.has_value() && !test.score.has_value())
                {
                    return fail(here + " has neither a 'filter' nor a 'score'");
                }
                query.tests.push_back(std::move(test));
                return true;
            }
        };
    } // namespace

    std::string_view env_test_type_name(env_test_type type) noexcept
    {
        for (const named_test& entry : k_tests)
        {
            if (entry.type == type)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::string_view env_generator_type_name(env_generator_type type) noexcept
    {
        for (const named_generator& entry : k_generators)
        {
            if (entry.type == type)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::optional<env_query> parse_env_query(std::string_view text, std::string_view label, std::string* error)
    {
        reader read{label, {}, {}};
        const auto failed = [&]() -> std::optional<env_query>
        {
            if (error != nullptr)
            {
                *error = std::move(read.error);
            }
            return std::nullopt;
        };
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            read.error = "not a JSON object";
            return failed();
        }
        read.warn_unknown(document, {"format", "version", "generator", "tests", "result", "max_results"}, "the file");
        const auto format = document.find("format");
        if (format == document.end() || !format->is_string() || format->get<std::string>() != env_query_format)
        {
            read.error = "its 'format' is not \"" + std::string{env_query_format} + "\"";
            return failed();
        }
        const auto version = document.find("version");
        if (version == document.end() || !version->is_number_integer() ||
            version->get<long long>() != env_query_version)
        {
            read.error = "its 'version' is not " + std::to_string(env_query_version);
            return failed();
        }
        const auto generator = document.find("generator");
        if (generator == document.end())
        {
            read.error = "it has no 'generator'";
            return failed();
        }
        if (!read.read_generator(*generator))
        {
            return failed();
        }
        if (const auto tests = document.find("tests"); tests != document.end())
        {
            if (!tests->is_array())
            {
                read.error = "its 'tests' is not an array";
                return failed();
            }
            if (tests->size() > max_env_query_tests)
            {
                read.error = "it has more than " + std::to_string(max_env_query_tests) + " tests";
                return failed();
            }
            for (std::size_t i = 0; i < tests->size(); ++i)
            {
                if (!read.read_test((*tests)[i], i))
                {
                    return failed();
                }
            }
        }
        if (const auto result = document.find("result"); result != document.end())
        {
            if (!result->is_string() || (*result != "best" && *result != "sorted"))
            {
                read.error = "its 'result' is " + result->dump() + ", not \"best\" or \"sorted\"";
                return failed();
            }
            read.query.sorted = *result == "sorted";
        }
        if (const auto most = document.find("max_results"); most != document.end())
        {
            if (!most->is_number_integer() || most->get<long long>() < 0 ||
                most->get<long long>() > static_cast<long long>(max_env_query_candidates))
            {
                read.error = "its 'max_results' is " + most->dump() + ", not a whole number from 0 to " +
                             std::to_string(max_env_query_candidates);
                return failed();
            }
            read.query.max_results = most->get<std::size_t>();
        }
        return std::move(read.query);
    }
} // namespace assets
