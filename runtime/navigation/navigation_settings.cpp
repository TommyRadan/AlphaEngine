// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "navigation"

#include <runtime/navigation/navigation_settings.hpp>

#include <set>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/log.hpp>
#include <core/settings_registry.hpp>

namespace runtime::navigation
{
    namespace
    {
        // The most flags a polygon carries: Detour's 16 bits.
        constexpr std::size_t k_max_flags = 16;

        // A list of names, or std::nullopt (with a warning) when @p value is not one.
        std::optional<std::vector<std::string>> read_names(const nlohmann::json& value, const std::string& where)
        {
            if (!value.is_array())
            {
                LOG_WRN("settings: %s must be an array of names; ignoring it", where.c_str());
                return std::nullopt;
            }
            std::vector<std::string> names;
            for (const nlohmann::json& entry : value)
            {
                if (!entry.is_string())
                {
                    LOG_WRN("settings: %s has an entry that is not a name; ignoring it", where.c_str());
                    return std::nullopt;
                }
                names.push_back(entry.get<std::string>());
            }
            return names;
        }

        std::optional<float> read_number(const nlohmann::json& entry, const char* key, const std::string& where)
        {
            const auto found = entry.find(key);
            if (found == entry.end())
            {
                return std::nullopt;
            }
            if (!found->is_number())
            {
                LOG_WRN("settings: %s.%s must be a number; ignoring it", where.c_str(), key);
                return std::nullopt;
            }
            return found->get<float>();
        }

        void read_areas(navigation_settings& out, const nlohmann::json& value)
        {
            if (!value.is_array())
            {
                LOG_WRN("settings: navigation.areas must be an array of areas; ignoring it");
                return;
            }
            std::vector<area_type> areas;
            for (std::size_t index = 0; index < value.size(); ++index)
            {
                const nlohmann::json& entry = value[index];
                const std::string where = "navigation.areas[" + std::to_string(index) + "]";
                if (!entry.is_object() || !entry.contains("name") || !entry["name"].is_string())
                {
                    LOG_WRN("settings: %s must be an object with a name; ignoring navigation.areas", where.c_str());
                    return;
                }
                area_type area;
                area.name = entry["name"].get<std::string>();
                area.cost = read_number(entry, "cost", where).value_or(1.0f);
                if (const auto flags = entry.find("flags"); flags != entry.end())
                {
                    area.flags = read_names(*flags, where + ".flags").value_or(std::vector<std::string>{});
                }
                areas.push_back(std::move(area));
            }
            out.areas = std::move(areas);
        }

        void read_agent_types(navigation_settings& out, const nlohmann::json& value)
        {
            if (!value.is_array())
            {
                LOG_WRN("settings: navigation.agent_types must be an array of agent types; ignoring it");
                return;
            }
            std::vector<agent_type> types;
            for (std::size_t index = 0; index < value.size(); ++index)
            {
                const nlohmann::json& entry = value[index];
                const std::string where = "navigation.agent_types[" + std::to_string(index) + "]";
                if (!entry.is_object() || !entry.contains("name") || !entry["name"].is_string() ||
                    entry["name"].get<std::string>().empty())
                {
                    LOG_WRN("settings: %s must be an object with a name; ignoring navigation.agent_types",
                            where.c_str());
                    return;
                }
                agent_type type;
                type.name = entry["name"].get<std::string>();
                type.radius = read_number(entry, "radius", where);
                type.height = read_number(entry, "height", where);
                type.max_climb = read_number(entry, "max_climb", where);
                type.max_slope = read_number(entry, "max_slope", where);
                if (const auto include = entry.find("include"); include != entry.end())
                {
                    type.include = read_names(*include, where + ".include").value_or(std::vector<std::string>{});
                }
                if (const auto exclude = entry.find("exclude"); exclude != entry.end())
                {
                    type.exclude = read_names(*exclude, where + ".exclude").value_or(std::vector<std::string>{});
                }
                types.push_back(std::move(type));
            }
            out.agent_types = std::move(types);
        }

        void note(std::vector<std::string>* problems, std::string text)
        {
            if (problems != nullptr)
            {
                problems->push_back(std::move(text));
            }
        }
    } // namespace

    area_table::area_table()
    {
        costs.fill(1.0f);
    }

    std::optional<std::uint8_t> area_table::find_area(std::string_view name) const
    {
        if (name.empty() || name == "default")
        {
            return assets::navmesh::default_area;
        }
        for (std::size_t index = 0; index < area_names.size(); ++index)
        {
            if (area_names[index] == name)
            {
                return static_cast<std::uint8_t>(index + 1);
            }
        }
        return std::nullopt;
    }

    std::optional<std::uint16_t> area_table::find_flag(std::string_view name) const
    {
        for (std::size_t bit = 0; bit < flag_names.size(); ++bit)
        {
            if (flag_names[bit] == name)
            {
                return static_cast<std::uint16_t>(1U << bit);
            }
        }
        return std::nullopt;
    }

    std::uint16_t area_table::flags_of(const std::vector<std::string>& names, std::vector<std::string>* unknown) const
    {
        std::uint16_t bits = 0;
        for (const std::string& name : names)
        {
            if (const std::optional<std::uint16_t> bit = find_flag(name))
            {
                bits = static_cast<std::uint16_t>(bits | *bit);
            }
            else if (unknown != nullptr)
            {
                unknown->push_back(name);
            }
        }
        return bits;
    }

    void register_settings(core::settings_registry& registry, navigation_settings& out)
    {
        core::typed_section<navigation_settings> section = core::add_typed_section(registry, "navigation", out);
        section.set_custom_json(
            [](navigation_settings& settings, std::string_view key, const nlohmann::json& value)
            {
                if (key == "flags")
                {
                    if (std::optional<std::vector<std::string>> names = read_names(value, "navigation.flags"))
                    {
                        settings.flags = std::move(*names);
                    }
                }
                else if (key == "areas")
                {
                    read_areas(settings, value);
                }
                else if (key == "agent_types")
                {
                    read_agent_types(settings, value);
                }
                else
                {
                    LOG_WRN("settings: ignoring unknown key 'navigation.%s'", std::string{key}.c_str());
                }
            });
        section.set_log_resolved(
            [](const navigation_settings& settings)
            {
                LOG_INF("Navigation settings resolved: flags=%zu areas=%zu agent_types=%zu",
                        settings.flags.size(),
                        settings.areas.size(),
                        settings.agent_types.size());
            });
    }

    area_table resolve_areas(const navigation_settings& settings, std::vector<std::string>* problems)
    {
        area_table table;
        for (const std::string& name : settings.flags)
        {
            if (table.find_flag(name).has_value())
            {
                note(problems, "navigation.flags names '" + name + "' twice; it is left out");
                continue;
            }
            if (table.flag_names.size() >= k_max_flags)
            {
                note(problems, "navigation.flags names more than 16 flags; '" + name + "' is left out");
                continue;
            }
            table.flag_names.push_back(name);
        }
        std::set<std::string> named;
        for (const area_type& area : settings.areas)
        {
            if (area.name.empty() || area.name == "default" || !named.insert(area.name).second)
            {
                note(problems, "navigation.areas names '" + area.name + "' twice or reserved; it is left out");
                continue;
            }
            if (table.area_names.size() >= assets::navmesh::max_named_area)
            {
                note(problems, "navigation.areas names more than 62 areas; '" + area.name + "' is left out");
                continue;
            }
            table.area_names.push_back(area.name);
            const std::size_t id = table.area_names.size();
            table.costs[id] = area.cost > 0.0f ? area.cost : 1.0f;
            if (!(area.cost > 0.0f))
            {
                note(problems, "navigation.areas." + area.name + " has a cost that is not above 0; it costs 1");
            }
            if (!area.flags.empty())
            {
                std::vector<std::string> unknown;
                table.flags[id] = table.flags_of(area.flags, &unknown);
                for (const std::string& flag : unknown)
                {
                    note(problems,
                         "navigation.areas." + area.name + " names the flag '" + flag + "', which no flag is");
                }
            }
        }
        return table;
    }
} // namespace runtime::navigation
