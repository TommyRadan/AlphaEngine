// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/world_layout.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::json;

        constexpr std::string_view k_format = "alphaengine.world";
        constexpr std::int64_t k_version = 2;

        std::optional<core::math::dvec3> read_dvec3(const json& value)
        {
            if (!value.is_array() || value.size() != 3)
            {
                return std::nullopt;
            }
            double components[3]{};
            for (std::size_t index = 0; index < 3; ++index)
            {
                if (!value[index].is_number() || !std::isfinite(value[index].get<double>()))
                {
                    return std::nullopt;
                }
                components[index] = value[index].get<double>();
            }
            return core::math::dvec3{components[0], components[1], components[2]};
        }

        json write_dvec3(const core::math::dvec3& value)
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
            return fail("\"version\" is missing or not one this build reads (1 or 2)");
        }
        const std::int64_t read_version = version->get<std::int64_t>();
        constexpr double most = std::numeric_limits<std::uint32_t>::max();

        world_layout layout;
        if (const auto level = document.find("persistent_level"); level != document.end())
        {
            if (!level->is_string())
            {
                return fail("\"persistent_level\" is not a string");
            }
            layout.persistent_level = level->get<std::string>();
        }
        if (const auto objects = document.find("objects"); objects != document.end())
        {
            if (read_version < 2 || !objects->is_string() || objects->get<std::string>().empty())
            {
                return fail("\"objects\" is not a scene file's path of a world of version 2");
            }
            layout.objects = objects->get<std::string>();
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
            const std::optional<double> hlod_distance = number_or(*streaming, "hlod_distance", defaults.hlod_distance);
            const std::optional<double> hlod_limit =
                number_or(*streaming, "max_loaded_hlods", defaults.max_loaded_hlods);
            const std::optional<double> camera_radius = number_or(*streaming, "camera_radius", 0.0);
            const std::optional<double> camera_activation =
                number_or(*streaming, "camera_activation_radius", defaults.camera_activation_radius);
            const std::optional<double> camera_priority = number_or(*streaming, "camera_priority", 0.0);
            constexpr double lowest = std::numeric_limits<std::int32_t>::min();
            constexpr double highest = std::numeric_limits<std::int32_t>::max();
            if (!camera_radius || *camera_radius < 0.0 || !camera_activation || !camera_priority ||
                *camera_priority < lowest || *camera_priority > highest ||
                *camera_priority != std::floor(*camera_priority))
            {
                return fail("\"streaming\" holds a camera radius below 0, or a camera priority that is not a whole "
                            "number");
            }
            layout.streaming.camera_radius = static_cast<float>(*camera_radius);
            layout.streaming.camera_activation_radius = static_cast<float>(*camera_activation);
            layout.streaming.camera_priority = static_cast<std::int32_t>(*camera_priority);
            if (!margin || *margin < 0.0 || !budget || *budget < 0.0 || !limit || *limit < 1.0 || *limit > most ||
                !hlod_distance || *hlod_distance < 0.0 || !hlod_limit || *hlod_limit < 1.0 || *hlod_limit > most)
            {
                return fail("\"streaming\" holds a margin, budget or HLOD distance below 0, or a cell or HLOD limit "
                            "out of range");
            }
            if (const auto levels = streaming->find("hlod_levels"); levels != streaming->end())
            {
                if (!levels->is_array())
                {
                    return fail("\"hlod_levels\" is not an array of distances");
                }
                double floor = *hlod_distance;
                for (const json& level : *levels)
                {
                    if (!level.is_number() || !(*hlod_distance > 0.0) || !(level.get<double>() > floor))
                    {
                        return fail("\"hlod_levels\" holds a distance that is not farther than the level before (the "
                                    "first beyond \"hlod_distance\", which must be given)");
                    }
                    floor = level.get<double>();
                    layout.streaming.hlod_levels.push_back(static_cast<float>(floor));
                }
            }
            layout.streaming.max_loaded_hlods = static_cast<std::uint32_t>(*hlod_limit);
            layout.streaming.hlod_distance = static_cast<float>(*hlod_distance);
            layout.streaming.unload_margin = static_cast<float>(*margin);
            layout.streaming.budget_ms = static_cast<float>(*budget);
            layout.streaming.max_loaded_cells = static_cast<std::uint32_t>(*limit);
        }

        if (const auto grids = document.find("grids"); grids != document.end())
        {
            if (read_version < 2 || !grids->is_array() || grids->empty())
            {
                return fail("\"grids\" is not a non-empty array of a world of version 2");
            }
            std::set<std::string> grid_names;
            for (const json& entry : *grids)
            {
                world_grid grid;
                const auto name = entry.is_object() ? entry.find("name") : entry.end();
                if (!entry.is_object() || name == entry.end() || !name->is_string() || name->get<std::string>().empty())
                {
                    return fail("a grid has no name");
                }
                grid.name = name->get<std::string>();
                if (!grid_names.insert(grid.name).second)
                {
                    return fail("the grid name '" + grid.name + "' is used twice");
                }
                const std::optional<double> size = number_or(entry, "cell_size", 0.0);
                const std::optional<double> range = number_or(entry, "loading_range", 0.0);
                const std::optional<double> activation = number_or(entry, "activation_range", 0.0);
                const std::optional<double> limit = number_or(entry, "max_loaded_cells", 0.0);
                const std::optional<double> budget = number_or(entry, "budget_ms", -1.0);
                if (!size || *size < 0.0 || !range || *range < 0.0 || !activation || *activation < 0.0 ||
                    (*range > 0.0 && *activation > *range) || !limit || *limit < 0.0 || *limit > most || !budget ||
                    (entry.contains("budget_ms") && *budget < 0.0))
                {
                    return fail("the grid '" + grid.name +
                                "' holds a cell size, range or budget below 0, an activation range beyond its loading "
                                "range, or a cell limit out of range");
                }
                grid.cell_size = static_cast<float>(*size);
                grid.loading_range = static_cast<float>(*range);
                grid.activation_range = static_cast<float>(*activation);
                grid.max_loaded_cells = static_cast<std::uint32_t>(*limit);
                grid.budget_ms = static_cast<float>(*budget);
                layout.grids.push_back(std::move(grid));
            }
            if (layout.cell_size == 0.0f)
            {
                layout.cell_size = layout.grids.front().cell_size;
            }
        }

        if (const auto layers = document.find("data_layers"); layers != document.end())
        {
            if (read_version < 2 || !layers->is_array())
            {
                return fail("\"data_layers\" is not an array of a world of version 2");
            }
            std::set<std::string> layer_names;
            for (const json& entry : *layers)
            {
                world_data_layer layer;
                const auto name = entry.is_object() ? entry.find("name") : entry.end();
                if (!entry.is_object() || name == entry.end() || !name->is_string() ||
                    name->get<std::string>().empty() ||
                    name->get<std::string>().find_first_of("/\\.:+,") != std::string::npos)
                {
                    return fail("a data layer has no name, or one with a path separator, '.', ':', '+' or ','");
                }
                layer.name = name->get<std::string>();
                if (!layer_names.insert(layer.name).second)
                {
                    return fail("the data layer name '" + layer.name + "' is used twice");
                }
                if (const auto state = entry.find("initial_state"); state != entry.end())
                {
                    const std::optional<data_layer_state> parsed =
                        state->is_string() ? parse_data_layer_state(state->get<std::string>()) : std::nullopt;
                    if (!parsed)
                    {
                        return fail("the data layer '" + layer.name +
                                    "' has an initial state that is not \"unloaded\", \"loaded\" or \"activated\"");
                    }
                    layer.initial_state = *parsed;
                }
                if (const auto editor_only = entry.find("editor_only"); editor_only != entry.end())
                {
                    if (!editor_only->is_boolean())
                    {
                        return fail("the data layer '" + layer.name + "' has an \"editor_only\" that is not a boolean");
                    }
                    layer.editor_only = editor_only->get<bool>();
                }
                layout.data_layers.push_back(std::move(layer));
            }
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
            const auto parts = entry.is_object() ? entry.find("parts") : entry.end();
            const bool has_parts = parts != entry.end() && parts->is_array() && !parts->empty();
            if (!entry.is_object() || name == entry.end() || !name->is_string() || name->get<std::string>().empty() ||
                (scene == entry.end() && !has_parts) || (scene != entry.end() && !scene->is_string()) ||
                (scene != entry.end() && scene->get<std::string>().empty()))
            {
                return fail("a cell has no name or no scene");
            }
            cell.name = name->get<std::string>();
            if (cell.name.find_first_of("/\\:") != std::string::npos || cell.name == "." || cell.name == "..")
            {
                return fail("the cell name '" + cell.name + "' holds a path separator or a ':'");
            }
            if (scene != entry.end())
            {
                cell.scene = scene->get<std::string>();
            }
            if (parts != entry.end())
            {
                if (!parts->is_array())
                {
                    return fail("the cell '" + cell.name + "' has \"parts\" that are not an array");
                }
                std::set<std::string> sets;
                for (const json& part_entry : *parts)
                {
                    const auto set = part_entry.is_object() ? part_entry.find("layers") : part_entry.end();
                    const auto part_scene = part_entry.is_object() ? part_entry.find("scene") : part_entry.end();
                    if (set == part_entry.end() || !set->is_string() || part_scene == part_entry.end() ||
                        !part_scene->is_string() || part_scene->get<std::string>().empty())
                    {
                        return fail("a part of the cell '" + cell.name + "' has no layers or no scene");
                    }
                    world_cell_part part{set->get<std::string>(), part_scene->get<std::string>()};
                    const std::vector<std::string> names = layer_set_names(part.layers);
                    for (const std::string& layer : names)
                    {
                        const bool known =
                            std::any_of(layout.data_layers.begin(),
                                        layout.data_layers.end(),
                                        [&layer](const world_data_layer& each) { return each.name == layer; });
                        if (!known)
                        {
                            return fail("a part of the cell '" + cell.name + "' names the data layer '" + layer +
                                        "', which there is not");
                        }
                    }
                    if (names.empty() || !sets.insert(part.layers).second)
                    {
                        return fail("the cell '" + cell.name + "' has a part of no layers, or two of the same");
                    }
                    cell.parts.push_back(std::move(part));
                }
            }
            if (!names.insert(cell.name).second)
            {
                return fail("the cell name '" + cell.name + "' is used twice");
            }
            const auto bounds = entry.find("bounds");
            if (bounds == entry.end() || !bounds->is_object() || !bounds->contains("min") || !bounds->contains("max"))
            {
                return fail("the cell '" + cell.name + "' has no bounds");
            }
            const std::optional<core::math::dvec3> min = read_dvec3((*bounds)["min"]);
            const std::optional<core::math::dvec3> max = read_dvec3((*bounds)["max"]);
            if (!min || !max || min->x > max->x || min->y > max->y || min->z > max->z)
            {
                return fail("the cell '" + cell.name + "' has bounds that are not two points, minimum before maximum");
            }
            cell.min = *min;
            cell.max = *max;
            if (const auto grid = entry.find("grid"); grid != entry.end())
            {
                if (!grid->is_string())
                {
                    return fail("the cell '" + cell.name + "' has a \"grid\" that is not a string");
                }
                cell.grid = grid->get<std::string>();
                const bool known = std::any_of(layout.grids.begin(),
                                               layout.grids.end(),
                                               [&cell](const world_grid& each) { return each.name == cell.grid; }) ||
                                   (layout.grids.empty() && cell.grid == k_main_grid);
                if (!known)
                {
                    return fail("the cell '" + cell.name + "' names the grid '" + cell.grid + "', which there is not");
                }
            }
            if (const auto hlod = entry.find("hlod"); hlod != entry.end())
            {
                if (!hlod->is_string())
                {
                    return fail("the cell '" + cell.name + "' has an \"hlod\" that is not a string");
                }
                cell.hlod = hlod->get<std::string>();
            }
            layout.cells.push_back(std::move(cell));
        }

        if (const auto nodes = document.find("hlod_nodes"); nodes != document.end())
        {
            if (read_version < 2 || !nodes->is_array())
            {
                return fail("\"hlod_nodes\" is not an array of a world of version 2");
            }
            std::set<std::string> cell_names;
            for (const world_cell& cell : layout.cells)
            {
                cell_names.insert(cell.name);
            }
            for (const json& entry : *nodes)
            {
                world_hlod_node node;
                const auto level = entry.is_object() ? entry.find("level") : entry.end();
                if (level == entry.end() || !level->is_number_integer() || level->get<std::int64_t>() < 1 ||
                    level->get<std::int64_t>() > static_cast<std::int64_t>(layout.streaming.hlod_levels.size()))
                {
                    return fail("an HLOD node has no level from 1 to the world's number of \"hlod_levels\"");
                }
                node.level = static_cast<std::uint32_t>(level->get<std::int64_t>());
                if (const auto grid = entry.find("grid"); grid != entry.end() && grid->is_string())
                {
                    node.grid = grid->get<std::string>();
                }
                const auto hlod = entry.find("hlod");
                const auto min = entry.find("min");
                const auto max = entry.find("max");
                const auto cells = entry.find("cells");
                const std::optional<core::math::dvec3> low = min != entry.end() ? read_dvec3(*min) : std::nullopt;
                const std::optional<core::math::dvec3> high = max != entry.end() ? read_dvec3(*max) : std::nullopt;
                if (hlod == entry.end() || !hlod->is_string() || hlod->get<std::string>().empty() || !low || !high ||
                    cells == entry.end() || !cells->is_array() || cells->empty())
                {
                    return fail("an HLOD node has no scene, no box or no cells");
                }
                node.hlod = hlod->get<std::string>();
                node.min = *low;
                node.max = *high;
                for (const json& cell : *cells)
                {
                    if (!cell.is_string() || !cell_names.contains(cell.get<std::string>()))
                    {
                        return fail("an HLOD node names a cell the world has not");
                    }
                    node.cells.push_back(cell.get<std::string>());
                }
                layout.hlod_nodes.push_back(std::move(node));
            }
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
        if (!layout.objects.empty())
        {
            document["objects"] = layout.objects;
        }
        document["streaming"] = {{"unload_margin", layout.streaming.unload_margin},
                                 {"max_loaded_cells", layout.streaming.max_loaded_cells},
                                 {"budget_ms", layout.streaming.budget_ms}};
        if (layout.streaming.hlod_distance > 0.0f)
        {
            document["streaming"]["hlod_distance"] = layout.streaming.hlod_distance;
            document["streaming"]["max_loaded_hlods"] = layout.streaming.max_loaded_hlods;
            if (!layout.streaming.hlod_levels.empty())
            {
                document["streaming"]["hlod_levels"] = layout.streaming.hlod_levels;
            }
        }
        if (layout.streaming.camera_radius > 0.0f)
        {
            document["streaming"]["camera_radius"] = layout.streaming.camera_radius;
            document["streaming"]["camera_activation_radius"] = layout.streaming.camera_activation_radius;
            document["streaming"]["camera_priority"] = layout.streaming.camera_priority;
        }
        json grids = json::array();
        for (const world_grid& grid :
             layout.grids.empty()
                 ? std::vector<world_grid>{world_grid{.name = std::string{k_main_grid}, .cell_size = layout.cell_size}}
                 : layout.grids)
        {
            json entry = {{"name", grid.name}};
            if (grid.cell_size > 0.0f)
            {
                entry["cell_size"] = grid.cell_size;
            }
            if (grid.loading_range > 0.0f)
            {
                entry["loading_range"] = grid.loading_range;
            }
            if (grid.activation_range > 0.0f)
            {
                entry["activation_range"] = grid.activation_range;
            }
            if (grid.max_loaded_cells > 0)
            {
                entry["max_loaded_cells"] = grid.max_loaded_cells;
            }
            if (grid.budget_ms >= 0.0f)
            {
                entry["budget_ms"] = grid.budget_ms;
            }
            grids.push_back(std::move(entry));
        }
        document["grids"] = std::move(grids);
        if (!layout.data_layers.empty())
        {
            json layers = json::array();
            for (const world_data_layer& layer : layout.data_layers)
            {
                json entry = {{"name", layer.name}, {"initial_state", to_string(layer.initial_state)}};
                if (layer.editor_only)
                {
                    entry["editor_only"] = true;
                }
                layers.push_back(std::move(entry));
            }
            document["data_layers"] = std::move(layers);
        }
        json cells = json::array();
        for (const world_cell& cell : layout.cells)
        {
            json entry = {{"name", cell.name}};
            if (!cell.grid.empty())
            {
                entry["grid"] = cell.grid;
            }
            if (!cell.scene.empty())
            {
                entry["scene"] = cell.scene;
            }
            entry["bounds"] = {{"min", write_dvec3(cell.min)}, {"max", write_dvec3(cell.max)}};
            if (!cell.hlod.empty())
            {
                entry["hlod"] = cell.hlod;
            }
            if (!cell.parts.empty())
            {
                json parts = json::array();
                for (const world_cell_part& part : cell.parts)
                {
                    parts.push_back({{"layers", part.layers}, {"scene", part.scene}});
                }
                entry["parts"] = std::move(parts);
            }
            cells.push_back(std::move(entry));
        }
        document["cells"] = std::move(cells);
        if (!layout.hlod_nodes.empty())
        {
            json nodes = json::array();
            for (const world_hlod_node& node : layout.hlod_nodes)
            {
                json entry = {{"level", node.level},
                              {"grid", node.grid},
                              {"min", write_dvec3(node.min)},
                              {"max", write_dvec3(node.max)},
                              {"hlod", node.hlod},
                              {"cells", node.cells}};
                nodes.push_back(std::move(entry));
            }
            document["hlod_nodes"] = std::move(nodes);
        }
        return document.dump(4) + "\n";
    }

    std::string_view to_string(data_layer_state state) noexcept
    {
        switch (state)
        {
        case data_layer_state::unloaded:
            return "unloaded";
        case data_layer_state::loaded:
            return "loaded";
        case data_layer_state::activated:
            return "activated";
        }
        return {};
    }

    std::optional<data_layer_state> parse_data_layer_state(std::string_view name) noexcept
    {
        for (const data_layer_state state :
             {data_layer_state::unloaded, data_layer_state::loaded, data_layer_state::activated})
        {
            if (to_string(state) == name)
            {
                return state;
            }
        }
        return std::nullopt;
    }

    std::vector<std::string> layer_set_names(std::string_view set)
    {
        std::vector<std::string> names;
        std::size_t start = 0;
        while (start <= set.size() && !set.empty())
        {
            const std::size_t plus = set.find('+', start);
            const std::size_t end = plus == std::string_view::npos ? set.size() : plus;
            if (end > start)
            {
                names.emplace_back(set.substr(start, end - start));
            }
            if (plus == std::string_view::npos)
            {
                break;
            }
            start = plus + 1;
        }
        return names;
    }

    void strip_editor_only_layers(world_layout& layout)
    {
        std::set<std::string> editor_only;
        for (const world_data_layer& layer : layout.data_layers)
        {
            if (layer.editor_only)
            {
                editor_only.insert(layer.name);
            }
        }
        if (editor_only.empty())
        {
            return;
        }
        std::erase_if(layout.data_layers, [](const world_data_layer& layer) { return layer.editor_only; });
        for (world_cell& cell : layout.cells)
        {
            std::erase_if(cell.parts,
                          [&editor_only](const world_cell_part& part)
                          {
                              const std::vector<std::string> names = layer_set_names(part.layers);
                              return std::any_of(names.begin(),
                                                 names.end(),
                                                 [&editor_only](const std::string& name)
                                                 { return editor_only.contains(name); });
                          });
        }
        std::erase_if(layout.cells, [](const world_cell& cell) { return cell.scene.empty() && cell.parts.empty(); });
    }

    std::vector<world_grid> resolved_grids(const world_layout& layout)
    {
        std::vector<world_grid> grids = layout.grids;
        if (grids.empty())
        {
            grids.push_back(world_grid{.name = std::string{k_main_grid}, .cell_size = layout.cell_size});
        }
        for (world_grid& grid : grids)
        {
            if (grid.max_loaded_cells == 0)
            {
                grid.max_loaded_cells = layout.streaming.max_loaded_cells;
            }
            if (grid.budget_ms < 0.0f)
            {
                grid.budget_ms = layout.streaming.budget_ms;
            }
        }
        return grids;
    }

    std::optional<std::size_t> grid_index(const std::vector<world_grid>& grids, const world_cell& cell)
    {
        if (cell.grid.empty())
        {
            return grids.empty() ? std::nullopt : std::optional<std::size_t>{0};
        }
        for (std::size_t index = 0; index < grids.size(); ++index)
        {
            if (grids[index].name == cell.grid)
            {
                return index;
            }
        }
        return std::nullopt;
    }
} // namespace assets
