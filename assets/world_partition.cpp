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
        // Nothing, with @p error set, when a file it names cannot be read.
        std::optional<std::vector<foliage_instance>> whole_foliage(const json& fields,
                                                                   const hlod_file_loader& load_file,
                                                                   const foliage_surface* ground,
                                                                   std::optional<foliage_area> area,
                                                                   const std::string& label,
                                                                   std::string* error)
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
                        fail(error, std::move(why));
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
                fail(error, std::move(why));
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

    std::optional<std::vector<scene_object_source>>
    cut_streamed_objects(const world_layout& layout,
                         const std::vector<scene_object_source>& objects,
                         const hlod_file_loader& load_file,
                         std::string_view directory,
                         std::vector<world_partition_file>& files,
                         std::string* error)
    {
        const std::vector<world_grid> grids = resolved_grids(layout);
        std::string folder{directory};
        if (!folder.empty() && folder.back() != '/')
        {
            folder += '/';
        }
        std::vector<scene_object_source> result;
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
            const std::string guid = document.value("guid", object.name);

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
            // Its root's pose: placed, never turned or scaled.
            core::math::dvec3 centre{};
            if (const auto transform = root->find("transform"); transform != root->end() && transform->is_object())
            {
                if (const auto position = transform->find("position");
                    position != transform->end() && position->is_array() && position->size() == 3)
                {
                    centre = core::math::dvec3{
                        (*position)[0].get<double>(), (*position)[1].get<double>(), (*position)[2].get<double>()};
                }
                const auto rotation = transform->find("rotation");
                const auto scale = transform->find("scale");
                if ((rotation != transform->end() && !is_vector(*rotation, {1.0, 0.0, 0.0, 0.0})) ||
                    (scale != transform->end() && !is_vector(*scale, {1.0, 1.0, 1.0})))
                {
                    fail(error,
                         label + " is turned or scaled, and a streamed object is cut into its grid's cells as placed");
                    return std::nullopt;
                }
            }

            // A foliage layer without a terrain: its plants bucketed into the cells of its grid, a copy of the
            // object at each cell's centre holding that cell's.
            if (!tiled)
            {
                if (!(grids[grid].cell_size > 0.0f))
                {
                    // The partition reports the grid it cannot cut.
                    result.push_back(object);
                    continue;
                }
                std::optional<std::vector<foliage_instance>> plants =
                    whole_foliage((*foliage)["fields"], load_file, nullptr, std::nullopt, label, error);
                if (!plants)
                {
                    return std::nullopt;
                }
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
                    json& cell_root = copy["nodes"][0];
                    cell_root["transform"]["position"] = {cell_centre.x, cell_centre.y, cell_centre.z};
                    const std::string plants_file = folder + cell_guid + ".foliage";
                    files.push_back(
                        world_partition_file{plants_file, foliage_moved(std::move(members), centre, cell_centre)});
                    (*node_component(cell_root, "foliage"))["fields"]["instances"] = plants_file;
                    result.push_back(
                        scene_object_source{cell_guid + std::string{scene_object_extension}, copy.dump(4)});
                }
                continue;
            }
            json& fields = (*terrain)["fields"];

            // Its maps.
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
            // The plants of a foliage layer on the terrain's node, scattered over the whole terrain, each tile
            // given those standing on it.
            std::optional<std::vector<foliage_instance>> plants;
            std::vector<std::vector<foliage_instance>> tile_plants(static_cast<std::size_t>(tiling->tiles) *
                                                                   tiling->tiles);
            if (planted)
            {
                const terrain_heightfield whole{&*heights,
                                                static_cast<float>(size),
                                                static_cast<float>(number_field(fields, "height_scale", 128.0))};
                const foliage_surface ground = terrain_foliage_surface(whole, splat ? &*splat : nullptr);
                const auto half = static_cast<float>(size * 0.5);
                plants = whole_foliage((*foliage)["fields"],
                                       load_file,
                                       &ground,
                                       foliage_area{core::math::vec2{-half, -half}, core::math::vec2{half, half}},
                                       "the foliage of the object file " + object.name,
                                       error);
                if (!plants)
                {
                    return std::nullopt;
                }
                const auto last = static_cast<std::int64_t>(tiling->tiles) - 1;
                for (const foliage_instance& plant : *plants)
                {
                    const std::int64_t column =
                        std::clamp<std::int64_t>(square_of(plant.position.x + size * 0.5, tiling->cell_size), 0, last);
                    const std::int64_t row =
                        std::clamp<std::int64_t>(square_of(plant.position.y + size * 0.5, tiling->cell_size), 0, last);
                    tile_plants[static_cast<std::size_t>(row * tiling->tiles + column)].push_back(plant);
                }
            }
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
                    json& tile_root = copy["nodes"][0];
                    tile_root["transform"]["position"] = {tile.centre.x, tile.centre.y, tile.centre.z};
                    json& tile_fields = (*node_component(tile_root, "terrain"))["fields"];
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
                    if (planted)
                    {
                        const std::string plants_file = folder + tile_guid + ".foliage";
                        files.push_back(world_partition_file{
                            plants_file,
                            foliage_moved(
                                std::move(tile_plants[static_cast<std::size_t>(row) * tiling->tiles + column]),
                                centre,
                                tile.centre)});
                        (*node_component(tile_root, "foliage"))["fields"]["instances"] = plants_file;
                    }
                    result.push_back(
                        scene_object_source{tile_guid + std::string{scene_object_extension}, copy.dump(4)});
                }
            }
        }
        return result;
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
        // The streamed terrains cut into a tile per cell, their maps read by path from the content.
        std::map<std::string, std::optional<std::vector<std::byte>>> read;
        const hlod_file_loader load_file = [&read, &content_root](const std::string& path,
                                                                  const std::string&) -> const std::vector<std::byte>*
        {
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
        std::vector<world_partition_file> tile_files;
        const std::optional<std::vector<scene_object_source>> tiled =
            cut_streamed_objects(*layout,
                                 read_scene_object_files(objects_scene),
                                 load_file,
                                 cells_directory + "/streamed",
                                 tile_files,
                                 &reason);
        if (!tiled)
        {
            return fail(error, std::string{world_path} + ": " + reason);
        }
        const std::vector<scene_object_source>& objects = *tiled;
        std::optional<world_partition> partition = partition_world(
            *layout, objects, bounds ? bounds : mesh_object_bounds(content_mesh_loader(content_root)), &reason);
        if (!partition)
        {
            return fail(error, std::string{world_path} + ": " + reason);
        }

        // The cells directory is the partition's own: written, then rid of what this partition did not write,
        // but for the meta file beside a scene or a terrain tile's map it wrote, which keeps its GUID across
        // partitions.
        const std::filesystem::path directory = content_root / core::os::utf8_path(cells_directory);
        std::set<std::filesystem::path> kept;
        std::error_code failure;
        std::filesystem::create_directories(directory, failure);
        if (failure)
        {
            return fail(error, "the cells directory " + cells_directory + " cannot be made: " + failure.message());
        }
        for (const world_partition_file& made : tile_files)
        {
            const std::filesystem::path file = content_root / core::os::utf8_path(made.path);
            std::filesystem::create_directories(file.parent_path(), failure);
            if (!core::os::write_file(file, made.bytes.data(), made.bytes.size(), &reason))
            {
                return fail(error, "the terrain tile " + made.path + " cannot be written: " + reason);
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
        std::vector<std::filesystem::path> stale;
        for (const std::filesystem::directory_entry& entry :
             std::filesystem::recursive_directory_iterator(directory, failure))
        {
            if (entry.is_regular_file() && !kept.contains(entry.path().lexically_normal()))
            {
                stale.push_back(entry.path());
            }
        }
        for (const std::filesystem::path& path : stale)
        {
            std::filesystem::remove(path, failure);
        }
        // The directories left empty, deepest first.
        std::vector<std::filesystem::path> directories;
        for (const std::filesystem::directory_entry& entry :
             std::filesystem::recursive_directory_iterator(directory, failure))
        {
            if (entry.is_directory())
            {
                directories.push_back(entry.path());
            }
        }
        std::sort(directories.rbegin(), directories.rend());
        for (const std::filesystem::path& path : directories)
        {
            if (std::filesystem::is_empty(path, failure))
            {
                std::filesystem::remove(path, failure);
            }
        }

        const std::string written = to_json(*layout);
        if (!core::os::write_file(world_file, written.data(), written.size(), &reason))
        {
            return fail(error, "the world " + std::string{world_path} + " cannot be written: " + reason);
        }
        return true;
    }
} // namespace assets
