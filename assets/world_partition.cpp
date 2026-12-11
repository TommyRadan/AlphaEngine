// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "world"

#include <assets/world_partition.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <system_error>
#include <tuple>
#include <utility>

#include <nlohmann/json.hpp>

#include <assets/gltf_importer.hpp>
#include <assets/mesh_generators.hpp>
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
        // The GUIDs of the object files of the split scene @p scene names into @p into.
        const auto objects_of = [&content_root](const std::string& scene, std::set<core::guid>& into)
        {
            if (scene.empty() || core::guid::parse(scene))
            {
                return;
            }
            std::vector<std::string> names;
            core::os::list_files(scene_objects_directory(content_root / core::os::utf8_path(scene)), names);
            for (const std::string& name : names)
            {
                if (!name.ends_with(scene_object_extension))
                {
                    continue;
                }
                const std::string_view stem =
                    std::string_view{name}.substr(0, name.size() - scene_object_extension.size());
                if (const std::optional<core::guid> id = core::guid::parse(stem))
                {
                    into.insert(*id);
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
        const std::vector<scene_object_source> objects = read_scene_object_files(objects_scene);
        std::optional<world_partition> partition = partition_world(
            *layout, objects, bounds ? bounds : mesh_object_bounds(content_mesh_loader(content_root)), &reason);
        if (!partition)
        {
            return fail(error, std::string{world_path} + ": " + reason);
        }

        // The cells directory is the partition's own: written, then rid of what this partition did not write,
        // but for the meta file beside a scene it wrote, which keeps the scene's GUID across partitions.
        const std::string cells_directory = world_cells_directory(world_path);
        const std::filesystem::path directory = content_root / core::os::utf8_path(cells_directory);
        std::set<std::filesystem::path> kept;
        std::error_code failure;
        std::filesystem::create_directories(directory, failure);
        if (failure)
        {
            return fail(error, "the cells directory " + cells_directory + " cannot be made: " + failure.message());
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
