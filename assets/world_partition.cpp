// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "world"

#include <assets/world_partition.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <system_error>
#include <tuple>
#include <utility>

#include <nlohmann/json.hpp>

#include <assets/foliage.hpp>
#include <assets/foliage_layer.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/png_encode.hpp>
#include <assets/scatter.hpp>
#include <assets/terrain.hpp>
#include <assets/terrain_tiles.hpp>
#include <core/log.hpp>
#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <core/os/os.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::json;

        // The text of a split scene file: its objects are the files beside it.
        constexpr std::string_view k_split_scene = "{\n    \"format\": \"alphaengine.scene\",\n    \"version\": 4,\n"
                                                   "    \"layout\": \"split\"\n}\n";

        bool fail(std::string* error, std::string reason)
        {
            if (error != nullptr)
            {
                *error = std::move(reason);
            }
            return false;
        }

        // What an object's root says of where it streams.
        struct placement
        {
            std::string grid;
            bool always_loaded{false};
            core::math::dvec3 position{};
            std::vector<std::string> data_layers; ///< as the component names them
        };

        // The names in @p list, separated by commas, with the spaces around each trimmed.
        std::vector<std::string> comma_separated(std::string_view list)
        {
            std::vector<std::string> names;
            std::size_t start = 0;
            while (start <= list.size())
            {
                const std::size_t comma = std::min(list.find(',', start), list.size());
                std::string_view name = list.substr(start, comma - start);
                while (!name.empty() && name.front() == ' ')
                {
                    name.remove_prefix(1);
                }
                while (!name.empty() && name.back() == ' ')
                {
                    name.remove_suffix(1);
                }
                if (!name.empty())
                {
                    names.emplace_back(name);
                }
                start = comma + 1;
            }
            return names;
        };

        // The root of the object file @p text: its position and its "world_object" component's fields.
        std::optional<placement> read_placement(const std::string& name, std::string_view text, std::string& error)
        {
            const json document = json::parse(text, nullptr, false);
            const auto nodes = document.is_object() ? document.find("nodes") : document.end();
            if (!document.is_object() || nodes == document.end() || !nodes->is_array() || nodes->empty() ||
                !nodes->front().is_object())
            {
                error = "the object file " + name + " holds no nodes";
                return std::nullopt;
            }
            const json& root = nodes->front();
            placement where;
            if (const auto transform = root.find("transform"); transform != root.end() && transform->is_object())
            {
                const auto position = transform->find("position");
                if (position != transform->end() && position->is_array() && position->size() == 3)
                {
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        if (!(*position)[axis].is_number())
                        {
                            error = "the object file " + name + " has a position that is not three numbers";
                            return std::nullopt;
                        }
                    }
                    where.position = core::math::dvec3{
                        (*position)[0].get<double>(), (*position)[1].get<double>(), (*position)[2].get<double>()};
                }
            }
            const auto components = root.find("components");
            if (components == root.end() || !components->is_array())
            {
                return where;
            }
            for (const json& component : *components)
            {
                if (!component.is_object() || component.value("type", std::string{}) != k_world_object_component)
                {
                    continue;
                }
                const auto fields = component.find("fields");
                if (fields == component.end() || !fields->is_object())
                {
                    break;
                }
                if (const auto grid = fields->find("grid"); grid != fields->end())
                {
                    if (!grid->is_string())
                    {
                        error = "the object file " + name + " names a grid that is not a string";
                        return std::nullopt;
                    }
                    where.grid = grid->get<std::string>();
                }
                if (const auto always = fields->find("always_loaded"); always != fields->end())
                {
                    if (!always->is_boolean())
                    {
                        error = "the object file " + name + " has an \"always_loaded\" that is not a boolean";
                        return std::nullopt;
                    }
                    where.always_loaded = always->get<bool>();
                }
                if (const auto layers = fields->find("data_layers"); layers != fields->end())
                {
                    if (!layers->is_string())
                    {
                        error = "the object file " + name + " names data layers that are not a string";
                        return std::nullopt;
                    }
                    where.data_layers = comma_separated(layers->get<std::string>());
                }
                break;
            }
            return where;
        }

        // Widens @p box to hold @p other.
        void widen(world_object_bounds& box, const world_object_bounds& other)
        {
            box.min = core::math::dvec3{
                std::min(box.min.x, other.min.x), std::min(box.min.y, other.min.y), std::min(box.min.z, other.min.z)};
            box.max = core::math::dvec3{
                std::max(box.max.x, other.max.x), std::max(box.max.y, other.max.y), std::max(box.max.z, other.max.z)};
        }

        // The index of a square of @p size holding @p coordinate, the squares cut from the origin.
        std::int64_t square_of(double coordinate, double size)
        {
            return static_cast<std::int64_t>(std::floor(coordinate / size));
        }
    } // namespace

    hlod_mesh_loader content_mesh_loader(std::filesystem::path content_root)
    {
        // The geometry each reference names, and the models imported, kept with the loader.
        struct kept
        {
            std::map<std::string, std::optional<mesh_data>> geometry;
            std::set<std::string> imported;
        };
        auto store = std::make_shared<kept>();
        return [store, root = std::move(content_root)](const std::string& reference,
                                                       const std::string&) -> const mesh_data*
        {
            constexpr std::string_view gltf_prefix = "gltf:";
            const std::size_t hash = reference.rfind('#');
            if (!reference.starts_with(gltf_prefix) || hash == std::string::npos)
            {
                auto [entry, inserted] = store->geometry.try_emplace(reference);
                if (inserted)
                {
                    entry->second = mesh_generators::generate_from_cache_key(reference);
                }
                return entry->second ? &*entry->second : nullptr;
            }
            const std::string model = reference.substr(gltf_prefix.size(), hash - gltf_prefix.size());
            if (store->imported.insert(model).second)
            {
                try
                {
                    gltf_document document = import_gltf(root / core::os::utf8_path(model));
                    for (gltf_primitive& primitive : document.primitives)
                    {
                        const std::size_t at = primitive.key.rfind('#');
                        if (at != std::string::npos)
                        {
                            store->geometry["gltf:" + model + primitive.key.substr(at)] = std::move(primitive.geometry);
                        }
                    }
                }
                catch (const std::exception& failure)
                {
                    // A model that cannot be imported gives no bounds: the object falls back on its position.
                    LOG_WRN("world partition: the model %s could not be imported: %s", model.c_str(), failure.what());
                }
            }
            const auto found = store->geometry.find(reference);
            return found != store->geometry.end() && found->second ? &*found->second : nullptr;
        };
    }

    world_object_bounds_fn mesh_object_bounds(hlod_mesh_loader load_mesh)
    {
        return [load_mesh = std::move(load_mesh)](std::string_view object_text) -> std::optional<world_object_bounds>
        {
            // An object file's nodes read as a scene file's.
            json document = json::parse(object_text, nullptr, false);
            if (!document.is_object() || !document.contains("nodes"))
            {
                return std::nullopt;
            }
            const json scene = {{"format", "alphaengine.scene"}, {"version", 4}, {"nodes", document["nodes"]}};
            const std::optional<std::vector<hlod_mesh>> meshes = collect_hlod_meshes(scene.dump());
            if (!meshes)
            {
                return std::nullopt;
            }
            std::optional<world_object_bounds> box;
            for (const hlod_mesh& mesh : *meshes)
            {
                const mesh_data* geometry = load_mesh(mesh.reference, mesh.guid);
                const std::optional<core::math::aabb> local =
                    geometry == nullptr ? std::nullopt
                                        : (geometry->bounds ? geometry->bounds : geometry->compute_bounds());
                if (!local)
                {
                    continue;
                }
                for (int corner = 0; corner < 8; ++corner)
                {
                    const core::math::vec4 point =
                        mesh.world * core::math::vec4{(corner & 1) != 0 ? local->max.x : local->min.x,
                                                      (corner & 2) != 0 ? local->max.y : local->min.y,
                                                      (corner & 4) != 0 ? local->max.z : local->min.z,
                                                      1.0f};
                    const core::math::dvec3 at{core::math::vec3{point.x, point.y, point.z}};
                    if (!box)
                    {
                        box = world_object_bounds{at, at};
                    }
                    widen(*box, world_object_bounds{at, at});
                }
            }
            return box;
        };
    }

    std::optional<world_partition> partition_world(const world_layout& layout,
                                                   const std::vector<scene_object_source>& objects,
                                                   const world_object_bounds_fn& bounds,
                                                   std::string* error)
    {
        const std::vector<world_grid> grids = resolved_grids(layout);
        for (const world_grid& grid : grids)
        {
            if (grid.name.find_first_of("./\\:") != std::string::npos)
            {
                fail(error, "the grid '" + grid.name + "' has a name that cannot name a cell's scene file");
                return std::nullopt;
            }
        }

        // The cells by grid, row and column, each with its box and its objects.
        struct cell_key
        {
            std::size_t grid;
            std::int64_t y;
            std::int64_t x;
            bool operator<(const cell_key& other) const
            {
                return std::tie(grid, y, x) < std::tie(other.grid, other.y, other.x);
            }
        };
        std::map<cell_key, partitioned_cell> cells;
        world_partition partition;
        for (std::size_t index = 0; index < objects.size(); ++index)
        {
            const scene_object_source& object = objects[index];
            std::string reason;
            const std::optional<placement> where = read_placement(object.name, object.text, reason);
            if (!where)
            {
                fail(error, reason);
                return std::nullopt;
            }
            // The object's set of layers, in the world's order of them.
            std::string set;
            for (const std::string& named : where->data_layers)
            {
                if (std::none_of(layout.data_layers.begin(),
                                 layout.data_layers.end(),
                                 [&named](const world_data_layer& layer) { return layer.name == named; }))
                {
                    fail(error,
                         "the object file " + object.name + " names the data layer '" + named +
                             "', which the world has not");
                    return std::nullopt;
                }
            }
            for (const world_data_layer& layer : layout.data_layers)
            {
                if (std::find(where->data_layers.begin(), where->data_layers.end(), layer.name) !=
                    where->data_layers.end())
                {
                    set += set.empty() ? "" : "+";
                    set += layer.name;
                }
            }
            if (where->always_loaded && !set.empty())
            {
                fail(error, "the object file " + object.name + " is always loaded and of a data layer, which streams");
                return std::nullopt;
            }
            if (where->always_loaded)
            {
                partition.persistent.push_back(index);
                continue;
            }
            std::size_t grid = 0;
            if (!where->grid.empty())
            {
                const auto found = std::find_if(
                    grids.begin(), grids.end(), [&where](const world_grid& each) { return each.name == where->grid; });
                if (found == grids.end())
                {
                    fail(error,
                         "the object file " + object.name + " names the grid '" + where->grid +
                             "', which the world has not");
                    return std::nullopt;
                }
                grid = static_cast<std::size_t>(found - grids.begin());
            }
            const double size = grids[grid].cell_size;
            if (!(size > 0.0))
            {
                fail(error, "the grid '" + grids[grid].name + "' has no cell size to cut it into cells");
                return std::nullopt;
            }
            const world_object_bounds box =
                (bounds ? bounds(object.text) : std::nullopt)
                    .value_or(world_object_bounds{.min = where->position, .max = where->position});
            const core::math::dvec3 centre{
                (box.min.x + box.max.x) * 0.5, (box.min.y + box.max.y) * 0.5, (box.min.z + box.max.z) * 0.5};
            const cell_key key{grid, square_of(centre.y, size), square_of(centre.x, size)};
            auto [entry, made] = cells.try_emplace(key);
            if (made)
            {
                entry->second.cell.name = grids[grid].name + "_" + std::to_string(key.x) + "_" + std::to_string(key.y);
                entry->second.cell.grid = grids[grid].name;
                const core::math::dvec3 square_min{
                    static_cast<double>(key.x) * size, static_cast<double>(key.y) * size, box.min.z};
                const core::math::dvec3 square_max{square_min.x + size, square_min.y + size, box.min.z + size};
                entry->second.cell.min = square_min;
                entry->second.cell.max = square_max;
            }
            world_object_bounds cell_box{entry->second.cell.min, entry->second.cell.max};
            widen(cell_box, box);
            entry->second.cell.min = cell_box.min;
            entry->second.cell.max = cell_box.max;
            if (set.empty())
            {
                entry->second.objects.push_back(index);
                continue;
            }
            std::vector<partitioned_part>& parts = entry->second.parts;
            auto part = std::find_if(
                parts.begin(), parts.end(), [&set](const partitioned_part& each) { return each.layers == set; });
            if (part == parts.end())
            {
                part = parts.insert(std::lower_bound(parts.begin(),
                                                     parts.end(),
                                                     set,
                                                     [](const partitioned_part& each, const std::string& name)
                                                     { return each.layers < name; }),
                                    partitioned_part{set, {}});
            }
            part->objects.push_back(index);
        }
        for (auto& [key, cell] : cells)
        {
            partition.cells.push_back(std::move(cell));
        }
        return partition;
    }

    namespace
    {
        // A GUID's text made from @p text alone, so the same object and cell give the same tile.
        std::string stable_guid_text(std::string_view text)
        {
            // Two FNV-1a hashes of the text from different offset bases, as the GUID's two halves.
            const auto fnv = [text](std::uint64_t hash)
            {
                for (const char c : text)
                {
                    hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
                }
                return hash;
            };
            char hex[33];
            std::snprintf(hex,
                          sizeof(hex),
                          "%016llx%016llx",
                          static_cast<unsigned long long>(fnv(0xcbf29ce484222325ull)),
                          static_cast<unsigned long long>(fnv(0x84222325cbf29ce4ull)));
            return hex;
        }

        // The path and GUID an asset field names, a path alone or an object of both.
        std::pair<std::string, std::string> field_reference(const json& value)
        {
            if (value.is_string())
            {
                return {value.get<std::string>(), {}};
            }
            std::pair<std::string, std::string> reference;
            if (value.is_object())
            {
                if (const auto path = value.find("path"); path != value.end() && path->is_string())
                {
                    reference.first = path->get<std::string>();
                }
                if (const auto guid = value.find("guid"); guid != value.end() && guid->is_string())
                {
                    reference.second = guid->get<std::string>();
                }
            }
            return reference;
        }

        // The component of @p type on @p node, or null.
        json* node_component(json& node, std::string_view type)
        {
            const auto components = node.find("components");
            if (components == node.end() || !components->is_array())
            {
                return nullptr;
            }
            for (json& component : *components)
            {
                if (component.is_object() && component.value("type", std::string{}) == type)
                {
                    return &component;
                }
            }
            return nullptr;
        }

        // A number field of @p fields, or @p fallback.
        double number_field(const json& fields, std::string_view name, double fallback)
        {
            const auto found = fields.find(std::string{name});
            return found != fields.end() && found->is_number() ? found->get<double>() : fallback;
        }

        // Whether @p value is the array @p expected, within a millionth.
        bool is_vector(const json& value, std::initializer_list<double> expected)
        {
            if (!value.is_array() || value.size() != expected.size())
            {
                return false;
            }
            std::size_t at = 0;
            for (const double each : expected)
            {
                if (!value[at].is_number() || std::abs(value[at].get<double>() - each) > 1e-6)
                {
                    return false;
                }
                ++at;
            }
            return true;
        }

        // The plants of a foliage component's @p fields, in its node's space: its file's, or its description's
        // rules scattered over @p ground (null: over the description's area on level ground) within @p area.
        // Nothing, warned of, when a file it names cannot be read: the layer is then left as it is, unsplit.
        std::optional<std::vector<foliage_instance>> whole_foliage(const json& fields,
                                                                   const hlod_file_loader& load_file,
                                                                   const foliage_surface* ground,
                                                                   std::optional<foliage_area> area,
                                                                   const std::string& label)
        {
            std::string reason;
            if (const auto named = fields.find("instances"); named != fields.end())
            {
                const auto [path, guid] = field_reference(*named);
                if (!path.empty() || !guid.empty())
                {
                    const std::vector<std::byte>* bytes = load_file ? load_file(path, guid) : nullptr;
                    std::optional<std::vector<foliage_instance>> plants =
                        bytes != nullptr ? decode_foliage(*bytes, reason) : std::nullopt;
                    if (!plants)
                    {
                        std::string why = label;
                        why += " has plants, ";
                        why += path;
                        why += ", that cannot be read";
                        if (!reason.empty())
                        {
                            why += ": ";
                            why += reason;
                        }
                        why += "; it is streamed whole";
                        LOG_WRN("%s", why.c_str());
                    }
                    return plants;
                }
            }
            std::vector<foliage_instance> plants;
            const auto named = fields.find("layer");
            if (named == fields.end())
            {
                return plants;
            }
            const auto [path, guid] = field_reference(*named);
            const std::vector<std::byte>* bytes = load_file ? load_file(path, guid) : nullptr;
            std::optional<foliage_layer> layer =
                bytes != nullptr
                    ? parse_foliage_layer(std::string_view{reinterpret_cast<const char*>(bytes->data()), bytes->size()},
                                          &reason)
                    : std::nullopt;
            if (!layer)
            {
                std::string why = label;
                why += " has a description, ";
                why += path;
                why += ", that cannot be read";
                if (!reason.empty())
                {
                    why += ": ";
                    why += reason;
                }
                why += "; it is streamed whole";
                LOG_WRN("%s", why.c_str());
                return std::nullopt;
            }
            // As the component scatters them: over its terrain, within the description's area where it has one,
            // or over that area on level ground.
            if (layer->area.has_value())
            {
                area = area.has_value() ? foliage_area{core::math::vec2{std::max(area->min.x, layer->area->min.x),
                                                                        std::max(area->min.y, layer->area->min.y)},
                                                       core::math::vec2{std::min(area->max.x, layer->area->max.x),
                                                                        std::min(area->max.y, layer->area->max.y)}}
                                        : *layer->area;
            }
            if (!area.has_value())
            {
                return plants;
            }
            const foliage_surface level = [](float, float, foliage_ground& at)
            {
                at.height = 0.0f;
                return true;
            };
            return scatter_foliage(ground != nullptr ? *ground : level, layer->scatter_rules(), *area);
        }

        // Whether the node at @p at of @p nodes, or a node above it below the root of id @p root_id, has a
        // "terrain" component: the terrain a scatter there finds before the root's.
        bool has_terrain_between(const json& nodes, std::size_t at, std::int64_t root_id)
        {
            std::size_t current = at;
            for (std::size_t steps = 0; steps < nodes.size(); ++steps)
            {
                const json& node = nodes[current];
                if (!node.is_object() || node.value("id", std::int64_t{-1}) == root_id)
                {
                    return false;
                }
                if (node.contains("components") && node["components"].is_array() &&
                    std::any_of(node["components"].begin(),
                                node["components"].end(),
                                [](const json& each)
                                { return each.is_object() && each.value("type", std::string{}) == "terrain"; }))
                {
                    return true;
                }
                if (!node.contains("parent") || !node["parent"].is_number_integer())
                {
                    return false;
                }
                const std::int64_t parent = node["parent"].get<std::int64_t>();
                const auto found =
                    std::find_if(nodes.begin(),
                                 nodes.end(),
                                 [parent](const json& each)
                                 { return each.is_object() && each.value("id", std::int64_t{-1}) == parent; });
                if (found == nodes.end())
                {
                    return false;
                }
                current = static_cast<std::size_t>(found - nodes.begin());
            }
            return false;
        }

        // The rule a "scatter" component's @p fields hold, its defaults where they hold none.
        scatter_rule scatter_rule_of(const json& fields)
        {
            scatter_rule rule;
            const auto number = [&fields](const char* name, float& out)
            { out = static_cast<float>(number_field(fields, name, out)); };
            number("spacing", rule.spacing);
            number("jitter", rule.jitter);
            number("density", rule.density);
            number("min_height", rule.min_height);
            number("max_height", rule.max_height);
            number("min_slope", rule.min_slope);
            number("max_slope", rule.max_slope);
            number("min_scale", rule.min_scale);
            number("max_scale", rule.max_scale);
            number("align_to_normal", rule.align_to_normal);
            number("sink", rule.sink);
            if (const auto weights = fields.find("layer_weights");
                weights != fields.end() && weights->is_array() && weights->size() == 4 &&
                std::all_of(weights->begin(), weights->end(), [](const json& each) { return each.is_number(); }))
            {
                rule.layer_weights = core::math::vec4{(*weights)[0].get<float>(),
                                                      (*weights)[1].get<float>(),
                                                      (*weights)[2].get<float>(),
                                                      (*weights)[3].get<float>()};
            }
            if (const auto yaw = fields.find("random_yaw"); yaw != fields.end() && yaw->is_boolean())
            {
                rule.random_yaw = yaw->get<bool>();
            }
            if (const auto seed = fields.find("seed"); seed != fields.end() && seed->is_number_unsigned())
            {
                rule.seed = seed->get<std::uint32_t>();
            }
            return rule;
        }

        // @p plants of a layer whose node stands at @p from, moved into the space of a node at @p to.
        std::vector<std::byte>
        foliage_moved(std::vector<foliage_instance> plants, const core::math::dvec3& from, const core::math::dvec3& to)
        {
            const core::math::vec3 offset{static_cast<float>(from.x - to.x),
                                          static_cast<float>(from.y - to.y),
                                          static_cast<float>(from.z - to.z)};
            for (foliage_instance& plant : plants)
            {
                plant.position = plant.position + offset;
            }
            return encode_foliage(plants);
        }
    } // namespace

    namespace
    {
        // Each asset's path under @p content_root by the GUID its meta file names.
        std::map<std::string, std::string> guid_paths(const std::filesystem::path& content_root)
        {
            std::map<std::string, std::string> paths;
            std::error_code failed;
            for (std::filesystem::recursive_directory_iterator walk{content_root, failed}, end; !failed && walk != end;
                 walk.increment(failed))
            {
                const std::filesystem::path& file = walk->path();
                if (!walk->is_regular_file(failed) || file.extension() != ".meta")
                {
                    continue;
                }
                std::string text;
                if (!core::os::read_text_file(file, text))
                {
                    continue;
                }
                const json meta = json::parse(text, nullptr, false);
                if (!meta.is_object() || !meta.contains("guid") || !meta["guid"].is_string())
                {
                    continue;
                }
                std::filesystem::path asset = file;
                asset.replace_extension();
                paths.emplace(meta["guid"].get<std::string>(),
                              core::os::generic_path_to_utf8(asset.lexically_relative(content_root)));
            }
            return paths;
        }
    } // namespace

    world_object_bounds_fn streamed_object_bounds(std::map<std::string, world_object_bounds> bounds,
                                                  world_object_bounds_fn fallback)
    {
        return [bounds = std::move(bounds),
                fallback = std::move(fallback)](std::string_view object_text) -> std::optional<world_object_bounds>
        {
            if (!bounds.empty())
            {
                const json document = json::parse(object_text, nullptr, false);
                if (document.is_object())
                {
                    if (const auto guid = document.find("guid"); guid != document.end() && guid->is_string())
                    {
                        if (const auto found = bounds.find(guid->get<std::string>()); found != bounds.end())
                        {
                            return found->second;
                        }
                    }
                }
            }
            return fallback ? fallback(object_text) : std::nullopt;
        };
    }

    std::optional<streamed_objects> cut_streamed_objects(const world_layout& layout,
                                                         const std::vector<scene_object_source>& objects,
                                                         const hlod_file_loader& load_file,
                                                         std::string_view directory,
                                                         std::string* error)
    {
        const std::vector<world_grid> grids = resolved_grids(layout);
        std::string folder{directory};
        if (!folder.empty() && folder.back() != '/')
        {
            folder += '/';
        }
        streamed_objects cut;
        std::vector<scene_object_source>& result = cut.objects;
        std::vector<world_partition_file>& files = cut.files;
        result.reserve(objects.size());
        for (const scene_object_source& object : objects)
        {
            json document = json::parse(object.text, nullptr, false);
            json* root = nullptr;
            if (document.is_object())
            {
                const auto nodes = document.find("nodes");
                if (nodes != document.end() && nodes->is_array() && !nodes->empty() && (*nodes)[0].is_object())
                {
                    root = &(*nodes)[0];
                }
            }
            json* terrain = root != nullptr ? node_component(*root, "terrain") : nullptr;
            json* foliage = root != nullptr ? node_component(*root, "foliage") : nullptr;
            json* where = root != nullptr ? node_component(*root, k_world_object_component) : nullptr;
            const json no_fields = json::object();
            const json& where_fields = where != nullptr && where->contains("fields") ? (*where)["fields"] : no_fields;
            const bool streamed = where != nullptr && !(where_fields.contains("always_loaded") &&
                                                        where_fields["always_loaded"].is_boolean() &&
                                                        where_fields["always_loaded"].get<bool>());
            const bool tiled = streamed && terrain != nullptr && terrain->contains("fields") &&
                               (*terrain)["fields"].is_object() && (*terrain)["fields"].contains("heightmap");
            const bool planted =
                streamed && foliage != nullptr && foliage->contains("fields") && (*foliage)["fields"].is_object();
            if (grids.empty() || (!tiled && !planted))
            {
                result.push_back(object);
                continue;
            }
            const std::string label =
                std::string{tiled ? "the terrain" : "the foliage"} + " of the object file " + object.name;

            // Its grid, as the partition takes it.
            std::size_t grid = 0;
            if (const auto named = where_fields.find("grid"); named != where_fields.end() && named->is_string())
            {
                const std::string name = named->get<std::string>();
                const auto found = std::find_if(
                    grids.begin(), grids.end(), [&name](const world_grid& each) { return each.name == name; });
                if (found != grids.end())
                {
                    grid = static_cast<std::size_t>(found - grids.begin());
                }
            }

            // Its root's pose: placed, never turned or scaled for a terrain; a foliage layer of its own that is
            // turned or scaled streams whole, as any object.
            core::math::dvec3 centre{};
            bool turned = false;
            if (const auto transform = root->find("transform"); transform != root->end() && transform->is_object())
            {
                if (const auto position = transform->find("position"); position != transform->end())
                {
                    if (!position->is_array() || position->size() != 3 ||
                        !std::all_of(
                            position->begin(), position->end(), [](const json& each) { return each.is_number(); }))
                    {
                        fail(error, label + " has a position that is not three numbers");
                        return std::nullopt;
                    }
                    centre = core::math::dvec3{
                        (*position)[0].get<double>(), (*position)[1].get<double>(), (*position)[2].get<double>()};
                }
                const auto rotation = transform->find("rotation");
                const auto scale = transform->find("scale");
                turned = (rotation != transform->end() && !is_vector(*rotation, {1.0, 0.0, 0.0, 0.0})) ||
                         (scale != transform->end() && !is_vector(*scale, {1.0, 1.0, 1.0}));
            }
            if (turned && tiled)
            {
                fail(error,
                     label + " is turned or scaled, and a streamed terrain is cut into its grid's cells as placed");
                return std::nullopt;
            }
            if (turned || !(grids[grid].cell_size > 0.0f))
            {
                // Whole; the partition reports a grid it cannot cut.
                result.push_back(object);
                continue;
            }
            std::string guid = object.name.substr(0, object.name.find('.'));
            if (const auto named = document.find("guid"); named != document.end())
            {
                if (!named->is_string())
                {
                    fail(error, label + " has a GUID that is not a string");
                    return std::nullopt;
                }
                guid = named->get<std::string>();
            }

            // What a cell's copy carries: the terrain, its heightfield collider and the scatters over it (a tile's),
            // the foliage layer, and where the object streams. Whatever else the object holds (its root's other
            // components, the nodes under it) stays in it, unsplit, under its own GUID, partitioned as any object.
            bool split_foliage = planted;
            // The ids of the nodes under the root a tile carries: a scatter's node of its own (below).
            std::set<std::int64_t> carried;
            const auto cut_component = [&tiled, &split_foliage](const json& component)
            {
                if (!component.is_object())
                {
                    return false;
                }
                const std::string type = component.value("type", std::string{});
                if (type == k_world_object_component)
                {
                    return true;
                }
                if (type == "foliage")
                {
                    return split_foliage;
                }
                if (!tiled)
                {
                    return false;
                }
                if (type == "terrain" || type == "scatter")
                {
                    return true;
                }
                const auto fields = component.find("fields");
                return type == "collider" && fields != component.end() && fields->is_object() &&
                       fields->value("shape", std::string{}) == "heightfield";
            };
            // Leaves the object's rest, with what its copies carry taken out but where it streams, and gives the
            // root its copies start from.
            const auto split_rest = [&]() -> json
            {
                // Keeps the entries of the array @p list for which @p keep holds.
                const auto keep_only = [](json& list, const auto& keep)
                {
                    json kept = json::array();
                    for (const json& each : list)
                    {
                        if (keep(each))
                        {
                            kept.push_back(each);
                        }
                    }
                    list = std::move(kept);
                };
                json copy_root = *root;
                json rest = document;
                if (!carried.empty())
                {
                    keep_only(rest["nodes"],
                              [&carried](const json& each)
                              { return !carried.contains(each.value("id", std::int64_t{-1})); });
                }
                json& rest_components = rest["nodes"][0]["components"];
                keep_only(copy_root["components"], cut_component);
                keep_only(rest_components,
                          [&cut_component](const json& each) {
                              return !cut_component(each) ||
                                     each.value("type", std::string{}) == k_world_object_component;
                          });
                const bool keeps_rest = rest["nodes"].size() > 1 ||
                                        std::any_of(rest_components.begin(),
                                                    rest_components.end(),
                                                    [](const json& each) {
                                                        return !each.is_object() || each.value("type", std::string{}) !=
                                                                                        k_world_object_component;
                                                    });
                if (keeps_rest)
                {
                    result.push_back(scene_object_source{object.name, rest.dump(4)});
                }
                return copy_root;
            };

            // A foliage layer without a terrain: its plants bucketed into the cells of its grid, a copy at each
            // cell's centre holding that cell's; a layer with no plants, or whose files cannot be read, whole.
            if (!tiled)
            {
                std::optional<std::vector<foliage_instance>> plants =
                    whole_foliage((*foliage)["fields"], load_file, nullptr, std::nullopt, label);
                if (!plants || plants->empty())
                {
                    result.push_back(object);
                    continue;
                }
                const json copy_root = split_rest();
                const double cell_size = grids[grid].cell_size;
                std::map<std::pair<std::int64_t, std::int64_t>, std::vector<foliage_instance>> cells;
                for (const foliage_instance& plant : *plants)
                {
                    cells[{square_of(centre.x + plant.position.x, cell_size),
                           square_of(centre.y + plant.position.y, cell_size)}]
                        .push_back(plant);
                }
                for (auto& [cell, members] : cells)
                {
                    const std::string cell_guid =
                        stable_guid_text(guid + "/" + std::to_string(cell.first) + "_" + std::to_string(cell.second));
                    const core::math::dvec3 cell_centre{
                        (cell.first + 0.5) * cell_size, (cell.second + 0.5) * cell_size, centre.z};
                    json copy = document;
                    copy["guid"] = cell_guid;
                    copy["cut_from"] = guid;
                    copy["nodes"] = json::array({copy_root});
                    json& placed = copy["nodes"][0];
                    placed["transform"]["position"] = {cell_centre.x, cell_centre.y, cell_centre.z};
                    const std::string plants_file = folder + cell_guid + ".foliage";
                    files.push_back(
                        world_partition_file{plants_file, foliage_moved(std::move(members), centre, cell_centre)});
                    (*node_component(placed, "foliage"))["fields"]["instances"] = plants_file;
                    result.push_back(
                        scene_object_source{cell_guid + std::string{scene_object_extension}, copy.dump(4)});
                }
                continue;
            }

            // Its maps.
            json& fields = (*terrain)["fields"];
            const auto [height_path, height_guid] = field_reference(fields["heightmap"]);
            const std::vector<std::byte>* height_bytes = load_file ? load_file(height_path, height_guid) : nullptr;
            std::string reason;
            const std::optional<heightmap> heights =
                height_bytes != nullptr ? decode_heightmap(*height_bytes, height_path, reason) : std::nullopt;
            if (!heights)
            {
                std::string why = label;
                why += " has a heightmap, ";
                why += height_path;
                why += ", that cannot be read";
                if (!reason.empty())
                {
                    why += ": ";
                    why += reason;
                }
                fail(error, std::move(why));
                return std::nullopt;
            }
            std::optional<image> splat;
            if (const auto map = fields.find("splat_map"); map != fields.end())
            {
                const auto [splat_path, splat_guid] = field_reference(*map);
                if (!splat_path.empty() || !splat_guid.empty())
                {
                    const std::vector<std::byte>* bytes = load_file ? load_file(splat_path, splat_guid) : nullptr;
                    try
                    {
                        if (bytes == nullptr)
                        {
                            throw std::runtime_error{"it cannot be read"};
                        }
                        splat.emplace(reinterpret_cast<const uint8_t*>(bytes->data()), bytes->size());
                    }
                    catch (const std::exception& failure)
                    {
                        std::string why = label;
                        why += " has a splat map, ";
                        why += splat_path;
                        why += ", that cannot be read: ";
                        why += failure.what();
                        fail(error, std::move(why));
                        return std::nullopt;
                    }
                }
            }

            const double size = number_field(fields, "size", 1024.0);
            const std::optional<terrain_tiling> tiling =
                plan_terrain_tiles(*heights, splat ? &*splat : nullptr, size, centre, grids[grid].cell_size, reason);
            if (!tiling)
            {
                std::string why = label;
                why += " cannot be cut into its grid's cells: ";
                why += reason;
                fail(error, std::move(why));
                return std::nullopt;
            }
            // The scatters over the terrain, on its root or each on a node of its own directly under it, holding
            // nothing else, which each tile carries: each evaluated here over the whole terrain, as the editor shows
            // it, and each tile given the copies standing on it as baked placements, so the tiles draw the whole
            // terrain's copies, each once. Baked placements and a mask of the whole terrain cannot be cut with it,
            // and a scatter elsewhere under the terrain, which a tile cannot carry, is refused.
            const terrain_heightfield whole_field{
                &*heights, static_cast<float>(size), static_cast<float>(number_field(fields, "height_scale", 128.0))};
            std::vector<std::vector<std::vector<scatter_placement>>> scattered;
            const std::int64_t root_id = root->value("id", std::int64_t{-1});
            for (std::size_t at = 0; at < document["nodes"].size(); ++at)
            {
                const json& node = document["nodes"][at];
                if (!node.is_object() || !node.contains("components") || !node["components"].is_array())
                {
                    continue;
                }
                for (const json& component : node["components"])
                {
                    if (!component.is_object() || component.value("type", std::string{}) != "scatter")
                    {
                        continue;
                    }
                    // A scatter under a terrain of its own, a child's, scatters over that one and streams with the
                    // rest of the object.
                    if (at > 0 && has_terrain_between(document["nodes"], at, root_id))
                    {
                        continue;
                    }
                    const json no_scatter_fields = json::object();
                    const auto named_fields = component.find("fields");
                    if (named_fields != component.end() && !named_fields->is_object())
                    {
                        fail(error, label + " has a scatter whose fields are not an object");
                        return std::nullopt;
                    }
                    const json& scatter_fields = named_fields != component.end() ? *named_fields : no_scatter_fields;
                    for (const char* whole : {"baked", "mask"})
                    {
                        if (const auto named = scatter_fields.find(whole); named != scatter_fields.end())
                        {
                            const auto [path, id] = field_reference(*named);
                            if (!path.empty() || !id.empty())
                            {
                                fail(error,
                                     label + " has a scatter with " +
                                         (std::string{whole} == "baked" ? "baked placements" : "a mask") +
                                         ", which belong to the whole terrain and cannot be cut into its tiles");
                                return std::nullopt;
                            }
                        }
                    }
                    if (at > 0)
                    {
                        const std::int64_t id = node.value("id", std::int64_t{-1});
                        const bool alone =
                            std::all_of(node["components"].begin(),
                                        node["components"].end(),
                                        [](const json& each)
                                        { return each.is_object() && each.value("type", std::string{}) == "scatter"; });
                        const bool leaf = std::none_of(document["nodes"].begin(),
                                                       document["nodes"].end(),
                                                       [id](const json& each)
                                                       {
                                                           return each.is_object() && each.contains("parent") &&
                                                                  each["parent"].is_number_integer() &&
                                                                  each["parent"].get<std::int64_t>() == id;
                                                       });
                        const bool under_root = node.contains("parent") && node["parent"].is_number_integer() &&
                                                node["parent"].get<std::int64_t>() == root_id;
                        if (!alone || !leaf || !under_root)
                        {
                            fail(error,
                                 label + " has a scatter on the node '" + node.value("name", std::string{}) +
                                     "', which the terrain's tiles cannot carry: give the scatter a node of its own, "
                                     "directly under the terrain, holding nothing else");
                            return std::nullopt;
                        }
                        carried.insert(id);
                    }
                    std::vector<scatter_placement> placements =
                        scatter_by_chunks(scatter_surface{.field = whole_field, .splat = splat ? &*splat : nullptr},
                                          scatter_rule_of(scatter_fields));
                    // The copies past the scatter's cap, in the order the component draws them, chunk by chunk,
                    // are left out of the whole terrain, as the component leaves them out, so the tiles draw the
                    // copies it does.
                    const auto cap = static_cast<std::size_t>(
                        std::max(0.0, number_field(scatter_fields, "max_instances", 100000.0)));
                    if (placements.size() > cap)
                    {
                        LOG_WRN("%s: a scatter places %zu copies, past its max_instances of %zu; the rest are left out",
                                label.c_str(),
                                placements.size(),
                                cap);
                        placements.resize(cap);
                    }
                    std::vector<std::vector<scatter_placement>>& per_tile =
                        scattered.emplace_back(static_cast<std::size_t>(tiling->tiles) * tiling->tiles);
                    const auto last = static_cast<std::int64_t>(tiling->tiles) - 1;
                    for (const scatter_placement& placement : placements)
                    {
                        const std::int64_t column = std::clamp<std::int64_t>(
                            square_of(placement.position.x + size * 0.5, tiling->cell_size), 0, last);
                        const std::int64_t row = std::clamp<std::int64_t>(
                            square_of(placement.position.y + size * 0.5, tiling->cell_size), 0, last);
                        per_tile[static_cast<std::size_t>(row * tiling->tiles + column)].push_back(placement);
                    }
                }
            }

            // The plants of a foliage layer on the terrain's node, scattered over the whole terrain, each tile
            // given those standing on it; a layer whose files cannot be read stays with the rest, unsplit.
            std::optional<std::vector<foliage_instance>> plants;
            std::vector<std::vector<foliage_instance>> tile_plants(static_cast<std::size_t>(tiling->tiles) *
                                                                   tiling->tiles);
            if (planted)
            {
                const foliage_surface ground = terrain_foliage_surface(whole_field, splat ? &*splat : nullptr);
                const auto half = static_cast<float>(size * 0.5);
                plants = whole_foliage((*foliage)["fields"],
                                       load_file,
                                       &ground,
                                       foliage_area{core::math::vec2{-half, -half}, core::math::vec2{half, half}},
                                       "the foliage of the object file " + object.name);
                split_foliage = plants.has_value();
                if (plants)
                {
                    const auto last = static_cast<std::int64_t>(tiling->tiles) - 1;
                    for (const foliage_instance& plant : *plants)
                    {
                        const std::int64_t column = std::clamp<std::int64_t>(
                            square_of(plant.position.x + size * 0.5, tiling->cell_size), 0, last);
                        const std::int64_t row = std::clamp<std::int64_t>(
                            square_of(plant.position.y + size * 0.5, tiling->cell_size), 0, last);
                        tile_plants[static_cast<std::size_t>(row * tiling->tiles + column)].push_back(plant);
                    }
                }
            }
            const json tile_root = split_rest();
            const double height_scale = number_field(fields, "height_scale", 128.0);
            for (uint32_t row = 0; row < tiling->tiles; ++row)
            {
                for (uint32_t column = 0; column < tiling->tiles; ++column)
                {
                    const terrain_tile_cut tile =
                        cut_terrain_tile(*heights, splat ? &*splat : nullptr, *tiling, centre, column, row);
                    const std::string tile_guid = stable_guid_text(guid + "/" + std::to_string(tile.cell_column) + "_" +
                                                                   std::to_string(tile.cell_row));
                    json copy = document;
                    copy["guid"] = tile_guid;
                    copy["cut_from"] = guid;
                    copy["nodes"] = json::array({tile_root});
                    for (const json& node : document["nodes"])
                    {
                        if (node.is_object() && carried.contains(node.value("id", std::int64_t{-1})))
                        {
                            copy["nodes"].push_back(node);
                        }
                    }
                    // Each scatter's copies standing on the tile, moved into the tile's space, in the order the
                    // scatters were found in.
                    std::size_t which = 0;
                    for (json& node : copy["nodes"])
                    {
                        for (json& component : node["components"])
                        {
                            if (!component.is_object() || component.value("type", std::string{}) != "scatter" ||
                                which >= scattered.size())
                            {
                                continue;
                            }
                            std::vector<scatter_placement> mine =
                                std::move(scattered[which][static_cast<std::size_t>(row) * tiling->tiles + column]);
                            for (scatter_placement& placement : mine)
                            {
                                placement.position.x -= static_cast<float>(tile.centre.x - centre.x);
                                placement.position.y -= static_cast<float>(tile.centre.y - centre.y);
                            }
                            const std::string baked_file =
                                folder + tile_guid + "." + std::to_string(which) + ".scatter";
                            files.push_back(world_partition_file{baked_file, encode_scatter_placements(mine)});
                            component["fields"]["baked"] = baked_file;
                            ++which;
                        }
                    }
                    json& placed = copy["nodes"][0];
                    placed["transform"]["position"] = {tile.centre.x, tile.centre.y, tile.centre.z};
                    json& tile_fields = (*node_component(placed, "terrain"))["fields"];
                    const std::string height_file = folder + tile_guid + ".heightmap.r16";
                    files.push_back(
                        world_partition_file{height_file, encode_heightmap(pad_heightmap(tile.heights), height_file)});
                    tile_fields["heightmap"] = height_file;
                    if (splat)
                    {
                        const std::string splat_file = folder + tile_guid + ".splatmap.png";
                        const std::vector<std::uint8_t> png =
                            encode_png_rgba8(reinterpret_cast<const std::uint8_t*>(tile.splat.get_pixels()),
                                             tile.splat.get_width(),
                                             tile.splat.get_height());
                        std::vector<std::byte> bytes(png.size());
                        std::memcpy(bytes.data(), png.data(), png.size());
                        files.push_back(world_partition_file{splat_file, std::move(bytes)});
                        tile_fields["splat_map"] = splat_file;
                    }
                    tile_fields["size"] = tiling->cell_size;
                    tile_fields["apron"] = true;
                    tile_fields["joined_edges"] = tile.joined_edges;
                    tile_fields["source_size"] = size;
                    tile_fields["source_offset"] = {tile.uv_offset.x, tile.uv_offset.y};
                    if (plants)
                    {
                        const std::string plants_file = folder + tile_guid + ".foliage";
                        files.push_back(world_partition_file{
                            plants_file,
                            foliage_moved(
                                std::move(tile_plants[static_cast<std::size_t>(row) * tiling->tiles + column]),
                                centre,
                                tile.centre)});
                        (*node_component(placed, "foliage"))["fields"]["instances"] = plants_file;
                    }
                    result.push_back(
                        scene_object_source{tile_guid + std::string{scene_object_extension}, copy.dump(4)});
                    // Its box: its square, from its lowest sample to its highest.
                    const auto [low, high] =
                        std::minmax_element(tile.heights.samples.begin(), tile.heights.samples.end());
                    const double half = tiling->cell_size * 0.5;
                    cut.bounds[tile_guid] =
                        world_object_bounds{.min = core::math::dvec3{tile.centre.x - half,
                                                                     tile.centre.y - half,
                                                                     tile.centre.z + *low / 65535.0 * height_scale},
                                            .max = core::math::dvec3{tile.centre.x + half,
                                                                     tile.centre.y + half,
                                                                     tile.centre.z + *high / 65535.0 * height_scale}};
                }
            }
        }
        return cut;
    }

    std::string world_cell_part_scene_name(std::string_view cell, std::string_view layers)
    {
        std::string name{cell};
        name += "__";
        name += layers;
        name += ".scene.json";
        return name;
    }

    std::string world_cells_directory(std::string_view world_path)
    {
        const std::size_t slash = world_path.find_last_of('/');
        const std::size_t name_start = slash == std::string_view::npos ? 0 : slash + 1;
        const std::size_t dot = world_path.find('.', name_start);
        return std::string{world_path.substr(0, dot == std::string_view::npos ? world_path.size() : dot)} + ".cells";
    }

    std::vector<scene_object_source> read_scene_object_files(const std::filesystem::path& scene)
    {
        const std::filesystem::path directory = scene_objects_directory(scene);
        std::vector<std::string> names;
        core::os::list_files(directory, names);
        std::sort(names.begin(), names.end());
        std::vector<scene_object_source> objects;
        for (std::string& name : names)
        {
            if (!name.ends_with(scene_object_extension))
            {
                continue;
            }
            scene_object_source object{std::move(name), {}};
            if (core::os::read_text_file(directory / core::os::utf8_path(object.name), object.text))
            {
                objects.push_back(std::move(object));
            }
        }
        return objects;
    }

    std::optional<world_object_cells>
    read_world_object_cells(const std::filesystem::path& content_root, std::string_view world_path, std::string* error)
    {
        std::string text;
        if (!core::os::read_text_file(content_root / core::os::utf8_path(std::string{world_path}), text))
        {
            fail(error, "the world " + std::string{world_path} + " cannot be read");
            return std::nullopt;
        }
        std::string reason;
        const std::optional<world_layout> layout = parse_world_layout(text, &reason);
        if (!layout)
        {
            fail(error, std::string{world_path} + " is not a world: " + reason);
            return std::nullopt;
        }
        // Absolute, so the headers are read from the content root whatever is mounted.
        std::error_code failure;
        const std::filesystem::path root = std::filesystem::absolute(content_root, failure);
        // The objects of the split scene @p scene names into @p into.
        const auto objects_of = [&root](const std::string& scene, std::set<core::guid>& into)
        {
            if (scene.empty() || core::guid::parse(scene))
            {
                return;
            }
            const std::filesystem::path directory = scene_objects_directory(root / core::os::utf8_path(scene));
            std::vector<std::string> names;
            core::os::list_files(directory, names);
            for (const std::string& name : names)
            {
                if (!name.ends_with(scene_object_extension))
                {
                    continue;
                }
                if (const std::optional<scene_object_header> header =
                        read_scene_object_header(directory / core::os::utf8_path(name)))
                {
                    into.insert(header->cut_from.is_nil() ? header->id : header->cut_from);
                }
            }
        };
        world_object_cells result;
        for (const world_cell& cell : layout->cells)
        {
            std::set<core::guid>& objects = result.cells[cell.name];
            objects_of(cell.scene, objects);
            for (const world_cell_part& part : cell.parts)
            {
                objects_of(part.scene, objects);
            }
        }
        objects_of(layout->persistent_level, result.persistent);
        return result;
    }

    bool partition_world_file(const std::filesystem::path& content_root,
                              std::string_view world_path,
                              const world_object_bounds_fn& bounds,
                              std::string* error)
    {
        const std::filesystem::path world_file = content_root / core::os::utf8_path(std::string{world_path});
        std::string text;
        if (!core::os::read_text_file(world_file, text))
        {
            return fail(error, "the world " + std::string{world_path} + " cannot be read");
        }
        std::string reason;
        std::optional<world_layout> layout = parse_world_layout(text, &reason);
        if (!layout)
        {
            return fail(error, std::string{world_path} + " is not a world: " + reason);
        }
        if (layout->objects.empty())
        {
            return fail(error, std::string{world_path} + " names no objects scene to partition");
        }
        const std::filesystem::path objects_scene = content_root / core::os::utf8_path(layout->objects);
        std::string objects_text;
        if (!core::os::read_text_file(objects_scene, objects_text) || !is_split_scene(objects_text))
        {
            return fail(error, "the objects scene " + layout->objects + " cannot be read or is not split");
        }
        const std::string cells_directory = world_cells_directory(world_path);
        // The streamed terrains and foliage layers cut into cells, their files read from the content by path, or by
        // GUID through the meta files where the path names no file.
        std::map<std::string, std::optional<std::vector<std::byte>>> read;
        std::optional<std::map<std::string, std::string>> by_guid;
        const hlod_file_loader load_file =
            [&read, &by_guid, &content_root](const std::string& named,
                                             const std::string& guid) -> const std::vector<std::byte>*
        {
            std::string path = named;
            std::error_code missing;
            if (!guid.empty() &&
                (path.empty() || !std::filesystem::is_regular_file(content_root / core::os::utf8_path(path), missing)))
            {
                if (!by_guid)
                {
                    by_guid = guid_paths(content_root);
                }
                if (const auto found = by_guid->find(guid); found != by_guid->end())
                {
                    path = found->second;
                }
            }
            if (path.empty())
            {
                return nullptr;
            }
            auto [entry, made] = read.try_emplace(path);
            if (made)
            {
                std::vector<std::byte> bytes;
                if (core::os::read_file(content_root / core::os::utf8_path(path), bytes))
                {
                    entry->second = std::move(bytes);
                }
            }
            return entry->second ? &*entry->second : nullptr;
        };
        std::optional<streamed_objects> cut = cut_streamed_objects(
            *layout, read_scene_object_files(objects_scene), load_file, cells_directory + "/streamed", &reason);
        if (!cut)
        {
            return fail(error, std::string{world_path} + ": " + reason);
        }
        const std::vector<scene_object_source>& objects = cut->objects;
        std::vector<world_partition_file>& cut_files = cut->files;
        std::optional<world_partition> partition = partition_world(
            *layout,
            objects,
            streamed_object_bounds(std::move(cut->bounds),
                                   bounds ? bounds : mesh_object_bounds(content_mesh_loader(content_root))),
            &reason);
        if (!partition)
        {
            return fail(error, std::string{world_path} + ": " + reason);
        }

        // The cells directory is the partition's own: written, then, once the world file names what is in it, rid of
        // what this partition did not write, but for the meta file beside a scene or a file of a streamed object it
        // wrote, which keeps its GUID across partitions.
        const std::filesystem::path directory = content_root / core::os::utf8_path(cells_directory);
        std::set<std::filesystem::path> kept;
        std::error_code failure;
        std::filesystem::create_directories(directory, failure);
        if (failure)
        {
            return fail(error, "the cells directory " + cells_directory + " cannot be made: " + failure.message());
        }
        for (const world_partition_file& made : cut_files)
        {
            const std::filesystem::path file = content_root / core::os::utf8_path(made.path);
            std::filesystem::create_directories(file.parent_path(), failure);
            if (!core::os::write_file(file, made.bytes.data(), made.bytes.size(), &reason))
            {
                return fail(error, "the streamed file " + made.path + " cannot be written: " + reason);
            }
            kept.insert(file.lexically_normal());
            std::filesystem::path meta = file;
            meta += ".meta";
            kept.insert(meta.lexically_normal());
        }
        // Writes the split scene @p name of the objects @p members: its file and a copy of each object's.
        const auto write_scene = [&](const std::string& name, const std::vector<std::size_t>& members) -> bool
        {
            const std::filesystem::path scene = directory / core::os::utf8_path(name);
            if (!core::os::write_file(scene, k_split_scene.data(), k_split_scene.size(), &reason))
            {
                return false;
            }
            kept.insert(scene.lexically_normal());
            std::filesystem::path meta = scene;
            meta += ".meta";
            kept.insert(meta.lexically_normal());
            const std::filesystem::path object_directory = scene_objects_directory(scene);
            std::filesystem::create_directories(object_directory, failure);
            for (const std::size_t member : members)
            {
                const scene_object_source& object = objects[member];
                if (!core::os::write_file(object_directory / core::os::utf8_path(object.name),
                                          object.text.data(),
                                          object.text.size(),
                                          &reason))
                {
                    return false;
                }
                kept.insert((object_directory / core::os::utf8_path(object.name)).lexically_normal());
            }
            return true;
        };

        layout->cells.clear();
        for (partitioned_cell& made : partition->cells)
        {
            if (!made.objects.empty())
            {
                const std::string name = made.cell.name + ".scene.json";
                if (!write_scene(name, made.objects))
                {
                    return fail(error, "the cell " + made.cell.name + " cannot be written: " + reason);
                }
                made.cell.scene = cells_directory;
                made.cell.scene += '/';
                made.cell.scene += name;
            }
            for (const partitioned_part& part : made.parts)
            {
                const std::string name = world_cell_part_scene_name(made.cell.name, part.layers);
                if (!write_scene(name, part.objects))
                {
                    return fail(error,
                                "the cell " + made.cell.name + "'s part " + part.layers +
                                    " cannot be written: " + reason);
                }
                std::string scene = cells_directory;
                scene += '/';
                scene += name;
                made.cell.parts.push_back(world_cell_part{part.layers, std::move(scene)});
            }
            layout->cells.push_back(std::move(made.cell));
        }
        layout->persistent_level.clear();
        if (!partition->persistent.empty())
        {
            if (!write_scene(std::string{k_partition_persistent_scene}, partition->persistent))
            {
                return fail(error, "the persistent level cannot be written: " + reason);
            }
            layout->persistent_level = cells_directory + "/" + std::string{k_partition_persistent_scene};
        }

        // In one step, and before the files the world named until now go: a write that fails leaves the world as it
        // was, with every scene it names.
        const std::string written = to_json(*layout);
        if (!core::os::replace_file(world_file, written.data(), written.size(), &reason))
        {
            return fail(error, "the world " + std::string{world_path} + " cannot be written: " + reason);
        }

        // What cannot be read or removed stays, named by nothing.
        std::vector<std::filesystem::path> stale;
        std::vector<std::filesystem::path> directories;
        for (std::filesystem::recursive_directory_iterator
                 entry{directory, std::filesystem::directory_options::skip_permission_denied, failure},
             end;
             !failure && entry != end;
             entry.increment(failure))
        {
            std::error_code unknown;
            const bool is_directory = entry->is_directory(unknown);
            if (is_directory || (entry->is_regular_file(unknown) && !kept.contains(entry->path().lexically_normal())))
            {
                (is_directory ? directories : stale).push_back(entry->path());
            }
        }
        for (const std::filesystem::path& path : stale)
        {
            std::filesystem::remove(path, failure);
        }
        // The directories left empty, deepest first.
        std::sort(directories.rbegin(), directories.rend());
        for (const std::filesystem::path& path : directories)
        {
            if (std::filesystem::is_empty(path, failure))
            {
                std::filesystem::remove(path, failure);
            }
        }
        return true;
    }
} // namespace assets
