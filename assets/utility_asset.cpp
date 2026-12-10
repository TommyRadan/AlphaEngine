// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/utility_asset.hpp>

#include <algorithm>
#include <initializer_list>
#include <set>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/log.hpp>

namespace assets
{
    namespace
    {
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

        // The behaviour tree file @p document, a utility file, reads as; empty with @p error set when it cannot.
        nlohmann::json as_behavior_tree(const nlohmann::json& document, std::string_view label, std::string& error)
        {
            warn_unknown(
                document, {"format", "version", "blackboard", "hysteresis", "cooldown", "options"}, "the file", label);
            const auto format = document.find("format");
            if (format == document.end() || !format->is_string() || format->get<std::string>() != utility_format)
            {
                error = "its 'format' is not \"" + std::string{utility_format} + "\"";
                return {};
            }
            const auto version = document.find("version");
            if (version == document.end() || !version->is_number_integer() ||
                version->get<long long>() != utility_version)
            {
                error = "its 'version' is not " + std::to_string(utility_version);
                return {};
            }
            const auto options = document.find("options");
            if (options == document.end() || !options->is_array() || options->empty() ||
                options->size() > max_utility_options)
            {
                error = "it needs 'options', an array of 1 to " + std::to_string(max_utility_options) + " options";
                return {};
            }

            nlohmann::json root = nlohmann::json::object();
            root["type"] = "utility_selector";
            for (const char* key : {"hysteresis", "cooldown"})
            {
                if (const auto it = document.find(key); it != document.end())
                {
                    root[key] = *it;
                }
            }
            nlohmann::json children = nlohmann::json::array();
            std::set<std::string, std::less<>> names;
            for (std::size_t i = 0; i < options->size(); ++i)
            {
                const nlohmann::json& option = (*options)[i];
                const std::string where = "option " + std::to_string(i + 1);
                if (!option.is_object())
                {
                    error = where + " is not an object";
                    return {};
                }
                warn_unknown(option, {"name", "action", "weight", "considerations"}, where, label);
                const auto name = option.find("name");
                if (name == option.end() || !name->is_string() || name->get<std::string>().empty())
                {
                    error = where + " needs a 'name'";
                    return {};
                }
                if (!names.insert(name->get<std::string>()).second)
                {
                    error = where + " is named '" + name->get<std::string>() + "', as another option is";
                    return {};
                }
                const auto action = option.find("action");
                if (action == option.end() || !action->is_object())
                {
                    error = where + " ('" + name->get<std::string>() + "') needs 'action', a task or a script leaf";
                    return {};
                }
                nlohmann::json leaf = *action;
                if (leaf.contains("type") || leaf.contains("name") || leaf.contains("utility"))
                {
                    error = where + " ('" + name->get<std::string>() +
                            "') 'action' names its own 'type', 'name' or 'utility', which an option gives it";
                    return {};
                }
                leaf["type"] = "task";
                leaf["name"] = *name;
                nlohmann::json utility = nlohmann::json::object();
                for (const char* key : {"weight", "considerations"})
                {
                    if (const auto it = option.find(key); it != option.end())
                    {
                        utility[key] = *it;
                    }
                }
                leaf["utility"] = std::move(utility);
                children.push_back(std::move(leaf));
            }
            root["children"] = std::move(children);

            nlohmann::json tree = nlohmann::json::object();
            tree["format"] = behavior_tree_format;
            tree["version"] = behavior_tree_version;
            if (const auto blackboard = document.find("blackboard"); blackboard != document.end())
            {
                tree["blackboard"] = *blackboard;
            }
            tree["root"] = std::move(root);
            return tree;
        }
    } // namespace

    std::optional<behavior_tree> parse_utility_asset(std::string_view text, std::string_view label, std::string* error)
    {
        std::string problem;
        const auto failed = [&]() -> std::optional<behavior_tree>
        {
            if (error != nullptr)
            {
                *error = std::move(problem);
            }
            return std::nullopt;
        };
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            problem = "not a JSON object";
            return failed();
        }
        const nlohmann::json tree = as_behavior_tree(document, label, problem);
        if (tree.is_null())
        {
            return failed();
        }
        std::optional<behavior_tree> read = parse_behavior_tree(tree.dump(), label, &problem);
        if (!read.has_value())
        {
            return failed();
        }
        return read;
    }

    bool is_utility_asset_path(std::string_view path) noexcept
    {
        return path.size() >= utility_extension.size() &&
               path.substr(path.size() - utility_extension.size()) == utility_extension;
    }
} // namespace assets
