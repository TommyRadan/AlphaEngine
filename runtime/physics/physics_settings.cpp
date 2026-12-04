// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "physics"

#include <runtime/physics/physics_settings.hpp>

#include <cstdint>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/log.hpp>
#include <core/settings_registry.hpp>

namespace runtime::physics
{
    namespace
    {
        // A layer as an entry names it: its name, or its number as text.
        std::optional<std::string> layer_reference(const nlohmann::json& value)
        {
            if (value.is_string())
            {
                return value.get<std::string>();
            }
            if (value.is_number_unsigned())
            {
                return std::to_string(value.get<std::uint64_t>());
            }
            return std::nullopt;
        }

        void read_layers(physics_settings& out, const nlohmann::json& value)
        {
            if (!value.is_array())
            {
                LOG_WRN("settings: physics.layers must be an array of names; ignoring it");
                return;
            }
            std::vector<std::string> names;
            for (const nlohmann::json& entry : value)
            {
                if (!entry.is_string())
                {
                    LOG_WRN("settings: physics.layers has an entry that is not a name; ignoring physics.layers");
                    return;
                }
                names.push_back(entry.get<std::string>());
            }
            out.layers = std::move(names);
        }

        void read_matrix(physics_settings& out, const nlohmann::json& value)
        {
            if (!value.is_object())
            {
                LOG_WRN("settings: physics.collision_matrix must be a JSON object; ignoring it");
                return;
            }
            for (const auto& row : value.items())
            {
                if (!row.value().is_array())
                {
                    LOG_WRN("settings: physics.collision_matrix.%s must be an array of layers; ignoring it",
                            row.key().c_str());
                    continue;
                }
                std::vector<std::string> partners;
                bool valid = true;
                for (const nlohmann::json& entry : row.value())
                {
                    std::optional<std::string> partner = layer_reference(entry);
                    if (!partner.has_value())
                    {
                        LOG_WRN("settings: physics.collision_matrix.%s has an entry that is not a layer; ignoring it",
                                row.key().c_str());
                        valid = false;
                        break;
                    }
                    partners.push_back(std::move(*partner));
                }
                if (valid)
                {
                    out.collision_matrix[row.key()] = std::move(partners);
                }
            }
        }

        void note(std::vector<std::string>* problems, std::string text)
        {
            if (problems != nullptr)
            {
                problems->push_back(std::move(text));
            }
        }
    } // namespace

    void register_settings(core::settings_registry& registry, physics_settings& out)
    {
        core::typed_section<physics_settings> section = core::add_typed_section(registry, "physics", out);
        section.set_custom_json(
            [](physics_settings& settings, std::string_view key, const nlohmann::json& value)
            {
                if (key == "layers")
                {
                    read_layers(settings, value);
                }
                else if (key == "collision_matrix")
                {
                    read_matrix(settings, value);
                }
                else
                {
                    LOG_WRN("settings: ignoring unknown key 'physics.%s'", std::string{key}.c_str());
                }
            });
        section.set_log_resolved(
            [](const physics_settings& settings)
            {
                std::string names;
                for (const std::string& name : settings.layers)
                {
                    names += names.empty() ? name : ", " + name;
                }
                LOG_INF("Physics settings resolved: layers=[%s] collision_matrix entries=%zu",
                        names.c_str(),
                        settings.collision_matrix.size());
            });
    }

    collision_layers resolve_collision_layers(const physics_settings& settings, std::vector<std::string>* problems)
    {
        collision_layers layers;
        std::set<std::string> named;
        for (std::size_t index = 0; index < settings.layers.size(); ++index)
        {
            const std::string& name = settings.layers[index];
            if (index >= collision_layers::count)
            {
                note(problems, "physics.layers names more than 32 layers; '" + name + "' is left out");
                continue;
            }
            if (!name.empty() && !named.insert(name).second)
            {
                note(problems,
                     "physics.layers names '" + name + "' twice; layer " + std::to_string(index) + " is left unnamed");
                continue;
            }
            layers.set_name(static_cast<std::uint32_t>(index), name);
        }
        for (const auto& [row, partners] : settings.collision_matrix)
        {
            const std::optional<std::uint32_t> layer = layers.find(row);
            if (!layer.has_value())
            {
                note(problems, "physics.collision_matrix names '" + row + "', which is no layer; the entry is ignored");
                continue;
            }
            std::uint32_t mask = 0;
            for (const std::string& partner : partners)
            {
                const std::optional<std::uint32_t> other = layers.find(partner);
                if (!other.has_value())
                {
                    std::string problem = "physics.collision_matrix.";
                    problem += row;
                    problem += " names '";
                    problem += partner;
                    problem += "', which is no layer; it is ignored";
                    note(problems, std::move(problem));
                    continue;
                }
                mask |= std::uint32_t{1} << *other;
            }
            for (std::uint32_t other = 0; other < collision_layers::count; ++other)
            {
                if ((mask & (std::uint32_t{1} << other)) == 0)
                {
                    layers.set_collides(*layer, other, false);
                }
            }
        }
        return layers;
    }
} // namespace runtime::physics
