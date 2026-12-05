// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/world_layout.hpp>

#include <cmath>
#include <set>

#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::json;

        constexpr std::string_view k_format = "alphaengine.world";
        constexpr std::int64_t k_version = 1;

        std::optional<core::math::vec3> read_vec3(const json& value)
        {
            if (!value.is_array() || value.size() != 3)
            {
                return std::nullopt;
            }
            float components[3]{};
            for (std::size_t index = 0; index < 3; ++index)
            {
                if (!value[index].is_number() || !std::isfinite(value[index].get<double>()))
                {
                    return std::nullopt;
                }
                components[index] = value[index].get<float>();
            }
            return core::math::vec3{components[0], components[1], components[2]};
        }

        json write_vec3(const core::math::vec3& value)
        {
            return json::array({value.x, value.y, value.z});
        }

        // The number @p key of @p object holds, @p fallback when it has none; nullopt when it is not a finite number.
        std::optional<double> number_or(const json& object, const char* key, double fallback)
        {
            const auto found = object.find(key);
            if (found == object.end())
            {
                return fallback;
            }
            if (!found->is_number() || !std::isfinite(found->get<double>()))
            {
                return std::nullopt;
            }
            return found->get<double>();
        }
    } // namespace

    std::optional<world_layout> parse_world_layout(std::string_view text, std::string* error)
    {
        auto fail = [error](std::string reason) -> std::optional<world_layout>
        {
            if (error != nullptr)
            {
                *error = std::move(reason);
            }
            return std::nullopt;
        };

        const json document = json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            return fail("not a JSON object");
        }
        const auto format = document.find("format");
        if (format == document.end() || !format->is_string() || format->get<std::string>() != k_format)
        {
            return fail("\"format\" is not \"alphaengine.world\"");
        }
        const auto version = document.find("version");
        if (version == document.end() || !version->is_number_integer() || version->get<std::int64_t>() < 1 ||
            version->get<std::int64_t>() > k_version)
        {
            return fail("\"version\" is missing or not one this build reads (1)");
        }

        world_layout layout;
        if (const auto level = document.find("persistent_level"); level != document.end())
        {
            if (!level->is_string())
            {
                return fail("\"persistent_level\" is not a string");
            }
            layout.persistent_level = level->get<std::string>();
        }
        const std::optional<double> cell_size = number_or(document, "cell_size", 0.0);
        if (!cell_size || *cell_size < 0.0)
        {
            return fail("\"cell_size\" is not a number of 0 or more");
        }
        layout.cell_size = static_cast<float>(*cell_size);

        if (const auto streaming = document.find("streaming"); streaming != document.end())
        {
            if (!streaming->is_object())
            {
                return fail("\"streaming\" is not an object");
            }
            const world_streaming_settings defaults;
            const std::optional<double> margin = number_or(*streaming, "unload_margin", defaults.unload_margin);
            const std::optional<double> budget = number_or(*streaming, "budget_ms", defaults.budget_ms);
            const std::optional<double> limit = number_or(*streaming, "max_loaded_cells", defaults.max_loaded_cells);
            if (!margin || *margin < 0.0 || !budget || *budget < 0.0 || !limit || *limit < 1.0)
            {
                return fail("\"streaming\" holds a margin or budget below 0, or a cell limit below 1");
            }
            layout.streaming.unload_margin = static_cast<float>(*margin);
            layout.streaming.budget_ms = static_cast<float>(*budget);
            layout.streaming.max_loaded_cells = static_cast<std::uint32_t>(*limit);
        }

        const auto cells = document.find("cells");
        if (cells == document.end() || !cells->is_array())
        {
            return fail("\"cells\" is missing or not an array");
        }
        std::set<std::string> names;
        for (const json& entry : *cells)
        {
            world_cell cell;
            const auto name = entry.find("name");
            const auto scene = entry.find("scene");
            if (!entry.is_object() || name == entry.end() || !name->is_string() || name->get<std::string>().empty() ||
                scene == entry.end() || !scene->is_string() || scene->get<std::string>().empty())
            {
                return fail("a cell has no name or no scene");
            }
            cell.name = name->get<std::string>();
            cell.scene = scene->get<std::string>();
            if (!names.insert(cell.name).second)
            {
                return fail("the cell name '" + cell.name + "' is used twice");
            }
            const auto bounds = entry.find("bounds");
            if (bounds == entry.end() || !bounds->is_object() || !bounds->contains("min") || !bounds->contains("max"))
            {
                return fail("the cell '" + cell.name + "' has no bounds");
            }
            const std::optional<core::math::vec3> min = read_vec3((*bounds)["min"]);
            const std::optional<core::math::vec3> max = read_vec3((*bounds)["max"]);
            if (!min || !max || min->x > max->x || min->y > max->y || min->z > max->z)
            {
                return fail("the cell '" + cell.name + "' has bounds that are not two points, minimum before maximum");
            }
            cell.min = *min;
            cell.max = *max;
            layout.cells.push_back(std::move(cell));
        }
        return layout;
    }

    std::string to_json(const world_layout& layout)
    {
        json document = json::object();
        document["format"] = k_format;
        document["version"] = k_version;
        if (!layout.persistent_level.empty())
        {
            document["persistent_level"] = layout.persistent_level;
        }
        if (layout.cell_size > 0.0f)
        {
            document["cell_size"] = layout.cell_size;
        }
        document["streaming"] = {{"unload_margin", layout.streaming.unload_margin},
                                 {"max_loaded_cells", layout.streaming.max_loaded_cells},
                                 {"budget_ms", layout.streaming.budget_ms}};
        json cells = json::array();
        for (const world_cell& cell : layout.cells)
        {
            cells.push_back({{"name", cell.name},
                             {"scene", cell.scene},
                             {"bounds", {{"min", write_vec3(cell.min)}, {"max", write_vec3(cell.max)}}}});
        }
        document["cells"] = std::move(cells);
        return document.dump(4) + "\n";
    }
} // namespace assets
