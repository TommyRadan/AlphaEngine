// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "save"

#include <runtime/save_game.hpp>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <set>
#include <system_error>
#include <typeindex>
#include <unordered_map>
#include <utility>

#include <nlohmann/json.hpp>

#include <alpha/config.hpp>
#include <assets/asset_database.hpp>
#include <core/event_engine.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/save_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

#if ALPHA_WITH_SCRIPTING
#include <runtime/scripting/lua_behavior.hpp>
#endif

namespace runtime
{
    using json = nlohmann::ordered_json;

    struct save_document::contents
    {
        json document;
        // The format version the text was written in, before any migration.
        std::int64_t source_version{0};
    };

    // The implementation's access to a save's parsed contents.
    struct save_io
    {
        static const json& contents_of(const save_document& save)
        {
            return save.m_data->document;
        }

        static save_document make(json document, std::int64_t source_version)
        {
            auto data = std::make_shared<save_document::contents>();
            data->document = std::move(document);
            data->source_version = source_version;
            return save_document{std::move(data)};
        }
    };

    namespace
    {
        constexpr const char* k_format = "alphaengine.save";
        constexpr std::string_view k_slot_extension = ".save.json";

        // One component or behaviour of a node, by its save name.
        struct saved_object
        {
            std::string name;
            const type_info* type{nullptr};
            void* object{nullptr};
            behavior* logic{nullptr};
        };

        // Every registered component and behaviour of @p owner that a save
        // names: the saved component types, and every behaviour of a
        // registered type, named by type with "#<n>" for the n-th (from 1)
        // after the first of its type, so the names do not depend on which
        // types opt in.
        std::vector<saved_object> objects_of(node& owner)
        {
            const type_registry& registry = default_type_registry();
            const core::type_key behavior_type = core::type_key_of<behavior_component>();
            std::vector<saved_object> objects;
            for (const std::type_index type_index : owner.component_types())
            {
                if (core::type_key_of(type_index) == behavior_type)
                {
                    continue;
                }
                const type_info* info = registry.find(type_index);
                if (info != nullptr && info->category == type_category::component && info->saved)
                {
                    if (void* object = info->find(owner))
                    {
                        objects.push_back(saved_object{info->name, info, object, nullptr});
                    }
                }
            }
            if (const behavior_component* holder = owner.get_component<behavior_component>())
            {
                std::unordered_map<std::string, std::size_t> seen;
                for (std::size_t i = 0; i < holder->size(); ++i)
                {
                    behavior* logic = holder->at(i);
                    const type_info* info = registry.find(std::type_index{typeid(*logic)});
                    if (info == nullptr || info->category != type_category::behavior)
                    {
                        continue;
                    }
                    const std::size_t count = seen[info->name]++;
                    std::string name = count == 0 ? info->name : info->name + "#" + std::to_string(count);
                    objects.push_back(saved_object{std::move(name), info, dynamic_cast<void*>(logic), logic});
                }
            }
            return objects;
        }

        const engine_services* services_for(const scene& target)
        {
            return target.services();
        }

        json vec3_json(const core::math::vec3& value)
        {
            return json::array({value.x, value.y, value.z});
        }

        json quat_json(const core::math::quat& value)
        {
            return json::array({value.w, value.x, value.y, value.z});
        }

        std::optional<core::math::vec3> read_vec3(const json& value)
        {
            if (!value.is_array() || value.size() != 3 ||
                !std::all_of(value.begin(), value.end(), [](const json& n) { return n.is_number(); }))
            {
                return std::nullopt;
            }
            return core::math::vec3{value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
        }

        std::optional<core::math::quat> read_quat(const json& value)
        {
            if (!value.is_array() || value.size() != 4 ||
                !std::all_of(value.begin(), value.end(), [](const json& n) { return n.is_number(); }))
            {
                return std::nullopt;
            }
            return core::math::quat{
                value[0].get<float>(), value[1].get<float>(), value[2].get<float>(), value[3].get<float>()};
        }

        bool same_quat(const core::math::quat& a, const core::math::quat& b)
        {
            return a.w == b.w && a.x == b.x && a.y == b.y && a.z == b.z;
        }

        bool same_vec3(const core::math::vec3& a, const core::math::vec3& b)
        {
            return a.x == b.x && a.y == b.y && a.z == b.z;
        }

        // The fields of @p current (JSON text) that differ from @p baseline's.
        json changed_fields(std::string_view baseline, std::string_view current)
        {
            const json before = json::parse(baseline, nullptr, false);
            json after = json::parse(current, nullptr, false);
            if (!after.is_object())
            {
                return json::object();
            }
            if (!before.is_object())
            {
                return after;
            }
            json changed = json::object();
            for (auto it = after.begin(); it != after.end(); ++it)
            {
                const auto old = before.find(it.key());
                if (old == before.end() || *old != it.value())
                {
                    changed[it.key()] = it.value();
                }
            }
            return changed;
        }

        // The key a save names @p target by as a parent: the key the level
        // gave it, or its key now for a node the level did not give.
        std::string parent_key_of(const node& target)
        {
            if (const save_component* marker = const_cast<node&>(target).get_component<save_component>();
                marker != nullptr && marker->level != nullptr)
            {
                return marker->level->key;
            }
            return save_key_of(target);
        }

        // Calls @p visit on every node under @p root, depth first, parents
        // first, skipping nodes queued for destruction; @p visit returns
        // whether to descend into the node's children.
        template<typename Visit>
        void walk(node& root, Visit&& visit)
        {
            for (node* child : root.children())
            {
                if (child->is_destroy_pending())
                {
                    continue;
                }
                if (visit(*child))
                {
                    walk(*child, visit);
                }
            }
        }

#if ALPHA_WITH_SCRIPTING
        // The script state @p object hands over from its on_save, as JSON, or null.
        json script_state_of(const saved_object& object)
        {
            const auto* script = dynamic_cast<const lua_behavior*>(object.logic);
            if (script == nullptr)
            {
                return nullptr;
            }
            const std::optional<std::string> state = const_cast<lua_behavior*>(script)->save_state();
            if (!state.has_value())
            {
                return nullptr;
            }
            json parsed = json::parse(*state, nullptr, false);
            return parsed.is_discarded() ? json(nullptr) : parsed;
        }
#endif

        // The script states of @p owner's behaviours, as a save's "objects".
        json script_states(node& owner)
        {
            json objects = json::array();
#if ALPHA_WITH_SCRIPTING
            for (const saved_object& object : objects_of(owner))
            {
                json state = script_state_of(object);
                if (!state.is_null())
                {
                    objects.push_back(json{{"name", object.name}, {"state", std::move(state)}});
                }
            }
#else
            (void)owner;
#endif
            return objects;
        }

        // The entry of a node the level gave, holding what differs from the
        // level; null when nothing does.
        json node_difference(node& target, const save_component& marker)
        {
            const save_baseline& level = *marker.level;
            const engine_services* services = target.scene() != nullptr ? services_for(*target.scene()) : nullptr;
            json entry = json::object();
            entry["key"] = level.key;
            bool changed = false;
            if (marker.transform)
            {
                const core::math::vec3 position = target.transform.get_position();
                const core::math::quat rotation = target.transform.get_quaternion();
                const core::math::vec3 scale = target.transform.get_scale();
                if (!same_vec3(position, level.position))
                {
                    entry["position"] = vec3_json(position);
                    changed = true;
                }
                if (!same_quat(rotation, level.rotation))
                {
                    entry["rotation"] = quat_json(rotation);
                    changed = true;
                }
                if (!same_vec3(scale, level.scale))
                {
                    entry["scale"] = vec3_json(scale);
                    changed = true;
                }
            }
            if (marker.active && target.is_active() != level.active)
            {
                entry["active"] = target.is_active();
                changed = true;
            }
            json objects = json::array();
            for (const saved_object& object : objects_of(target))
            {
                json item = json::object();
                item["name"] = object.name;
                if (object.type->saved)
                {
                    const std::string current = save_object_fields(*object.type, object.object, services);
                    const auto before = std::find_if(level.objects.begin(),
                                                     level.objects.end(),
                                                     [&object](const auto& held) { return held.first == object.name; });
                    json fields = before != level.objects.end() ? changed_fields(before->second, current)
                                                                : json::parse(current, nullptr, false);
                    if (fields.is_object() && !fields.empty())
                    {
                        item["fields"] = std::move(fields);
                    }
                }
#if ALPHA_WITH_SCRIPTING
                json state = script_state_of(object);
                if (!state.is_null())
                {
                    item["state"] = std::move(state);
                }
#endif
                if (item.size() > 1)
                {
                    objects.push_back(std::move(item));
                }
            }
            if (!objects.empty())
            {
                entry["objects"] = std::move(objects);
                changed = true;
            }
            return changed ? entry : json(nullptr);
        }

        // A node the level did not give, saved whole with everything below it.
        json spawned_entry(node& target, const node& scene_root)
        {
            json entry = json::object();
            const node* parent = target.parent();
            entry["parent"] = parent == nullptr || parent == &scene_root ? json(nullptr) : json(parent_key_of(*parent));
            const json document = json::parse(save_subtree(target).to_string(), nullptr, false);
            entry["document"] = document;
            json states = json::array();
            std::size_t index = 0;
            const auto collect = [&states, &index](node& current)
            {
                json objects = script_states(current);
                if (!objects.empty())
                {
                    states.push_back(json{{"node", index}, {"objects", std::move(objects)}});
                }
                ++index;
            };
            collect(target);
            walk(target,
                 [&collect](node& current)
                 {
                     collect(current);
                     return true;
                 });
            if (!states.empty())
            {
                entry["states"] = std::move(states);
            }
            return entry;
        }

        json capture_scene(scene& target, bool active)
        {
            json entry = json::object();
            json level = json::object();
            const std::string path = core::os::path_to_utf8(target.source_path());
            level["path"] = path;
            const engine_services* services = services_for(target);
            if (services != nullptr && services->asset_database != nullptr)
            {
                if (const std::optional<core::guid> id = referenced_guid(*services->asset_database, path))
                {
                    level["guid"] = id->to_string();
                }
            }
            entry["level"] = std::move(level);
            entry["active"] = active;

            json nodes = json::array();
            json spawned = json::array();
            std::set<std::string, std::less<>> live;
            walk(target.root,
                 [&](node& current)
                 {
                     save_component* marker = current.get_component<save_component>();
                     if (marker == nullptr)
                     {
                         return true;
                     }
                     if (marker->level == nullptr)
                     {
                         spawned.push_back(spawned_entry(current, target.root));
                         return false;
                     }
                     live.insert(marker->level->key);
                     json difference = node_difference(current, *marker);
                     if (!difference.is_null())
                     {
                         nodes.push_back(std::move(difference));
                     }
                     return true;
                 });
            json removed = json::array();
            for (const std::string& key : target.level_save_keys())
            {
                if (!live.contains(key))
                {
                    removed.push_back(key);
                }
            }
            entry["nodes"] = std::move(nodes);
            entry["removed"] = std::move(removed);
            entry["spawned"] = std::move(spawned);
            return entry;
        }

        // The node of @p target whose save key is @p key: one the level gave
        // under that key, else the node at that path of names.
        node*
        resolve_key(scene& target, const std::unordered_map<std::string, node*>& level_nodes, const std::string& key)
        {
            if (const auto found = level_nodes.find(key); found != level_nodes.end())
            {
                return found->second;
            }
            node* current = &target.root;
            std::size_t start = 0;
            while (current != nullptr && start <= key.size())
            {
                const std::size_t slash = key.find('/', start);
                std::string segment = key.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
                std::size_t occurrence = 0;
                if (const std::size_t hash = segment.rfind('#'); hash != std::string::npos)
                {
                    const std::string digits = segment.substr(hash + 1);
                    if (!digits.empty() &&
                        std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; }))
                    {
                        occurrence = static_cast<std::size_t>(std::stoull(digits));
                        segment.resize(hash);
                    }
                }
                node* next = nullptr;
                std::size_t seen = 0;
                for (node* child : current->children())
                {
                    if (child->is_destroy_pending() || child->name().view() != segment)
                    {
                        continue;
                    }
                    if (seen++ == occurrence)
                    {
                        next = child;
                        break;
                    }
                }
                current = next;
                if (slash == std::string::npos)
                {
                    return current;
                }
                start = slash + 1;
            }
            return nullptr;
        }

        // Hands each script of @p owner named in @p objects its saved state.
        void restore_states(node& owner, const json& objects, std::int64_t game_version)
        {
#if ALPHA_WITH_SCRIPTING
            if (!objects.is_array())
            {
                return;
            }
            const std::vector<saved_object> present = objects_of(owner);
            for (const json& item : objects)
            {
                if (!item.is_object() || !item.contains("state") || !item.value("name", json()).is_string())
                {
                    continue;
                }
                const std::string name = item["name"].get<std::string>();
                const auto found = std::find_if(present.begin(),
                                                present.end(),
                                                [&name](const saved_object& object) { return object.name == name; });
                auto* script = found != present.end() ? dynamic_cast<lua_behavior*>(found->logic) : nullptr;
                if (script == nullptr)
                {
                    LOG_WRN("save load: node '%s' has no script '%s'; its state is skipped",
                            std::string{owner.name().view()}.c_str(),
                            name.c_str());
                    continue;
                }
                script->restore_state(item["state"].dump(), game_version);
            }
#else
            (void)owner;
            (void)objects;
            (void)game_version;
#endif
        }

        void apply_difference(node& target, const json& entry, std::int64_t game_version)
        {
            const engine_services* services = target.scene() != nullptr ? services_for(*target.scene()) : nullptr;
            const std::string label = entry.value("key", std::string{});
            if (const auto position = entry.find("position"); position != entry.end())
            {
                if (const auto value = read_vec3(*position))
                {
                    target.transform.set_position(*value);
                }
            }
            if (const auto rotation = entry.find("rotation"); rotation != entry.end())
            {
                if (const auto value = read_quat(*rotation))
                {
                    target.transform.set_quaternion_exact(*value);
                }
            }
            if (const auto scale = entry.find("scale"); scale != entry.end())
            {
                if (const auto value = read_vec3(*scale))
                {
                    target.transform.set_scale(*value);
                }
            }
            if (const auto active = entry.find("active"); active != entry.end() && active->is_boolean())
            {
                target.set_active(active->get<bool>());
            }
            const auto objects = entry.find("objects");
            if (objects == entry.end() || !objects->is_array())
            {
                return;
            }
            const type_registry& registry = default_type_registry();
            for (const json& item : *objects)
            {
                if (!item.is_object() || !item.contains("fields") || !item.value("name", json()).is_string())
                {
                    continue;
                }
                const std::string name = item["name"].get<std::string>();
                const std::string fields = item["fields"].dump();
                std::string where = "save load: node '";
                where += label;
                where += "', ";
                where += name;
                const std::vector<saved_object> present = objects_of(target);
                const auto found = std::find_if(present.begin(),
                                                present.end(),
                                                [&name](const saved_object& object) { return object.name == name; });
                if (found != present.end())
                {
                    load_object_fields(*found->type, found->object, fields, services, where);
                    continue;
                }
                const type_info* type = registry.find(std::string_view{name});
                if (type != nullptr && type->category == type_category::component && type->attach)
                {
                    type->attach(target,
                                 [&](void* component)
                                 { return load_object_fields(*type, component, fields, services, where); });
                    continue;
                }
                LOG_WRN("%s: the node has no such component or behaviour; skipped", where.c_str());
            }
            restore_states(target, *objects, game_version);
        }

        // Hands the scripts of a spawned subtree their states, by their
        // nodes' place in it, depth first.
        void apply_spawned_states(const std::vector<node*>& tops, const json& states, std::int64_t game_version)
        {
            if (!states.is_array())
            {
                return;
            }
            std::vector<node*> order;
            for (node* top : tops)
            {
                order.push_back(top);
                walk(*top,
                     [&order](node& current)
                     {
                         order.push_back(&current);
                         return true;
                     });
            }
            for (const json& item : states)
            {
                const json index = item.value("node", json());
                if (!index.is_number_unsigned() || index.get<std::size_t>() >= order.size())
                {
                    continue;
                }
                restore_states(*order[index.get<std::size_t>()], item.value("objects", json()), game_version);
            }
        }

        // Applies @p entry, a scene of a save, to @p target, its level just loaded.
        void apply_scene(scene& target, const json& entry, std::int64_t game_version)
        {
            std::unordered_map<std::string, node*> level_nodes;
            walk(target.root,
                 [&level_nodes](node& current)
                 {
                     if (const save_component* marker = current.get_component<save_component>();
                         marker != nullptr && marker->level != nullptr)
                     {
                         level_nodes.emplace(marker->level->key, &current);
                     }
                     return true;
                 });
            const std::string level = core::os::path_to_utf8(target.source_path());

            if (const auto removed = entry.find("removed"); removed != entry.end() && removed->is_array())
            {
                for (const json& key : *removed)
                {
                    if (!key.is_string())
                    {
                        continue;
                    }
                    if (node* gone = resolve_key(target, level_nodes, key.get<std::string>()))
                    {
                        target.destroy_node(*gone);
                    }
                }
            }
            if (const auto nodes = entry.find("nodes"); nodes != entry.end() && nodes->is_array())
            {
                for (const json& item : *nodes)
                {
                    if (!item.is_object() || !item.value("key", json()).is_string())
                    {
                        continue;
                    }
                    const std::string key = item["key"].get<std::string>();
                    node* found = resolve_key(target, level_nodes, key);
                    if (found == nullptr || found->is_destroy_pending())
                    {
                        LOG_WRN("save load: %s has no node '%s' any more; its state is skipped",
                                level.c_str(),
                                key.c_str());
                        continue;
                    }
                    apply_difference(*found, item, game_version);
                }
            }
            if (const auto spawned = entry.find("spawned"); spawned != entry.end() && spawned->is_array())
            {
                for (const json& item : *spawned)
                {
                    if (!item.is_object() || !item.contains("document"))
                    {
                        continue;
                    }
                    node* parent = &target.root;
                    if (const json key = item.value("parent", json()); key.is_string())
                    {
                        parent = resolve_key(target, level_nodes, key.get<std::string>());
                        if (parent == nullptr)
                        {
                            LOG_WRN("save load: %s has no node '%s' to build a saved node under; it is built "
                                    "at the top",
                                    level.c_str(),
                                    key.get<std::string>().c_str());
                            parent = &target.root;
                        }
                    }
                    std::string error;
                    const std::optional<scene_document> document =
                        scene_document::parse(item["document"].dump(), &error);
                    if (!document.has_value())
                    {
                        LOG_WRN("save load: a saved node of %s is not a scene document (%s); skipped",
                                level.c_str(),
                                error.c_str());
                        continue;
                    }
                    const std::vector<node*> tops = instantiate(*document, *parent);
                    apply_spawned_states(tops, item.value("states", json()), game_version);
                }
            }
            target.apply_deferred();
        }

        // Migrates @p document, of format version @p version, to the
        // current version. Version 1 is the first; a later one adds its step
        // here, so an older save keeps loading.
        void migrate(json& document, std::int64_t version)
        {
            (void)version;
            document["version"] = save_document::k_version;
        }

        bool write_text(const std::filesystem::path& path, const std::string& text, std::string& error)
        {
            return core::default_vfs().write_text_file(path, text, &error);
        }

        std::filesystem::path temporary_path(const std::filesystem::path& path)
        {
            std::filesystem::path temporary = path;
            temporary += ".tmp";
            return temporary;
        }
    } // namespace

    std::string save_key_of(const node& target)
    {
        if (const save_component* marker = const_cast<node&>(target).get_component<save_component>();
            marker != nullptr && !marker->id.empty())
        {
            return marker->id;
        }
        std::vector<std::string> segments;
        for (const node* current = &target; current != nullptr && current->parent() != nullptr;
             current = current->parent())
        {
            std::string segment{current->name().view()};
            std::size_t earlier = 0;
            for (const node* sibling : current->parent()->children())
            {
                if (sibling == current)
                {
                    break;
                }
                if (sibling->name() == current->name())
                {
                    ++earlier;
                }
            }
            if (earlier > 0)
            {
                segment += "#" + std::to_string(earlier);
            }
            segments.push_back(std::move(segment));
        }
        std::string key;
        for (auto it = segments.rbegin(); it != segments.rend(); ++it)
        {
            key += key.empty() ? *it : "/" + *it;
        }
        return key;
    }

    void mark_save_baseline(scene& target)
    {
        const engine_services* services = services_for(target);
        std::vector<std::string> keys;
        walk(target.root,
             [&](node& current)
             {
                 save_component* marker = current.get_component<save_component>();
                 if (marker == nullptr)
                 {
                     return true;
                 }
                 auto baseline = std::make_shared<save_baseline>();
                 baseline->key = save_key_of(current);
                 baseline->position = current.transform.get_position();
                 baseline->rotation = current.transform.get_quaternion();
                 baseline->scale = current.transform.get_scale();
                 baseline->active = current.is_active();
                 for (const saved_object& object : objects_of(current))
                 {
                     if (object.type->saved)
                     {
                         baseline->objects.emplace_back(object.name,
                                                        save_object_fields(*object.type, object.object, services));
                     }
                 }
                 keys.push_back(baseline->key);
                 marker->level = std::move(baseline);
                 return true;
             });
        target.set_level_save_keys(std::move(keys));
    }

    save_document::save_document(std::shared_ptr<const contents> data) : m_data{std::move(data)} {}

    std::optional<save_document> save_document::parse(std::string_view text, std::string* error)
    {
        const auto fail = [error](std::string reason) -> std::optional<save_document>
        {
            if (error != nullptr)
            {
                *error = std::move(reason);
            }
            return std::nullopt;
        };
        json document = json::parse(text, nullptr, false);
        if (document.is_discarded())
        {
            return fail("not JSON");
        }
        if (!document.is_object() || document.value("format", json()) != json(k_format))
        {
            return fail(std::string{"not a save (no \"format\": \""} + k_format + "\")");
        }
        const json version = document.value("version", json());
        if (!version.is_number_integer() || version.get<std::int64_t>() < 1)
        {
            return fail("no valid \"version\"");
        }
        const std::int64_t source_version = version.get<std::int64_t>();
        if (source_version > k_version)
        {
            return fail("format version " + std::to_string(source_version) + " is newer than this build reads (" +
                        std::to_string(k_version) + ")");
        }
        if (!document.value("scenes", json()).is_array())
        {
            return fail("no \"scenes\" array");
        }
        if (source_version < k_version)
        {
            migrate(document, source_version);
        }
        return save_io::make(std::move(document), source_version);
    }

    std::string save_document::to_string() const
    {
        return m_data->document.dump(4, ' ', false, json::error_handler_t::replace) + "\n";
    }

    std::int64_t save_document::source_version() const noexcept
    {
        return m_data->source_version;
    }

    std::int64_t save_document::game_version() const noexcept
    {
        const json& document = m_data->document;
        const auto found = document.find("game_version");
        return found != document.end() && found->is_number_integer() ? found->get<std::int64_t>() : 1;
    }

    std::vector<std::string> save_document::levels() const
    {
        std::vector<std::string> levels;
        for (const json& entry : m_data->document["scenes"])
        {
            const json level = entry.is_object() ? entry.value("level", json()) : json();
            levels.push_back(level.is_object() ? level.value("path", std::string{}) : std::string{});
        }
        return levels;
    }

    std::optional<std::string> save_document::section(std::string_view name) const
    {
        const json& document = m_data->document;
        const auto data = document.find("data");
        if (data == document.end() || !data->is_object())
        {
            return std::nullopt;
        }
        const auto found = data->find(std::string{name});
        if (found == data->end() || !found->is_string())
        {
            return std::nullopt;
        }
        return found->get<std::string>();
    }

    save_games::save_games() = default;

    save_games::~save_games() = default;

    void save_games::init(const engine_services& services, std::filesystem::path directory)
    {
        m_services = &services;
        m_directory = std::move(directory);
        if (services.systems != nullptr)
        {
            m_system = services.systems->add(
                stage::update,
                "save_games",
                [this](const frame_time&) { poll(); },
                system_options{.order = engine_order::save_games, .while_paused = true});
        }
    }

    void save_games::quit()
    {
        flush();
        m_system = {};
        m_services = nullptr;
    }

    const std::filesystem::path& save_games::directory() const noexcept
    {
        return m_directory;
    }

    void save_games::set_directory(std::filesystem::path directory)
    {
        m_directory = std::move(directory);
    }

    std::int64_t save_games::game_version() const noexcept
    {
        return m_game_version;
    }

    void save_games::set_game_version(std::int64_t version) noexcept
    {
        m_game_version = version;
    }

    void save_games::set_section(std::string name, section_writer write, section_reader read)
    {
        m_sections[std::move(name)] = section{std::move(write), std::move(read)};
    }

    bool save_games::remove_section(std::string_view name)
    {
        const auto found = m_sections.find(name);
        if (found == m_sections.end())
        {
            return false;
        }
        m_sections.erase(found);
        return true;
    }

    save_document save_games::capture() const
    {
        json document = json::object();
        document["format"] = k_format;
        document["version"] = save_document::k_version;
        document["game_version"] = m_game_version;
        json scenes = json::array();
        if (m_services != nullptr && m_services->scenes != nullptr)
        {
            scene_manager& manager = *m_services->scenes;
            for (std::size_t i = 0; i < manager.scene_count(); ++i)
            {
                scene& target = manager.scene_at(i);
                if (&target == &manager.persistent_scene() || target.source_path().empty())
                {
                    continue;
                }
                scenes.push_back(capture_scene(target, &target == &manager.active_scene()));
            }
        }
        document["scenes"] = std::move(scenes);
        json data = json::object();
        for (const auto& [name, held] : m_sections)
        {
            if (held.write)
            {
                data[name] = held.write();
            }
        }
        document["data"] = std::move(data);
        return save_io::make(std::move(document), save_document::k_version);
    }

    bool save_games::restore(const save_document& save, std::string* error)
    {
        const auto fail = [error](std::string reason)
        {
            LOG_ERR("save load: %s", reason.c_str());
            if (error != nullptr)
            {
                *error = std::move(reason);
            }
            return false;
        };
        if (m_services == nullptr || m_services->scenes == nullptr)
        {
            return fail("the save games have no scenes to load into");
        }
        scene_manager& scenes = *m_services->scenes;
        const json& document = save_io::contents_of(save);
        const std::int64_t game_version = save.game_version();
        scene* active = nullptr;
        bool first = true;
        for (const json& entry : document["scenes"])
        {
            const json level = entry.is_object() ? entry.value("level", json()) : json();
            if (!level.is_object() || !level.value("path", json()).is_string())
            {
                LOG_WRN("save load: a saved scene names no level; skipped");
                continue;
            }
            const std::string path = level["path"].get<std::string>();
            scene* loaded = nullptr;
            const std::optional<core::guid> id = core::guid::parse(level.value("guid", std::string{}));
            if (id.has_value() && m_services->asset_database != nullptr &&
                m_services->asset_database->path_of(*id).has_value())
            {
                loaded = load_scene(scenes, *id, !first);
            }
            else
            {
                loaded = load_scene(scenes, core::os::utf8_path(path), !first);
            }
            if (loaded == nullptr)
            {
                if (first)
                {
                    return fail("the level " + path + " did not load");
                }
                continue;
            }
            first = false;
            apply_scene(*loaded, entry, game_version);
            if (entry.value("active", false))
            {
                active = loaded;
            }
        }
        if (first)
        {
            return fail("the save holds no level");
        }
        if (active != nullptr)
        {
            scenes.set_active_scene(*active);
        }
        if (const auto data = document.find("data"); data != document.end() && data->is_object())
        {
            for (const auto& [name, held] : m_sections)
            {
                const auto found = data->find(name);
                if (found != data->end() && found->is_string() && held.read)
                {
                    held.read(found->get_ref<const std::string&>(), game_version);
                }
            }
        }
        return true;
    }

    bool save_games::valid_slot(std::string_view slot) noexcept
    {
        return !slot.empty() && slot.size() <= 64 &&
               std::all_of(slot.begin(),
                           slot.end(),
                           [](char c) {
                               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                                      c == '_' || c == '-';
                           });
    }

    std::filesystem::path save_games::slot_path(std::string_view slot) const
    {
        return m_directory / core::os::utf8_path(std::string{slot} + std::string{k_slot_extension});
    }

    bool save_games::exists(std::string_view slot) const
    {
        std::error_code ignored;
        return valid_slot(slot) && std::filesystem::is_regular_file(slot_path(slot), ignored);
    }

    std::vector<std::string> save_games::slots() const
    {
        std::vector<std::string> names;
        std::error_code error;
        for (std::filesystem::directory_iterator it{m_directory, error}, end; !error && it != end; it.increment(error))
        {
            const std::string file = core::os::path_to_utf8(it->path().filename());
            if (file.size() > k_slot_extension.size() && file.ends_with(k_slot_extension))
            {
                std::string slot = file.substr(0, file.size() - k_slot_extension.size());
                if (valid_slot(slot) && it->is_regular_file())
                {
                    names.push_back(std::move(slot));
                }
            }
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    bool save_games::remove(std::string_view slot)
    {
        std::error_code error;
        return valid_slot(slot) && std::filesystem::remove(slot_path(slot), error) && !error;
    }

    bool save_games::save(std::string_view slot, completion done)
    {
        if (!valid_slot(slot))
        {
            LOG_ERR("save: '%.*s' is not a valid slot name", static_cast<int>(slot.size()), slot.data());
            return false;
        }
        request pending;
        pending.operation = save_operation::save;
        pending.slot = std::string{slot};
        pending.text = capture().to_string();
        pending.done = std::move(done);
        m_requests.push_back(std::move(pending));
        return true;
    }

    bool save_games::load(std::string_view slot, completion done)
    {
        if (!valid_slot(slot))
        {
            LOG_ERR("save load: '%.*s' is not a valid slot name", static_cast<int>(slot.size()), slot.data());
            return false;
        }
        request pending;
        pending.operation = save_operation::load;
        pending.slot = std::string{slot};
        pending.done = std::move(done);
        m_requests.push_back(std::move(pending));
        return true;
    }

    bool save_games::busy() const noexcept
    {
        return !m_requests.empty();
    }

    void save_games::start(request& pending)
    {
        pending.started = true;
        const std::filesystem::path path = slot_path(pending.slot);
        core::async_io* io = m_services != nullptr ? m_services->io : nullptr;
        if (pending.operation == save_operation::save)
        {
            const std::filesystem::path temporary = temporary_path(path);
            if (io != nullptr)
            {
                std::vector<std::byte> bytes(pending.text.size());
                std::memcpy(bytes.data(), pending.text.data(), pending.text.size());
                pending.text.clear();
                pending.ticket = io->write({.path = temporary, .bytes = std::move(bytes)});
                return;
            }
            pending.ok = write_text(temporary, pending.text, pending.error);
            pending.text.clear();
            return;
        }
        if (io != nullptr)
        {
            pending.ticket = io->read({.path = path});
            return;
        }
        pending.ok = core::default_vfs().read_text_file(path, pending.text, &pending.error);
    }

    void save_games::finish(request& pending)
    {
        save_finished result{.slot = pending.slot, .operation = pending.operation};
        bool ok = pending.ok;
        std::string error = pending.error;
        if (pending.ticket.valid())
        {
            ok = pending.ticket.status() == core::io_status::done;
            error = pending.ticket.error();
            if (ok && pending.operation == save_operation::load)
            {
                const std::vector<std::byte> bytes = pending.ticket.take_bytes();
                pending.text.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            }
        }
        const std::filesystem::path path = slot_path(pending.slot);
        if (pending.operation == save_operation::save)
        {
            if (ok)
            {
                std::error_code renamed;
                std::filesystem::rename(temporary_path(path), path, renamed);
                ok = !renamed;
                error = renamed ? "could not replace the slot: " + renamed.message() : std::string{};
            }
            if (ok)
            {
                LOG_INF("Saved slot '%s' to %s", pending.slot.c_str(), core::os::path_to_utf8(path).c_str());
            }
            else
            {
                LOG_ERR("save: slot '%s' was not written: %s", pending.slot.c_str(), error.c_str());
            }
        }
        else
        {
            if (!ok)
            {
                error = "no save in slot '" + pending.slot + "'" + (error.empty() ? "" : ": " + error);
                LOG_ERR("save load: %s", error.c_str());
            }
            else if (const std::optional<save_document> save = save_document::parse(pending.text, &error))
            {
                ok = restore(*save, &error);
                if (ok)
                {
                    LOG_INF("Loaded slot '%s'", pending.slot.c_str());
                }
            }
            else
            {
                ok = false;
                error = "slot '" + pending.slot + "' is corrupt: " + error;
                LOG_ERR("save load: %s", error.c_str());
            }
        }
        result.ok = ok;
        result.error = ok ? std::string{} : error;
        report(result, pending.done);
    }

    void save_games::report(const save_finished& result, const completion& done)
    {
        if (done)
        {
            done(result);
        }
        if (m_services != nullptr && m_services->events != nullptr)
        {
            m_services->events->emit<save_finished>(result);
        }
    }

    void save_games::poll()
    {
        // One request at a time, in the order they were made: a load after
        // a save of the same slot reads what the save wrote.
        while (!m_requests.empty())
        {
            if (!m_requests.front().started)
            {
                start(m_requests.front());
            }
            if (m_requests.front().ticket.valid() && !m_requests.front().ticket.ready())
            {
                return;
            }
            request pending = std::move(m_requests.front());
            m_requests.erase(m_requests.begin());
            finish(pending);
        }
    }

    void save_games::flush()
    {
        while (!m_requests.empty())
        {
            poll();
            if (!m_requests.empty())
            {
                m_requests.front().ticket.wait();
            }
        }
    }
} // namespace runtime
