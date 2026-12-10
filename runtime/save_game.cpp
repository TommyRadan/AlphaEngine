// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "save"

#include <runtime/save_game.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <exception>
#include <set>
#include <system_error>
#include <typeindex>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <nlohmann/json.hpp>

#include <alpha/config.hpp>
#include <assets/asset_database.hpp>
#include <assets/world_layout.hpp>
#include <core/event_engine.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <platform/platform.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/save_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/scene_state.hpp>
#include <runtime/world_streaming.hpp>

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
        constexpr std::string_view k_script_prefix = "lua_behavior:";

        // One component or behaviour of a node, by its save name.
        struct saved_object
        {
            std::string name;
            const type_info* type{nullptr};
            void* object{nullptr};
            behavior* logic{nullptr};
            // The index of the behaviour in its node's behaviour component.
            std::size_t index{0};
        };

        // The script a behaviour runs, for its save name; empty for a
        // behaviour that is not a script.
        std::string script_of(const behavior* logic)
        {
#if ALPHA_WITH_SCRIPTING
            if (const auto* script = dynamic_cast<const lua_behavior*>(logic))
            {
                return script->script();
            }
#else
            (void)logic;
#endif
            return {};
        }

        // The objects of @p owner a save names: each component of a saved
        // type and each behaviour of a registered type, named by type (a
        // script by its script) with "#<n>" for the n-th (from 1) after the
        // first of one name.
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
                        objects.push_back(saved_object{info->name, info, object, nullptr, 0});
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
                    const std::string script = script_of(logic);
                    std::string base = script.empty() ? info->name : std::string{k_script_prefix} + script;
                    const std::size_t count = seen[base]++;
                    if (count > 0)
                    {
                        base += "#" + std::to_string(count);
                    }
                    objects.push_back(saved_object{std::move(base), info, dynamic_cast<void*>(logic), logic, i});
                }
            }
            return objects;
        }

        const saved_object* find_object(const std::vector<saved_object>& objects, std::string_view name)
        {
            const auto found = std::find_if(
                objects.begin(), objects.end(), [name](const saved_object& object) { return object.name == name; });
            return found != objects.end() ? &*found : nullptr;
        }

        json vec3_json(const core::math::vec3& value)
        {
            return json::array({value.x, value.y, value.z});
        }

        json quat_json(const core::math::quat& value)
        {
            return json::array({value.w, value.x, value.y, value.z});
        }

        bool numbers_of(const json& value, std::size_t count)
        {
            return value.is_array() && value.size() == count &&
                   std::all_of(value.begin(), value.end(), [](const json& n) { return n.is_number(); });
        }

        core::math::dvec3 read_position(const json& value)
        {
            return core::math::dvec3{value[0].get<double>(), value[1].get<double>(), value[2].get<double>()};
        }

        json position_json(const core::math::dvec3& value)
        {
            return json::array({value.x, value.y, value.z});
        }

        core::math::vec3 read_vec3(const json& value)
        {
            return core::math::vec3{value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
        }

        core::math::quat read_quat(const json& value)
        {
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

        // @p name with the characters a save key gives a meaning escaped.
        std::string escape_segment(std::string_view name)
        {
            std::string escaped;
            for (const char c : name)
            {
                if (c == '/' || c == '#' || c == '\\' || c == '@')
                {
                    escaped += '\\';
                }
                escaped += c;
            }
            return escaped;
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

        // The nodes the level gave @p target, by node and by key.
        struct level_index
        {
            std::unordered_map<const node*, const scene::level_node*> by_node;
            std::unordered_map<std::string, node*> by_key;
        };

        level_index index_level(const scene& target)
        {
            level_index index;
            for (const scene::level_node& entry : target.level_nodes())
            {
                if (node* found = entry.node.get(); found != nullptr && !found->is_destroy_pending())
                {
                    index.by_node.emplace(found, &entry);
                    index.by_key.emplace(entry.key, found);
                }
            }
            return index;
        }

        // What a capture met that fails it; the first problem is kept.
        struct capture_state
        {
            const engine_services* services{nullptr};
            // The game data version the difference is written in; a script state of another carries its own.
            std::int64_t game_version{1};
            std::string error;
        };

        // The script state @p object hands over from its on_save, as JSON,
        // or null, into @p item's "state", with its "game_version" when it
        // was written in another version than @p state's (a restored state
        // its script has not started to take); false (the problem in
        // @p state) when the hook failed.
        bool script_state_of(const saved_object& object, json& item, capture_state& state)
        {
            json out = nullptr;
#if ALPHA_WITH_SCRIPTING
            auto* script = dynamic_cast<lua_behavior*>(object.logic);
            if (script == nullptr)
            {
                return true;
            }
            std::optional<std::string> saved;
            std::string error;
            if (!script->save_state(saved, error))
            {
                if (state.error.empty())
                {
                    state.error = error;
                }
                return false;
            }
            if (saved.has_value())
            {
                out = json::parse(*saved, nullptr, false);
                if (out.is_discarded())
                {
                    out = nullptr;
                }
            }
            if (!out.is_null())
            {
                item["state"] = std::move(out);
                if (const std::optional<std::int64_t> version = script->pending_game_version();
                    version && *version != state.game_version)
                {
                    item["game_version"] = *version;
                }
            }
#else
            (void)object;
            (void)item;
            (void)state;
#endif
            return true;
        }

        // The script states of @p owner's behaviours, as a save's "objects".
        json script_states(node& owner, capture_state& state)
        {
            json objects = json::array();
            for (const saved_object& object : objects_of(owner))
            {
                json item = json{{"name", object.name}};
                if (script_state_of(object, item, state) && item.contains("state"))
                {
                    objects.push_back(std::move(item));
                }
            }
            return objects;
        }

        // The entry of a node the level gave, holding what differs from the
        // level (everything, for one marked only at run time); null when
        // nothing does.
        json node_difference(node& target, const save_component& marker, const std::string& key, capture_state& state)
        {
            const save_baseline* level = marker.level.get();
            json entry = json::object();
            entry["key"] = key;
            bool changed = false;
            if (level == nullptr)
            {
                const type_info* marker_type = default_type_registry().find(std::string_view{"save"});
                entry["marker"] = marker_type != nullptr
                                      ? json::parse(save_object_fields(*marker_type, &marker, state.services))
                                      : json::object();
                changed = true;
            }
            if (marker.transform)
            {
                const core::math::dvec3 position = target.transform.get_position();
                const core::math::quat rotation = target.transform.get_quaternion();
                const core::math::vec3 scale = target.transform.get_scale();
                if (level == nullptr || position != level->position)
                {
                    entry["position"] = position_json(position);
                    changed = true;
                }
                if (level == nullptr || !same_quat(rotation, level->rotation))
                {
                    entry["rotation"] = quat_json(rotation);
                    changed = true;
                }
                if (level == nullptr || !same_vec3(scale, level->scale))
                {
                    entry["scale"] = vec3_json(scale);
                    changed = true;
                }
            }
            if (marker.active && (level == nullptr || target.is_active() != level->active))
            {
                entry["active"] = target.is_active();
                changed = true;
            }
            const std::vector<saved_object> present = objects_of(target);
            json objects = json::array();
            for (const saved_object& object : present)
            {
                json item = json::object();
                item["name"] = object.name;
                item["type"] = object.type->name;
                const bool added =
                    level != nullptr &&
                    std::find(level->names.begin(), level->names.end(), object.name) == level->names.end();
                if (added)
                {
                    item["added"] = true;
                }
                if (object.type->saved || added || level == nullptr)
                {
                    const std::string current = save_object_fields(*object.type, object.object, state.services);
                    const std::string* before = nullptr;
                    if (level != nullptr && !added)
                    {
                        for (const auto& [name, fields] : level->objects)
                        {
                            if (name == object.name)
                            {
                                before = &fields;
                            }
                        }
                    }
                    json fields =
                        before != nullptr ? changed_fields(*before, current) : json::parse(current, nullptr, false);
                    if (fields.is_object() && !fields.empty())
                    {
                        item["fields"] = std::move(fields);
                    }
                }
                if (!script_state_of(object, item, state))
                {
                    return nullptr;
                }
                if (added || item.contains("fields") || item.contains("state"))
                {
                    objects.push_back(std::move(item));
                }
            }
            if (!objects.empty())
            {
                entry["objects"] = std::move(objects);
                changed = true;
            }
            if (level != nullptr)
            {
                json removed = json::array();
                for (const std::string& name : level->names)
                {
                    if (find_object(present, name) == nullptr)
                    {
                        removed.push_back(name);
                    }
                }
                if (!removed.empty())
                {
                    entry["removed_objects"] = std::move(removed);
                    changed = true;
                }
            }
            return changed ? entry : json(nullptr);
        }

        // A node the level did not give, saved whole with everything below it.
        json spawned_entry(node& target, const node& scene_root, const level_index& level, capture_state& state)
        {
            json entry = json::object();
            const node* parent = target.parent();
            if (parent == nullptr || parent == &scene_root)
            {
                entry["parent"] = nullptr;
            }
            else if (const auto found = level.by_node.find(parent); found != level.by_node.end())
            {
                entry["parent"] = found->second->key;
            }
            else
            {
                entry["parent"] = save_key_of(*parent);
            }
            entry["document"] = json::parse(save_subtree(target).to_string(), nullptr, false);
            json states = json::array();
            std::size_t index = 0;
            const auto collect = [&states, &index, &state](node& current)
            {
                json objects = script_states(current, state);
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

        json capture_scene(scene& target, bool active, capture_state& state)
        {
            json entry = json::object();
            json level_ref = json::object();
            const std::string path = core::os::path_to_utf8(target.source_path());
            level_ref["path"] = path;
            if (state.services != nullptr && state.services->asset_database != nullptr)
            {
                if (const std::optional<core::guid> id = referenced_guid(*state.services->asset_database, path))
                {
                    level_ref["guid"] = id->to_string();
                }
            }
            entry["level"] = std::move(level_ref);
            entry["active"] = active;

            const level_index level = index_level(target);
            json nodes = json::array();
            json spawned = json::array();
            std::unordered_set<std::string> live;
            {
                // A script's on_save may create a node, or ask for a
                // structural change; neither touches the lists walked here.
                const scene::traversal_scope traversal{&target};
                walk(target.root,
                     [&](node& current)
                     {
                         const auto from_level = level.by_node.find(&current);
                         if (from_level != level.by_node.end())
                         {
                             live.insert(from_level->second->key);
                         }
                         save_component* marker = current.get_component<save_component>();
                         if (marker == nullptr)
                         {
                             return true;
                         }
                         if (from_level == level.by_node.end())
                         {
                             spawned.push_back(spawned_entry(current, target.root, level, state));
                             return false;
                         }
                         json difference = node_difference(current, *marker, from_level->second->key, state);
                         if (!difference.is_null())
                         {
                             nodes.push_back(std::move(difference));
                         }
                         return true;
                     });
            }
            json removed = json::array();
            for (const scene::level_node& node_entry : target.level_nodes())
            {
                if (node_entry.marked && !live.contains(node_entry.key))
                {
                    removed.push_back(node_entry.key);
                }
            }
            entry["nodes"] = std::move(nodes);
            entry["removed"] = std::move(removed);
            entry["spawned"] = std::move(spawned);
            return entry;
        }

        // The segments of the path key @p key: each unescaped name and the
        // occurrence after its '#', or std::nullopt when it is no path key.
        struct key_segment
        {
            std::string name;
            std::size_t occurrence{0};
        };

        std::optional<std::vector<key_segment>> split_key(std::string_view key)
        {
            std::vector<key_segment> segments(1);
            std::string digits;
            bool in_digits = false;
            for (std::size_t i = 0; i < key.size(); ++i)
            {
                const char c = key[i];
                if (c == '\\' && i + 1 < key.size() && !in_digits)
                {
                    segments.back().name += key[++i];
                }
                else if (c == '/')
                {
                    if (in_digits)
                    {
                        if (digits.empty() || digits.size() > 9)
                        {
                            return std::nullopt;
                        }
                        segments.back().occurrence = static_cast<std::size_t>(std::stoul(digits));
                    }
                    segments.emplace_back();
                    digits.clear();
                    in_digits = false;
                }
                else if (c == '#' && !in_digits)
                {
                    in_digits = true;
                }
                else if (in_digits)
                {
                    if (c < '0' || c > '9')
                    {
                        return std::nullopt;
                    }
                    digits += c;
                }
                else
                {
                    segments.back().name += c;
                }
            }
            if (in_digits)
            {
                if (digits.empty() || digits.size() > 9)
                {
                    return std::nullopt;
                }
                segments.back().occurrence = static_cast<std::size_t>(std::stoul(digits));
            }
            return segments;
        }

        // The node of @p target whose save key is @p key: one the level gave
        // under that key, else the node at that path of names.
        node* resolve_key(scene& target, const level_index& level, const std::string& key)
        {
            if (const auto found = level.by_key.find(key); found != level.by_key.end())
            {
                return found->second;
            }
            const std::optional<std::vector<key_segment>> segments = split_key(key);
            if (!segments.has_value())
            {
                return nullptr;
            }
            node* current = &target.root;
            for (const key_segment& segment : *segments)
            {
                node* next = nullptr;
                std::size_t seen = 0;
                for (node* child : current->children())
                {
                    if (child->is_destroy_pending() || child->name().view() != segment.name)
                    {
                        continue;
                    }
                    if (seen++ == segment.occurrence)
                    {
                        next = child;
                        break;
                    }
                }
                if (next == nullptr)
                {
                    return nullptr;
                }
                current = next;
            }
            return current;
        }

        // Applies the fields JSON text @p fields to @p object of @p owner; a
        // script's at once, so a capture before its start holds them, and
        // again after its on_start, so the start does not reset them.
        void apply_fields(const saved_object& object,
                          const std::string& fields,
                          const engine_services* services,
                          const std::string& where)
        {
#if ALPHA_WITH_SCRIPTING
            if (auto* script = dynamic_cast<lua_behavior*>(object.logic))
            {
                json deferred = json::parse(fields);
                // Given before the script attached, if at all.
                deferred.erase("script");
                if (deferred.empty())
                {
                    return;
                }
                const type_info* type = object.type;
                load_object_fields(*type, dynamic_cast<void*>(script), deferred.dump(), services, where);
                script->after_start([script, type, text = deferred.dump(), services, where]
                                    { load_object_fields(*type, dynamic_cast<void*>(script), text, services, where); });
                return;
            }
#endif
            load_object_fields(*object.type, object.object, fields, services, where);
        }

        // Adds the object @p item describes, which @p owner lacks.
        void add_object(node& owner, const json& item, const engine_services* services, const std::string& where)
        {
            const type_registry& registry = default_type_registry();
            const std::string type_name = item.value("type", std::string{});
            const type_info* type = registry.find(std::string_view{type_name});
            const std::string fields = item.contains("fields") ? item["fields"].dump() : std::string{"{}"};
            if (type == nullptr)
            {
                LOG_WRN("%s: no type '%s' is registered; not added", where.c_str(), type_name.c_str());
                return;
            }
            if (type->category == type_category::component && type->attach)
            {
                type->attach(owner,
                             [&](void* component)
                             { return load_object_fields(*type, component, fields, services, where); });
                return;
            }
            if (type->category != type_category::behavior || !type->create_behavior)
            {
                LOG_WRN("%s: '%s' is no component or behaviour; not added", where.c_str(), type_name.c_str());
                return;
            }
            std::unique_ptr<behavior> logic = type->create_behavior(services);
            if (logic == nullptr ||
                !load_object_fields(*type, dynamic_cast<void*>(logic.get()), fields, services, where))
            {
                LOG_WRN("%s: not added", where.c_str());
                return;
            }
            behavior* added = nullptr;
            if (behavior_component* holder = owner.get_component<behavior_component>())
            {
                added = holder->add(owner, std::move(logic));
            }
            else if (behavior_component* made = owner.add_component(behavior_component{std::move(logic)}))
            {
                added = made->get();
            }
#if ALPHA_WITH_SCRIPTING
            // The properties again once the script has started.
            if (auto* script = dynamic_cast<lua_behavior*>(added))
            {
                apply_fields(saved_object{{}, type, dynamic_cast<void*>(script), script, 0}, fields, services, where);
            }
#else
            (void)added;
#endif
        }

        // Removes the objects named in @p names from @p owner.
        void remove_objects(node& owner, const json& names)
        {
            // Behaviours last to first, so the indices stay put.
            std::vector<saved_object> present = objects_of(owner);
            std::vector<std::size_t> behaviours;
            for (const json& name : names)
            {
                const saved_object* found = find_object(present, name.get<std::string>());
                if (found == nullptr)
                {
                    continue;
                }
                if (found->logic != nullptr)
                {
                    behaviours.push_back(found->index);
                }
                else if (found->type->remove)
                {
                    found->type->remove(owner);
                }
            }
            std::sort(behaviours.rbegin(), behaviours.rend());
            if (behavior_component* holder = owner.get_component<behavior_component>())
            {
                for (const std::size_t index : behaviours)
                {
                    holder->remove(index);
                }
            }
        }

        // Hands each script of @p owner named in @p objects its saved state.
        void restore_states(node& owner, const json& objects, std::int64_t game_version)
        {
#if ALPHA_WITH_SCRIPTING
            const std::vector<saved_object> present = objects_of(owner);
            for (const json& item : objects)
            {
                if (!item.contains("state"))
                {
                    continue;
                }
                const std::string name = item["name"].get<std::string>();
                const saved_object* found = find_object(present, name);
                auto* script = found != nullptr ? dynamic_cast<lua_behavior*>(found->logic) : nullptr;
                if (script == nullptr)
                {
                    LOG_WRN("save load: node '%s' has no script '%s'; its state is skipped",
                            std::string{owner.name().view()}.c_str(),
                            name.c_str());
                    continue;
                }
                script->restore_state(item["state"].dump(), item.value("game_version", game_version));
            }
#else
            (void)owner;
            (void)objects;
            (void)game_version;
#endif
        }

        void
        apply_difference(node& target, const json& entry, const engine_services* services, std::int64_t game_version)
        {
            const std::string label = entry["key"].get<std::string>();
            if (const auto marker = entry.find("marker");
                marker != entry.end() && !target.has_component<save_component>())
            {
                // A level node marked at run time is marked again.
                if (const type_info* type = default_type_registry().find(std::string_view{"save"}))
                {
                    const std::string fields = marker->dump();
                    type->attach(target,
                                 [&](void* component) {
                                     return load_object_fields(*type, component, fields, services, "save load: marker");
                                 });
                }
            }
            if (const auto position = entry.find("position"); position != entry.end())
            {
                target.transform.set_position(read_position(*position));
            }
            if (const auto rotation = entry.find("rotation"); rotation != entry.end())
            {
                target.transform.set_quaternion_exact(read_quat(*rotation));
            }
            if (const auto scale = entry.find("scale"); scale != entry.end())
            {
                target.transform.set_scale(read_vec3(*scale));
            }
            if (const auto active = entry.find("active"); active != entry.end())
            {
                target.set_active(active->get<bool>());
            }
            if (const auto removed = entry.find("removed_objects"); removed != entry.end())
            {
                remove_objects(target, *removed);
            }
            const auto objects = entry.find("objects");
            if (objects == entry.end())
            {
                return;
            }
            for (const json& item : *objects)
            {
                const std::string name = item["name"].get<std::string>();
                std::string where = "save load: node '";
                where += label;
                where += "', ";
                where += name;
                const std::vector<saved_object> present = objects_of(target);
                if (const saved_object* found = find_object(present, name))
                {
                    if (item.contains("fields"))
                    {
                        apply_fields(*found, item["fields"].dump(), services, where);
                    }
                    continue;
                }
                if (item.contains("type"))
                {
                    add_object(target, item, services, where);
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
                const std::size_t index = item["node"].get<std::size_t>();
                if (index < order.size())
                {
                    restore_states(*order[index], item["objects"], game_version);
                }
            }
        }

        // Applies @p entry, a scene of a save, to @p target, its level just loaded.
        void apply_scene(scene& target, const json& entry, const engine_services* services, std::int64_t game_version)
        {
            const level_index level = index_level(target);
            const std::string level_path = core::os::path_to_utf8(target.source_path());

            for (const json& key : entry["removed"])
            {
                if (node* gone = resolve_key(target, level, key.get<std::string>()))
                {
                    target.destroy_node(*gone);
                }
            }
            for (const json& item : entry["nodes"])
            {
                const std::string key = item["key"].get<std::string>();
                node* found = resolve_key(target, level, key);
                if (found == nullptr || found->is_destroy_pending())
                {
                    LOG_WRN("save load: %s has no node '%s' any more; its state is skipped",
                            level_path.c_str(),
                            key.c_str());
                    continue;
                }
                apply_difference(*found, item, services, game_version);
            }
            for (const json& item : entry["spawned"])
            {
                node* parent = &target.root;
                if (const json& key = item["parent"]; key.is_string())
                {
                    parent = resolve_key(target, level, key.get<std::string>());
                    if (parent == nullptr)
                    {
                        LOG_WRN("save load: %s has no node '%s' to build a saved node under; it is built at the top",
                                level_path.c_str(),
                                key.get<std::string>().c_str());
                        parent = &target.root;
                    }
                }
                std::string error;
                const std::optional<scene_document> document = scene_document::parse(item["document"].dump(), &error);
                if (!document.has_value())
                {
                    LOG_WRN("save load: a saved node of %s is not a scene document (%s); skipped",
                            level_path.c_str(),
                            error.c_str());
                    continue;
                }
                const std::vector<node*> tops = instantiate(*document, *parent);
                if (const auto states = item.find("states"); states != item.end())
                {
                    apply_spawned_states(tops, *states, game_version);
                }
            }
            target.apply_deferred();
        }

        // Shape checks for a parsed save; each sets @p error to what is
        // wrong, named by where it is.
        struct checker
        {
            std::string error;

            bool fail(const std::string& where, const char* what)
            {
                error = where + " " + what;
                return false;
            }

            bool optional_kind(const json& object, const char* key, json::value_t kind, const std::string& where)
            {
                const auto found = object.find(key);
                if (found == object.end())
                {
                    return true;
                }
                const bool matches =
                    kind == json::value_t::number_integer ? found->is_number_integer() : found->type() == kind;
                return matches || fail(where + "." + key, "has the wrong type");
            }

            bool strings(const json& value, const std::string& where)
            {
                if (!value.is_array())
                {
                    return fail(where, "is not an array");
                }
                for (const json& item : value)
                {
                    if (!item.is_string())
                    {
                        return fail(where, "holds what is not a string");
                    }
                }
                return true;
            }

            bool objects(const json& value, const std::string& where)
            {
                if (!value.is_array())
                {
                    return fail(where, "is not an array");
                }
                for (const json& item : value)
                {
                    if (!item.is_object() || !item.value("name", json()).is_string())
                    {
                        return fail(where, "holds an entry with no \"name\"");
                    }
                    if (!optional_kind(item, "type", json::value_t::string, where) ||
                        !optional_kind(item, "fields", json::value_t::object, where) ||
                        !optional_kind(item, "added", json::value_t::boolean, where) ||
                        !optional_kind(item, "game_version", json::value_t::number_integer, where))
                    {
                        return false;
                    }
                }
                return true;
            }

            bool node_entry(const json& item, const std::string& where)
            {
                if (!item.is_object() || !item.value("key", json()).is_string())
                {
                    return fail(where, "is not an object with a \"key\"");
                }
                if ((item.contains("position") && !numbers_of(item["position"], 3)) ||
                    (item.contains("rotation") && !numbers_of(item["rotation"], 4)) ||
                    (item.contains("scale") && !numbers_of(item["scale"], 3)))
                {
                    return fail(where, "has a pose that is not arrays of numbers");
                }
                return optional_kind(item, "active", json::value_t::boolean, where) &&
                       optional_kind(item, "marker", json::value_t::object, where) &&
                       (!item.contains("objects") || objects(item["objects"], where + ".objects")) &&
                       (!item.contains("removed_objects") ||
                        strings(item["removed_objects"], where + ".removed_objects"));
            }

            bool spawned_entry(const json& item, const std::string& where)
            {
                if (!item.is_object() || !item.contains("document") || !item["document"].is_object())
                {
                    return fail(where, "is not an object with a \"document\"");
                }
                if (const json parent = item.value("parent", json()); !parent.is_null() && !parent.is_string())
                {
                    return fail(where + ".parent", "is neither null nor a string");
                }
                const auto states = item.find("states");
                if (states == item.end())
                {
                    return true;
                }
                if (!states->is_array())
                {
                    return fail(where + ".states", "is not an array");
                }
                for (const json& state : *states)
                {
                    if (!state.is_object() || !state.value("node", json()).is_number_unsigned() ||
                        !objects(state.value("objects", json()), where + ".states"))
                    {
                        return fail(where + ".states", "holds an entry that is not {\"node\", \"objects\"}");
                    }
                }
                return true;
            }

            bool scene_entry(const json& entry, const std::string& where)
            {
                if (!entry.is_object())
                {
                    return fail(where, "is not an object");
                }
                const json level = entry.value("level", json());
                if (!level.is_object() || !level.value("path", json()).is_string() ||
                    !optional_kind(level, "guid", json::value_t::string, where + ".level"))
                {
                    return fail(where + ".level", "is not {\"path\": string}");
                }
                if (!optional_kind(entry, "active", json::value_t::boolean, where))
                {
                    return false;
                }
                return state_entry(entry, where);
            }

            // A scene's difference: its nodes, removed keys and spawned subtrees.
            bool state_entry(const json& entry, const std::string& where)
            {
                if (!entry.is_object())
                {
                    return fail(where, "is not an object");
                }
                for (const char* list : {"nodes", "removed", "spawned"})
                {
                    if (!entry.contains(list) || !entry[list].is_array())
                    {
                        return fail(where + "." + list, "is not an array");
                    }
                }
                if (!strings(entry["removed"], where + ".removed"))
                {
                    return false;
                }
                std::size_t index = 0;
                for (const json& item : entry["nodes"])
                {
                    if (!node_entry(item, where + ".nodes[" + std::to_string(index++) + "]"))
                    {
                        return false;
                    }
                }
                index = 0;
                for (const json& item : entry["spawned"])
                {
                    if (!spawned_entry(item, where + ".spawned[" + std::to_string(index++) + "]"))
                    {
                        return false;
                    }
                }
                return true;
            }

            bool document(const json& save)
            {
                if (!optional_kind(save, "game_version", json::value_t::number_integer, "the save"))
                {
                    return false;
                }
                if (const auto data = save.find("data"); data != save.end())
                {
                    if (!data->is_object())
                    {
                        return fail("data", "is not an object");
                    }
                    for (auto it = data->begin(); it != data->end(); ++it)
                    {
                        if (!it.value().is_string())
                        {
                            return fail("data." + it.key(), "is not a string");
                        }
                    }
                }
                std::size_t index = 0;
                for (const json& entry : save["scenes"])
                {
                    if (!scene_entry(entry, "scenes[" + std::to_string(index++) + "]"))
                    {
                        return false;
                    }
                }
                if (const auto world = save.find("world"); world != save.end())
                {
                    return world_entry(*world);
                }
                return true;
            }

            // A difference of the world's, with the game data version it was written in when not the save's.
            bool world_state_entry(const json& entry, const std::string& where)
            {
                return state_entry(entry, where) &&
                       optional_kind(entry, "game_version", json::value_t::number_integer, where);
            }

            bool world_entry(const json& world)
            {
                if (!world.is_object())
                {
                    return fail("world", "is not an object");
                }
                const auto reference = world.find("reference");
                const auto layout = world.find("layout");
                if ((reference == world.end()) == (layout == world.end()) ||
                    (reference != world.end() && !reference->is_string()) ||
                    (layout != world.end() && !layout->is_object()))
                {
                    return fail("world", "names neither a world file by \"reference\" nor a \"layout\"");
                }
                if (std::string error; layout != world.end() && !assets::parse_world_layout(layout->dump(), &error))
                {
                    return fail("world.layout", ("is not a world: " + error).c_str());
                }
                if (!optional_kind(world, "active", json::value_t::boolean, "world"))
                {
                    return false;
                }
                if (const auto persistent = world.find("persistent");
                    persistent != world.end() && !world_state_entry(*persistent, "world.persistent"))
                {
                    return false;
                }
                if (const auto cells = world.find("cells"); cells != world.end())
                {
                    if (!cells->is_object())
                    {
                        return fail("world.cells", "is not an object");
                    }
                    for (auto it = cells->begin(); it != cells->end(); ++it)
                    {
                        if (!world_state_entry(it.value(), "world.cells." + it.key()))
                        {
                            return false;
                        }
                    }
                }
                return true;
            }
        };

        // Migrates @p document, of format version @p version, to the
        // current version, a step per version, so an older save keeps
        // loading.
        void migrate(json& document, std::int64_t version)
        {
            // Version 2 adds the optional "world", which a version 1 save does not hold: it reads as it is.
            (void)version;
            document["version"] = save_document::k_version;
        }

        bool reserved_device_name(std::string_view slot)
        {
            std::string lower;
            for (const char c : slot)
            {
                lower += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
            }
            static constexpr std::array<std::string_view, 4> k_devices = {"con", "prn", "aux", "nul"};
            if (std::find(k_devices.begin(), k_devices.end(), lower) != k_devices.end())
            {
                return true;
            }
            return lower.size() == 4 && (lower.starts_with("com") || lower.starts_with("lpt")) && lower[3] >= '0' &&
                   lower[3] <= '9';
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
            std::string segment = escape_segment(current->name().view());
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
            if (!key.empty())
            {
                key += '/';
            }
            key += *it;
        }
        return key;
    }

    void mark_save_baseline(scene& target)
    {
        const engine_services* services = target.services();
        std::vector<scene::level_node> nodes;
        std::unordered_map<std::string, std::size_t> taken;
        walk(target.root,
             [&](node& current)
             {
                 save_component* marker = current.get_component<save_component>();
                 std::string key = save_key_of(current);
                 if (const std::size_t uses = taken[key]++; uses > 0)
                 {
                     if (marker != nullptr)
                     {
                         LOG_WRN("save games: %s has more than one node with the save key '%s'; node '%s' is "
                                 "saved as '%s@%zu'",
                                 core::os::path_to_utf8(target.source_path()).c_str(),
                                 key.c_str(),
                                 std::string{current.name().view()}.c_str(),
                                 key.c_str(),
                                 uses);
                     }
                     key += "@" + std::to_string(uses);
                 }
                 nodes.push_back(scene::level_node{current.handle(), key, marker != nullptr});
                 if (marker == nullptr)
                 {
                     return true;
                 }
                 auto baseline = std::make_shared<save_baseline>();
                 baseline->key = key;
                 baseline->position = current.transform.get_position();
                 baseline->rotation = current.transform.get_quaternion();
                 baseline->scale = current.transform.get_scale();
                 baseline->active = current.is_active();
                 for (const saved_object& object : objects_of(current))
                 {
                     baseline->names.push_back(object.name);
                     if (object.type->saved)
                     {
                         baseline->objects.emplace_back(object.name,
                                                        save_object_fields(*object.type, object.object, services));
                     }
                 }
                 marker->level = std::move(baseline);
                 return true;
             });
        target.set_level_nodes(std::move(nodes));
    }

    std::optional<std::string> capture_scene_state(scene& target)
    {
        const engine_services* services = target.services();
        capture_state state{services,
                            services != nullptr && services->saves != nullptr ? services->saves->game_version() : 1};
        json entry = capture_scene(target, false, state);
        if (!state.error.empty())
        {
            LOG_ERR("save: %s; the state of scene '%s' is not kept",
                    state.error.c_str(),
                    core::os::path_to_utf8(target.source_path()).c_str());
            return std::nullopt;
        }
        json difference = json::object();
        for (const char* list : {"nodes", "removed", "spawned"})
        {
            difference[list] = std::move(entry[list]);
        }
        return difference.dump();
    }

    bool scene_state_empty(std::string_view state)
    {
        const json difference = json::parse(state, nullptr, false);
        if (!difference.is_object())
        {
            return false;
        }
        for (const char* list : {"nodes", "removed", "spawned"})
        {
            if (const auto found = difference.find(list); found != difference.end() && !found->empty())
            {
                return false;
            }
        }
        return true;
    }

    bool apply_scene_state(scene& target, std::string_view state, std::int64_t game_version)
    {
        const json difference = json::parse(state, nullptr, false);
        checker check;
        if (difference.is_discarded() || !check.state_entry(difference, "the scene's state"))
        {
            LOG_ERR("save load: the state kept for scene '%s' is not a scene's difference: %s",
                    core::os::path_to_utf8(target.source_path()).c_str(),
                    check.error.empty() ? "not JSON" : check.error.c_str());
            return false;
        }
        apply_scene(target, difference, target.services(), game_version);
        return true;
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
        checker check;
        if (!check.document(document))
        {
            return fail(check.error);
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
            levels.push_back(entry["level"]["path"].get<std::string>());
        }
        return levels;
    }

    std::optional<std::string> save_document::world() const
    {
        const json& document = m_data->document;
        const auto world = document.find("world");
        if (world == document.end())
        {
            return std::nullopt;
        }
        return world->dump();
    }

    std::optional<std::string> save_document::section(std::string_view name) const
    {
        const json& document = m_data->document;
        const auto data = document.find("data");
        if (data == document.end())
        {
            return std::nullopt;
        }
        const auto found = data->find(std::string{name});
        if (found == data->end())
        {
            return std::nullopt;
        }
        return found->get<std::string>();
    }

    save_games::save_games() : m_temporary_tag{core::guid::generate().to_string().substr(0, 12)} {}

    save_games::~save_games() = default;

    void save_games::init(const engine_services& services, std::filesystem::path directory)
    {
        m_services = &services;
        set_directory(std::move(directory));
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
        // Absolute once, so the I/O thread's VFS and the renames and
        // listings here name the same files.
        std::error_code error;
        std::filesystem::path absolute = std::filesystem::absolute(directory, error);
        m_directory = error ? std::move(directory) : std::move(absolute);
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

    std::optional<save_document> save_games::capture(std::string* error) const
    {
        capture_state state{m_services, m_game_version};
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
                // A tool's scenes are not the game's, and a streamed world's persistent level and cells are
                // saved with the world below.
                if (&target == &manager.persistent_scene() || manager.is_tool_scene(target) ||
                    target.source_path().empty() || (m_services->world != nullptr && m_services->world->owns(target)))
                {
                    continue;
                }
                scenes.push_back(capture_scene(target, &target == &manager.active_scene(), state));
            }
        }
        if (!state.error.empty())
        {
            LOG_ERR("save: %s; nothing is saved", state.error.c_str());
            if (error != nullptr)
            {
                *error = state.error;
            }
            return std::nullopt;
        }
        document["scenes"] = std::move(scenes);
        if (m_services != nullptr && m_services->world != nullptr && m_services->world->has_world())
        {
            const std::optional<std::string> world = m_services->world->capture_state();
            if (!world)
            {
                const std::string reason = "the streamed world's state could not be captured";
                LOG_ERR("save: %s; nothing is saved", reason.c_str());
                if (error != nullptr)
                {
                    *error = reason;
                }
                return std::nullopt;
            }
            document["world"] = json::parse(*world);
        }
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
        const auto world = document.find("world");
        if (document["scenes"].empty() && world == document.end())
        {
            return fail("the save holds no level");
        }
        // The world is read before anything is loaded or unloaded, so a save whose world fails changes nothing.
        std::optional<saved_world> prepared;
        if (world != document.end())
        {
            if (m_services->world == nullptr)
            {
                return fail("the save holds a streamed world, and there is no world streamer to load it");
            }
            prepared = m_services->world->prepare_restore(world->dump(), game_version);
            if (!prepared)
            {
                return fail("the saved streamed world cannot be read");
            }
        }
        scene* active = nullptr;
        bool first = true;
        for (const json& entry : document["scenes"])
        {
            const json& level = entry["level"];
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
            apply_scene(*loaded, entry, loaded->services(), game_version);
            if (entry.value("active", false))
            {
                active = loaded;
            }
        }
        if (active != nullptr)
        {
            scenes.set_active_scene(*active);
        }
        if (prepared)
        {
            // With no level saved, the world's load stands in for the single load: what else is loaded goes.
            if (first)
            {
                std::vector<core::string_id> loaded;
                for (std::size_t index = 0; index < scenes.scene_count(); ++index)
                {
                    if (&scenes.scene_at(index) != &scenes.persistent_scene())
                    {
                        loaded.push_back(scenes.name_of(scenes.scene_at(index)));
                    }
                }
                for (const core::string_id& name : loaded)
                {
                    scenes.unload(name);
                }
            }
            m_services->world->restore(std::move(*prepared));
        }
        else if (m_services->world != nullptr && m_services->world->has_world())
        {
            // A save taken with no world loaded restores none.
            m_services->world->unload_world();
        }
        if (const auto data = document.find("data"); data != document.end())
        {
            for (const auto& [name, held] : m_sections)
            {
                const auto found = data->find(name);
                if (found != data->end() && held.read)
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
                           }) &&
               !reserved_device_name(slot);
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
                std::error_code kind;
                if (valid_slot(slot) && it->is_regular_file(kind))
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
        pending.done = std::move(done);
        // Captured now, as the call asks; written in turn.
        std::string error;
        std::optional<save_document> captured;
        try
        {
            captured = capture(&error);
        }
        catch (const std::exception& failure)
        {
            error = std::string{"the capture failed: "} + failure.what();
            LOG_ERR("save: %s", error.c_str());
        }
        if (captured.has_value())
        {
            pending.text = captured->to_string();
        }
        else
        {
            // Reported in turn, as any other outcome is.
            pending.started = true;
            pending.error = error;
        }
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
            pending.temporary = path;
            pending.temporary += "." + m_temporary_tag + "-" + std::to_string(m_temporary_count++) + ".tmp";
            if (io != nullptr)
            {
                std::vector<std::byte> bytes(pending.text.size());
                std::memcpy(bytes.data(), pending.text.data(), pending.text.size());
                pending.text.clear();
                pending.ticket = io->write({.path = pending.temporary, .bytes = std::move(bytes)});
                return;
            }
            pending.ok = core::default_vfs().write_text_file(pending.temporary, pending.text, &pending.error);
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
                std::filesystem::rename(pending.temporary, path, renamed);
                ok = !renamed;
                error = renamed ? "could not replace the slot: " + renamed.message() : std::string{};
            }
            if (!pending.temporary.empty() && !ok)
            {
                std::error_code ignored;
                std::filesystem::remove(pending.temporary, ignored);
            }
            if (ok)
            {
                LOG_INF("Saved slot '%s' to %s", pending.slot.c_str(), core::os::path_to_utf8(path).c_str());
                // Kept where the preferences persist (the web build's IndexedDB) at once.
                platform::sync_preferences();
            }
            else
            {
                LOG_ERR("save: slot '%s' was not written: %s", pending.slot.c_str(), error.c_str());
            }
        }
        else if (!ok)
        {
            error = "no save in slot '" + pending.slot + "'" + (error.empty() ? "" : ": " + error);
            LOG_ERR("save load: %s", error.c_str());
        }
        else if (const std::optional<save_document> save = save_document::parse(pending.text, &error))
        {
            // The document is checked through, so a load does not throw; a
            // failure anyway fails the load rather than the game.
            try
            {
                ok = restore(*save, &error);
            }
            catch (const std::exception& failure)
            {
                ok = false;
                error = "slot '" + pending.slot + "' could not be applied: " + failure.what();
                LOG_ERR("save load: %s", error.c_str());
            }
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
