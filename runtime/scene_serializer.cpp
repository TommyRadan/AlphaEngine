// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/scene_serializer.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <system_error>
#include <type_traits>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <assets/scene_objects.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/placeholder_component.hpp>
#include <runtime/components/prefab_instance_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/save_game.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>
#include <runtime/scene_manager.hpp>

namespace runtime
{
    using json = nlohmann::ordered_json;

    struct scene_document::contents
    {
        json document;
        // The version the document was written in, before any migration.
        int64_t source_version{0};
        // Whether it was read from a scene file of the split form.
        bool split{false};
        // The object files it was joined from then, by name, with the object each gives.
        std::map<std::string, core::guid> files;
    };

    // The serializer's access to a document's parsed contents.
    struct scene_io
    {
        static const json& contents_of(const scene_document& document)
        {
            return document.m_data->document;
        }

        static const std::map<std::string, core::guid>& files_of(const scene_document& document)
        {
            return document.m_data->files;
        }

        static scene_document
        make(json document, int64_t source_version, bool split = false, std::map<std::string, core::guid> files = {})
        {
            auto data = std::make_shared<scene_document::contents>();
            data->document = std::move(document);
            data->source_version = source_version;
            data->split = split;
            data->files = std::move(files);
            return scene_document{std::move(data)};
        }
    };

    namespace
    {
        constexpr const char* k_format = "alphaengine.scene";
        constexpr int64_t k_version = 4;

        // A quaternion further than this from unit length was not written by
        // a save (which stores the transform's normalised rotation); it is
        // normalised on load rather than restored bit for bit.
        constexpr float k_unit_tolerance = 1e-4f;

        // What keep_alive_while_loading holds for the instantiate in
        // progress; nested instantiations each get their own.
        struct load_session
        {
            load_session() : m_previous{current()}
            {
                current() = this;
            }

            ~load_session()
            {
                current() = m_previous;
            }

            load_session(const load_session&) = delete;
            load_session& operator=(const load_session&) = delete;

            static load_session*& current()
            {
                static load_session* active = nullptr;
                return active;
            }

            std::vector<std::shared_ptr<const void>> held;

        private:
            load_session* m_previous;
        };

        // The JSON number a float field is written as: the shortest decimal
        // that reads back as the same float, so a file shows 0.25 rather than
        // 0.25000000372529. Falls back to the float's exact double value in the
        // (theoretical) case where reading that decimal as a double and
        // narrowing it would not give the float back.
        double to_json_number(float value)
        {
            if (!std::isfinite(value))
            {
                return static_cast<double>(value);
            }
            char buffer[32];
            const std::to_chars_result result = std::to_chars(buffer, buffer + sizeof(buffer), value);
            if (result.ec != std::errc{})
            {
                return static_cast<double>(value);
            }
            std::istringstream stream{std::string{buffer, result.ptr}};
            stream.imbue(std::locale::classic());
            double parsed = 0.0;
            if (stream >> parsed && static_cast<float>(parsed) == value)
            {
                return parsed;
            }
            return static_cast<double>(value);
        }

        // A position as a file writes it: each coordinate as the shortest
        // decimal that reads back as the same double, so a position keeps
        // every bit across a save and a load wherever it lies (a float
        // position written as a float field is would lose 100 km out).
        json position_array(const core::math::dvec3& position)
        {
            return json::array({position.x, position.y, position.z});
        }

        json number_array(std::initializer_list<float> values)
        {
            json out = json::array();
            for (const float value : values)
            {
                out.push_back(to_json_number(value));
            }
            return out;
        }

        // The asset database of @p services, or null.
        const assets::asset_database* database_of(const engine_services* services)
        {
            return services != nullptr ? services->asset_database : nullptr;
        }

        // An asset reference as a file writes it: with the GUID of the file
        // it names when @p database knows one, so a load finds the file
        // after a rename; the reference string alone otherwise.
        json encode_asset_reference(const std::string& reference, const assets::asset_database* database)
        {
            if (database != nullptr)
            {
                if (const std::optional<core::guid> id = referenced_guid(*database, reference))
                {
                    json out = json::object();
                    out["guid"] = id->to_string();
                    out["path"] = reference;
                    return out;
                }
            }
            return json(reference);
        }

        // The reference an asset field's value names: a string as it is, or
        // an object's "path" retargeted to where its "guid" is now.
        std::optional<std::string>
        decode_asset_reference(const json& value, const assets::asset_database* database, std::string& problem)
        {
            if (value.is_string())
            {
                return value.get<std::string>();
            }
            if (!value.is_object())
            {
                problem = "is not a string or an object with a \"guid\" and a \"path\"";
                return std::nullopt;
            }
            const auto guid_it = value.find("guid");
            const auto path_it = value.find("path");
            std::optional<core::guid> id;
            if (guid_it != value.end())
            {
                id = guid_it->is_string() ? core::guid::parse(guid_it->get<std::string>()) : std::nullopt;
                if (!id.has_value())
                {
                    problem = "has a \"guid\" that is not 32 hex digits";
                    return std::nullopt;
                }
            }
            if (path_it != value.end() && !path_it->is_string())
            {
                problem = "has a \"path\" that is not a string";
                return std::nullopt;
            }
            std::string path = path_it != value.end() ? path_it->get<std::string>() : std::string{};
            if (id.has_value() && database != nullptr)
            {
                if (database->find(*id) != nullptr)
                {
                    return retarget_reference(*database, path, *id);
                }
                LOG_WRN("scene load: asset %s is not in the asset database; using the path it was saved with ('%s')",
                        id->to_string().c_str(),
                        path.c_str());
            }
            if (path.empty())
            {
                problem = "names its asset by a GUID alone, which no asset database resolves here";
                return std::nullopt;
            }
            return path;
        }

        json encode_value(const type_registry& registry,
                          const field_value& value,
                          const field_info* field,
                          const assets::asset_database* database);

        json
        encode_object(const type_registry& registry, const object_value& value, const assets::asset_database* database)
        {
            if (value.empty())
            {
                return json(nullptr);
            }
            const type_info* type = registry.find(value.type);
            const std::vector<field_info> extra =
                type != nullptr ? type->extra_fields_of(value) : std::vector<field_info>{};
            json fields = json::object();
            for (const field_entry& entry : value.fields)
            {
                const field_info* field = type != nullptr ? type->find_field(entry.name) : nullptr;
                if (field == nullptr)
                {
                    const auto named =
                        std::find_if(extra.begin(),
                                     extra.end(),
                                     [&](const field_info& candidate) { return candidate.name == entry.name; });
                    field = named != extra.end() ? &*named : nullptr;
                }
                fields[entry.name] = encode_value(registry, entry.value, field, database);
            }
            json out = json::object();
            out["type"] = value.type;
            out["fields"] = std::move(fields);
            return out;
        }

        // @p field supplies the enumerator names and whether a string names
        // an asset; null encodes by value alone. An asset reference whose
        // file @p database knows is written with its GUID.
        json encode_value(const type_registry& registry,
                          const field_value& value,
                          const field_info* field,
                          const assets::asset_database* database)
        {
            return std::visit(
                [&](const auto& alternative) -> json
                {
                    using alternative_type = std::decay_t<decltype(alternative)>;
                    // NOLINTBEGIN(bugprone-branch-clone): the branches are distinct types under if constexpr.
                    if constexpr (std::is_same_v<alternative_type, bool>)
                    {
                        return json(alternative);
                    }
                    else if constexpr (std::is_same_v<alternative_type, int64_t>)
                    {
                        if (field != nullptr && field->kind == field_kind::enumeration)
                        {
                            if (const enum_entry* named = field->find_enumerator(alternative))
                            {
                                return json(named->name);
                            }
                        }
                        return json(alternative);
                    }
                    else if constexpr (std::is_same_v<alternative_type, float>)
                    {
                        return json(to_json_number(alternative));
                    }
                    else if constexpr (std::is_same_v<alternative_type, core::math::vec2>)
                    {
                        return number_array({alternative.x, alternative.y});
                    }
                    else if constexpr (std::is_same_v<alternative_type, core::math::vec3>)
                    {
                        return number_array({alternative.x, alternative.y, alternative.z});
                    }
                    else if constexpr (std::is_same_v<alternative_type, core::math::vec4>)
                    {
                        return number_array({alternative.x, alternative.y, alternative.z, alternative.w});
                    }
                    else if constexpr (std::is_same_v<alternative_type, core::math::quat>)
                    {
                        return number_array({alternative.w, alternative.x, alternative.y, alternative.z});
                    }
                    else if constexpr (std::is_same_v<alternative_type, std::string>)
                    {
                        if (field != nullptr && field->kind == field_kind::asset_ref)
                        {
                            return encode_asset_reference(alternative, database);
                        }
                        return json(alternative);
                    }
                    else if constexpr (std::is_same_v<alternative_type, core::math::dvec3>)
                    {
                        return position_array(alternative);
                    }
                    else if constexpr (std::is_same_v<alternative_type, std::vector<core::math::vec3>>)
                    {
                        json out = json::array();
                        for (const core::math::vec3& point : alternative)
                        {
                            out.push_back(number_array({point.x, point.y, point.z}));
                        }
                        return out;
                    }
                    else
                    {
                        return encode_object(registry, alternative, database);
                    }
                    // NOLINTEND(bugprone-branch-clone)
                },
                value);
        }

        // Three numbers read as doubles (a position, kept at the precision
        // the file holds), or std::nullopt.
        std::optional<core::math::dvec3> read_position(const json& value)
        {
            if (!value.is_array() || value.size() != 3 || !value[0].is_number() || !value[1].is_number() ||
                !value[2].is_number())
            {
                return std::nullopt;
            }
            return core::math::dvec3{value[0].get<double>(), value[1].get<double>(), value[2].get<double>()};
        }

        // Exactly @p count numbers, or std::nullopt.
        std::optional<std::array<float, 4>> read_numbers(const json& value, std::size_t count)
        {
            if (!value.is_array() || value.size() != count)
            {
                return std::nullopt;
            }
            std::array<float, 4> out{};
            for (std::size_t i = 0; i < count; ++i)
            {
                if (!value[i].is_number())
                {
                    return std::nullopt;
                }
                out[i] = static_cast<float>(value[i].get<double>());
            }
            return out;
        }

        std::optional<field_value> decode_value(const type_registry& registry,
                                                const field_info& field,
                                                const json& value,
                                                const assets::asset_database* database,
                                                std::string& problem);

        std::optional<object_value> decode_object(const type_registry& registry,
                                                  const json& value,
                                                  const assets::asset_database* database,
                                                  std::string& problem)
        {
            if (value.is_null())
            {
                return object_value{};
            }
            const auto type_it = value.is_object() ? value.find("type") : value.end();
            if (!value.is_object() || type_it == value.end() || !type_it->is_string())
            {
                problem = "is not null or an object with a \"type\"";
                return std::nullopt;
            }
            const std::string type_name = type_it->get<std::string>();
            const type_info* type = registry.find(type_name);
            if (type == nullptr || type->category != type_category::object)
            {
                problem = "names '" + type_name + "', which is not a registered object type";
                return std::nullopt;
            }

            object_value out;
            out.type = type_name;
            const auto fields_it = value.find("fields");
            if (fields_it == value.end() || !fields_it->is_object())
            {
                return out;
            }
            auto decode_field = [&](const field_info& field)
            {
                const auto entry = fields_it->find(field.name);
                if (entry == fields_it->end())
                {
                    return true;
                }
                std::string inner;
                std::optional<field_value> decoded = decode_value(registry, field, *entry, database, inner);
                if (!decoded.has_value())
                {
                    problem = "field '" + field.name + "' " + inner;
                    return false;
                }
                out.fields.push_back(field_entry{field.name, std::move(*decoded)});
                return true;
            };
            for (const field_info& field : type->fields)
            {
                if (!decode_field(field))
                {
                    return std::nullopt;
                }
            }
            if (!type->instance_fields)
            {
                return out;
            }
            // The fields beyond the type's own are known once those are read
            // (a graph material's graph names its parameters).
            const std::vector<field_info> extra = type->extra_fields_of(out);
            for (const field_info& field : extra)
            {
                if (!decode_field(field))
                {
                    return std::nullopt;
                }
            }
            for (auto it = fields_it->begin(); it != fields_it->end(); ++it)
            {
                const bool known = type->find_field(it.key()) != nullptr ||
                                   std::any_of(extra.begin(),
                                               extra.end(),
                                               [&](const field_info& field) { return field.name == it.key(); });
                if (!known)
                {
                    LOG_WRN("scene load: a '%s' has no field '%s'; ignored", type_name.c_str(), it.key().c_str());
                }
            }
            return out;
        }

        std::optional<field_value> decode_value(const type_registry& registry,
                                                const field_info& field,
                                                const json& value,
                                                const assets::asset_database* database,
                                                std::string& problem)
        {
            switch (field.kind)
            {
            case field_kind::boolean:
                if (value.is_boolean())
                {
                    return field_value{value.get<bool>()};
                }
                problem = "is not a boolean";
                return std::nullopt;
            case field_kind::integer:
                if (value.is_number_integer())
                {
                    return field_value{value.get<int64_t>()};
                }
                problem = "is not an integer";
                return std::nullopt;
            case field_kind::number:
                if (value.is_number())
                {
                    return field_value{static_cast<float>(value.get<double>())};
                }
                problem = "is not a number";
                return std::nullopt;
            case field_kind::vec2:
                if (const auto numbers = read_numbers(value, 2))
                {
                    return field_value{core::math::vec2{(*numbers)[0], (*numbers)[1]}};
                }
                problem = "is not an array of 2 numbers";
                return std::nullopt;
            case field_kind::vec3:
                if (const auto numbers = read_numbers(value, 3))
                {
                    return field_value{core::math::vec3{(*numbers)[0], (*numbers)[1], (*numbers)[2]}};
                }
                problem = "is not an array of 3 numbers";
                return std::nullopt;
            case field_kind::dvec3:
                if (const auto position = read_position(value))
                {
                    return field_value{*position};
                }
                problem = "is not an array of 3 numbers";
                return std::nullopt;
            case field_kind::vec4:
                if (const auto numbers = read_numbers(value, 4))
                {
                    return field_value{core::math::vec4{(*numbers)[0], (*numbers)[1], (*numbers)[2], (*numbers)[3]}};
                }
                problem = "is not an array of 4 numbers";
                return std::nullopt;
            case field_kind::quat:
                if (const auto numbers = read_numbers(value, 4))
                {
                    return field_value{core::math::quat{(*numbers)[0], (*numbers)[1], (*numbers)[2], (*numbers)[3]}};
                }
                problem = "is not an array of 4 numbers (w, x, y, z)";
                return std::nullopt;
            case field_kind::color:
                if (const auto rgb = read_numbers(value, 3))
                {
                    return field_value{core::math::vec3{(*rgb)[0], (*rgb)[1], (*rgb)[2]}};
                }
                if (const auto rgba = read_numbers(value, 4))
                {
                    return field_value{core::math::vec4{(*rgba)[0], (*rgba)[1], (*rgba)[2], (*rgba)[3]}};
                }
                problem = "is not an array of 3 or 4 numbers";
                return std::nullopt;
            case field_kind::asset_ref:
                if (std::optional<std::string> reference = decode_asset_reference(value, database, problem))
                {
                    return field_value{std::move(*reference)};
                }
                return std::nullopt;
            case field_kind::string:
            case field_kind::string_id:
                if (value.is_string())
                {
                    return field_value{value.get<std::string>()};
                }
                problem = "is not a string";
                return std::nullopt;
            case field_kind::enumeration:
                if (value.is_string())
                {
                    const std::string name = value.get<std::string>();
                    if (const enum_entry* named = field.find_enumerator(name))
                    {
                        return field_value{named->value};
                    }
                    problem = "names '" + name + "', which is not one of its values";
                    return std::nullopt;
                }
                if (value.is_number_integer() &&
                    (field.enumerators.empty() || field.find_enumerator(value.get<int64_t>()) != nullptr))
                {
                    return field_value{value.get<int64_t>()};
                }
                problem = "is not one of its value names";
                return std::nullopt;
            case field_kind::object:
                if (auto object = decode_object(registry, value, database, problem))
                {
                    return field_value{std::move(*object)};
                }
                return std::nullopt;
            case field_kind::vec3_list:
            {
                if (!value.is_array())
                {
                    problem = "is not an array of arrays of 3 numbers";
                    return std::nullopt;
                }
                std::vector<core::math::vec3> points;
                points.reserve(value.size());
                for (const json& point : value)
                {
                    const auto numbers = read_numbers(point, 3);
                    if (!numbers.has_value())
                    {
                        problem = "is not an array of arrays of 3 numbers";
                        return std::nullopt;
                    }
                    points.push_back(core::math::vec3{(*numbers)[0], (*numbers)[1], (*numbers)[2]});
                }
                return field_value{std::move(points)};
            }
            case field_kind::handle:
                problem = "has no data form";
                return std::nullopt;
            }
            problem = "has an unknown kind";
            return std::nullopt;
        }

        std::string print_scalar(const json& value)
        {
            return value.dump(-1, ' ', false, json::error_handler_t::replace);
        }

        // Indented like dump(4), except that an array of scalars (a vector, a
        // colour) stays on one line.
        void print(const json& value, std::string& out, std::size_t indent)
        {
            if (value.is_object())
            {
                if (value.empty())
                {
                    out += "{}";
                    return;
                }
                out += "{\n";
                std::size_t index = 0;
                for (auto it = value.begin(); it != value.end(); ++it, ++index)
                {
                    out.append(indent + 4, ' ');
                    out += print_scalar(json(it.key()));
                    out += ": ";
                    print(it.value(), out, indent + 4);
                    out += index + 1 < value.size() ? ",\n" : "\n";
                }
                out.append(indent, ' ');
                out += '}';
                return;
            }
            if (value.is_array())
            {
                if (value.empty())
                {
                    out += "[]";
                    return;
                }
                const bool flat = std::none_of(
                    value.begin(), value.end(), [](const json& element) { return element.is_structured(); });
                if (flat)
                {
                    out += '[';
                    for (std::size_t i = 0; i < value.size(); ++i)
                    {
                        out += i == 0 ? "" : ", ";
                        out += print_scalar(value[i]);
                    }
                    out += ']';
                    return;
                }
                out += "[\n";
                for (std::size_t i = 0; i < value.size(); ++i)
                {
                    out.append(indent + 4, ' ');
                    print(value[i], out, indent + 4);
                    out += i + 1 < value.size() ? ",\n" : "\n";
                }
                out.append(indent, ' ');
                out += ']';
                return;
            }
            out += print_scalar(value);
        }

        std::string node_label(const node& target)
        {
            return target.name().empty() ? std::string{"<unnamed>"} : std::string{target.name().view()};
        }

        // One problem a save met, however many nodes it met it on.
        struct save_note
        {
            std::string message;
            std::string first_node;
            std::size_t count{0};
        };

        struct save_state
        {
            const type_registry& registry;
            // The database asset references are written with GUIDs from; null writes paths alone.
            const assets::asset_database* database{nullptr};
            json nodes = json::array();
            int64_t next_id{1};
            std::vector<save_note> notes{};
            // The objects of a split scene whose nodes the save leaves out though they are in the scene.
            std::set<core::guid> left_out{};
        };

        // Records @p message against @p owner; finish() logs each distinct
        // message once, with how many nodes it concerned.
        void note(save_state& state, const node& owner, std::string message)
        {
            for (save_note& existing : state.notes)
            {
                if (existing.message == message)
                {
                    ++existing.count;
                    return;
                }
            }
            state.notes.push_back(save_note{std::move(message), node_label(owner), 1});
        }

        // Records that @p top and all below it are not saved, for the reason @p message.
        void leave_out(save_state& state, const node& top, std::string message)
        {
            note(state, top, std::move(message));
            std::vector<const node*> pending{&top};
            while (!pending.empty())
            {
                const node* current = pending.back();
                pending.pop_back();
                if (!current->object_id().is_nil())
                {
                    state.left_out.insert(current->object_id());
                }
                pending.insert(pending.end(), current->children().begin(), current->children().end());
            }
        }

        json placeholder_entry(const std::string& type_name, const std::string& reason)
        {
            json entry = json::object();
            if (!type_name.empty())
            {
                entry["type"] = type_name;
            }
            entry["placeholder"] = reason;
            return entry;
        }

        json save_registered(save_state& state, const node& owner, const type_info& type, const void* object)
        {
            const std::string reason = type.placeholder_reason ? type.placeholder_reason(object) : std::string{};
            if (!reason.empty())
            {
                note(state, owner, type.name + " saved as a placeholder: " + reason);
                return placeholder_entry(type.name, reason);
            }
            if (type.lossy_reason)
            {
                const std::string lossy = type.lossy_reason(object, services_of(owner));
                if (!lossy.empty())
                {
                    note(state, owner, type.name + ": " + lossy);
                }
            }

            json fields = json::object();
            for (const field_info& field : type.fields)
            {
                if (field.has_value() && field.applies_to(object))
                {
                    fields[field.name] = encode_value(state.registry, field.get(object), &field, state.database);
                }
            }
            // Then whatever this one object carries beyond its type's fields
            // (a scripted behaviour's properties).
            for (const field_info& field : type.extra_fields(object))
            {
                if (field.has_value() && field.applies_to(object))
                {
                    fields[field.name] = encode_value(state.registry, field.get(object), &field, state.database);
                }
            }
            json entry = json::object();
            entry["type"] = type.name;
            entry["fields"] = std::move(fields);
            return entry;
        }

        json save_behavior(save_state& state, node& owner, const behavior& logic)
        {
            const type_info* type = state.registry.find(std::type_index{typeid(logic)});
            if (type == nullptr || type->category != type_category::behavior)
            {
                note(state,
                     owner,
                     std::string{"a behaviour of type "} + typeid(logic).name() +
                         " has no registered name; saved as a placeholder");
                return placeholder_entry({}, "a behaviour of a type with no registered name");
            }
            return save_registered(state, owner, *type, dynamic_cast<const void*>(&logic));
        }

        json save_components(save_state& state, node& owner)
        {
            // Compared by key: a component type's std::type_index may come
            // from another binary than this one's typeid.
            const core::type_key placeholder_type = core::type_key_of<placeholder_component>();
            const core::type_key behavior_type = core::type_key_of<behavior_component>();
            const core::type_key instance_type = core::type_key_of<prefab_instance_component>();
            const core::type_key prefab_node_type = core::type_key_of<prefab_node_component>();

            json entries = json::array();
            for (const std::type_index type_index : owner.component_types())
            {
                const core::type_key type = core::type_key_of(type_index);
                if (type == placeholder_type || type == instance_type || type == prefab_node_type)
                {
                    continue;
                }
                if (type == behavior_type)
                {
                    // One entry per behaviour, in the order they were added;
                    // an empty behavior_component carries nothing to save.
                    if (const behavior_component* holder = owner.get_component<behavior_component>())
                    {
                        for (std::size_t i = 0; i < holder->size(); ++i)
                        {
                            entries.push_back(save_behavior(state, owner, *holder->at(i)));
                        }
                    }
                    continue;
                }
                const type_info* info = state.registry.find(type_index);
                if (info == nullptr || info->category != type_category::component)
                {
                    note(state,
                         owner,
                         std::string{"a component of type "} + type_index.name() +
                             " has no registered name; saved as a placeholder");
                    entries.push_back(placeholder_entry({}, "a component of a type with no registered name"));
                    continue;
                }
                entries.push_back(save_registered(state, owner, *info, info->find(owner)));
            }

            // The entries a load parked go back where they were in the file.
            // They are in file order, so inserting each at its position
            // interleaves them with the rebuilt components exactly as before.
            if (const placeholder_component* parked = owner.get_component<placeholder_component>())
            {
                for (const placeholder_component::entry& held : parked->entries)
                {
                    json entry = json::parse(held.text, nullptr, false);
                    if (entry.is_discarded())
                    {
                        continue;
                    }
                    const std::size_t position = std::min(held.position, entries.size());
                    entries.insert(entries.begin() + static_cast<std::ptrdiff_t>(position), std::move(entry));
                }
            }
            return entries;
        }

        // The entry of @p nodes whose "id" is @p id, or null.
        json* find_entry(json& nodes, int64_t id)
        {
            for (json& entry : nodes)
            {
                const auto it = entry.is_object() ? entry.find("id") : entry.end();
                if (it != entry.end() && it->is_number_integer() && it->get<int64_t>() == id)
                {
                    return &entry;
                }
            }
            return nullptr;
        }

        void save_node(save_state& state, node& target, const json& parent_id);

        // Whether @p a and @p b, the values of field @p field_name of
        // component type @p type_name in a prefab and in an instance, are the
        // same value: asset references are compared by the reference they
        // resolve to (one may carry a GUID the other lacks), anything else as
        // written.
        bool same_value(const save_state& state,
                        const std::string& type_name,
                        const std::string& field_name,
                        const json& a,
                        const json& b)
        {
            const type_info* type = state.registry.find(type_name);
            const field_info* field = type != nullptr ? type->find_field(field_name) : nullptr;
            if (field != nullptr && field->kind == field_kind::asset_ref)
            {
                std::string problem;
                const std::optional<std::string> left = decode_asset_reference(a, state.database, problem);
                const std::optional<std::string> right = decode_asset_reference(b, state.database, problem);
                return left.has_value() && right.has_value() && *left == *right;
            }
            return a == b;
        }

        // The component entries of @p entries by type, skipping placeholders;
        // the first of a type wins.
        std::unordered_map<std::string, const json*> components_by_type(const json& entries)
        {
            std::unordered_map<std::string, const json*> by_type;
            if (!entries.is_array())
            {
                return by_type;
            }
            for (const json& component : entries)
            {
                if (component.is_object() && component.contains("type") && component["type"].is_string() &&
                    !component.contains("placeholder"))
                {
                    by_type.emplace(component["type"].get<std::string>(), &component);
                }
            }
            return by_type;
        }

        // Appends to @p overrides what @p live, the node of a prefab instance
        // made from prefab entry @p original, differs from it in; the root's
        // name, flag and pose belong to the instance entry, not to overrides.
        void
        diff_prefab_node(save_state& state, node& live, const json& original, int64_t id, bool is_root, json& overrides)
        {
            const auto add = [&overrides, id](const std::string& property, json value)
            {
                json item = json::object();
                item["node"] = json::array({id});
                item["property"] = property;
                item["value"] = std::move(value);
                overrides.push_back(std::move(item));
            };
            if (!is_root)
            {
                const std::string name{live.name().view()};
                if (original.value("name", std::string{}) != name)
                {
                    add("name", json(name));
                }
                if (original.value("active", true) != live.is_active())
                {
                    add("active", json(live.is_active()));
                }
                const core::math::dvec3 position = live.transform.get_position();
                const core::math::quat rotation = live.transform.get_quaternion();
                const core::math::vec3 scale = live.transform.get_scale();
                const json pose = original.value("transform", json::object());
                const std::array<std::pair<const char*, json>, 3> parts = {{
                    {"position", position_array(position)},
                    {"rotation", number_array({rotation.w, rotation.x, rotation.y, rotation.z})},
                    {"scale", number_array({scale.x, scale.y, scale.z})},
                }};
                for (const auto& [part, value] : parts)
                {
                    if (!pose.contains(part) || pose[part] != value)
                    {
                        add(std::string{"transform."} + part, value);
                    }
                }
            }

            const json live_components = save_components(state, live);
            // The pointers components_by_type returns point into these, which outlive them.
            const json original_components = original.value("components", json::array());
            const auto prefab_components = components_by_type(original_components);
            const auto instance_components = components_by_type(live_components);
            for (const auto& [type_name, component] : instance_components)
            {
                const auto in_prefab = prefab_components.find(type_name);
                if (in_prefab == prefab_components.end())
                {
                    note(state,
                         live,
                         "a " + type_name +
                             " component added to a prefab instance is not saved (an instance stores overrides of "
                             "its prefab's properties only)");
                    continue;
                }
                const json prefab_fields = in_prefab->second->value("fields", json::object());
                const json instance_fields = component->value("fields", json::object());
                for (const auto& [field_name, value] : instance_fields.items())
                {
                    if (!prefab_fields.contains(field_name) ||
                        !same_value(state, type_name, field_name, prefab_fields[field_name], value))
                    {
                        std::string property = type_name;
                        property += '.';
                        property += field_name;
                        add(property, value);
                    }
                }
            }
            for (const auto& [type_name, component] : prefab_components)
            {
                if (!instance_components.contains(type_name))
                {
                    note(state,
                         live,
                         "a " + type_name +
                             " component removed from a prefab instance comes back on load (an instance stores "
                             "overrides of its prefab's properties only)");
                }
            }
        }

        // Writes @p root, the root of a prefab instance, as a prefab entry:
        // its own name, flag and pose, the prefab it links to and what its
        // nodes override of the prefab as it was read; then any node added
        // right under the root, as an ordinary child of the entry.
        void save_prefab_instance(save_state& state,
                                  node& root,
                                  const prefab_instance_component& link,
                                  const json& parent_id)
        {
            const int64_t id = state.next_id++;
            json prefab_nodes = scene_io::contents_of(link.prefab).value("nodes", json::array());
            json overrides = json::array();
            std::vector<node*> added;

            // Depth first, parents before children, as the prefab lists them.
            std::vector<std::pair<node*, bool>> pending{{&root, true}};
            while (!pending.empty())
            {
                auto [current, is_root] = pending.back();
                pending.pop_back();
                if (current->is_destroy_pending())
                {
                    continue;
                }
                const auto* from_prefab = current->get_component<prefab_node_component>();
                if (from_prefab == nullptr)
                {
                    if (current->parent() == &root)
                    {
                        added.push_back(current);
                    }
                    else
                    {
                        leave_out(state,
                                  *current,
                                  "a node added inside a prefab instance, below its root, is not saved; add it under "
                                  "the instance's root, or to the prefab");
                    }
                    continue;
                }
                if (!is_root && current->get_component<prefab_instance_component>() != nullptr)
                {
                    leave_out(
                        state, *current, "a prefab instance inside another is not saved; nesting is not supported");
                    continue;
                }
                if (const json* original = find_entry(prefab_nodes, from_prefab->id))
                {
                    diff_prefab_node(state, *current, *original, from_prefab->id, is_root, overrides);
                }
                else
                {
                    note(state, *current, "a node of a prefab instance is no longer in its prefab; not saved");
                }
                const auto& children = current->children();
                for (auto child = children.rbegin(); child != children.rend(); ++child)
                {
                    if (*child != nullptr && !(*child)->is_transient())
                    {
                        pending.emplace_back(*child, false);
                    }
                }
            }

            const core::math::dvec3 position = root.transform.get_position();
            const core::math::quat rotation = root.transform.get_quaternion();
            const core::math::vec3 scale = root.transform.get_scale();
            json transform = json::object();
            transform["position"] = position_array(position);
            transform["rotation"] = number_array({rotation.w, rotation.x, rotation.y, rotation.z});
            transform["scale"] = number_array({scale.x, scale.y, scale.z});

            json entry = json::object();
            entry["id"] = id;
            entry["name"] = std::string{root.name().view()};
            entry["parent"] = parent_id;
            entry["active"] = root.is_active();
            entry["transform"] = std::move(transform);
            entry["prefab"] = encode_asset_reference(link.reference, state.database);
            entry["overrides"] = std::move(overrides);
            state.nodes.push_back(std::move(entry));

            for (node* child : added)
            {
                save_node(state, *child, json(id));
            }
        }

        void save_node(save_state& state, node& target, const json& parent_id)
        {
            // Code builds a transient subtree again from what is saved.
            if (target.is_transient())
            {
                return;
            }
            if (const auto* link = target.get_component<prefab_instance_component>(); link != nullptr)
            {
                if (!target.is_destroy_pending())
                {
                    save_prefab_instance(state, target, *link, parent_id);
                }
                return;
            }
            if (target.is_destroy_pending())
            {
                return;
            }
            const int64_t id = state.next_id++;

            const core::math::dvec3 position = target.transform.get_position();
            const core::math::quat rotation = target.transform.get_quaternion();
            const core::math::vec3 scale = target.transform.get_scale();
            json transform = json::object();
            transform["position"] = position_array(position);
            transform["rotation"] = number_array({rotation.w, rotation.x, rotation.y, rotation.z});
            transform["scale"] = number_array({scale.x, scale.y, scale.z});

            json entry = json::object();
            entry["id"] = id;
            entry["name"] = std::string{target.name().view()};
            entry["parent"] = parent_id;
            entry["active"] = target.is_active();
            entry["transform"] = std::move(transform);
            entry["components"] = save_components(state, target);
            state.nodes.push_back(std::move(entry));

            for (node* child : target.children())
            {
                if (child != nullptr)
                {
                    save_node(state, *child, json(id));
                }
            }
        }

        scene_document finish(save_state& state)
        {
            for (const save_note& problem : state.notes)
            {
                if (problem.count == 1)
                {
                    LOG_WRN("scene save: node '%s': %s", problem.first_node.c_str(), problem.message.c_str());
                }
                else
                {
                    LOG_WRN("scene save: node '%s' and %zu more: %s",
                            problem.first_node.c_str(),
                            problem.count - 1,
                            problem.message.c_str());
                }
            }

            json document = json::object();
            document["format"] = k_format;
            document["version"] = k_version;
            document["nodes"] = std::move(state.nodes);
            return scene_io::make(std::move(document), k_version);
        }

        // A top-level node's identity in a split scene: its object file's GUID and its order among its siblings.
        struct object_key
        {
            core::guid id;
            double order{std::numeric_limits<double>::quiet_NaN()};
        };

        // The order objects are joined in: by order, ties broken by GUID.
        bool joined_before(const object_key& a, const object_key& b)
        {
            return a.order != b.order ? a.order < b.order : a.id < b.id;
        }

        // Gives @p keys from @p first up to @p end ascending orders between
        // @p low and @p high, a whole step apart where one of them is open.
        void number_between(std::vector<object_key>& keys,
                            std::size_t first,
                            std::size_t end,
                            const std::optional<double>& low,
                            const std::optional<double>& high)
        {
            const auto count = static_cast<double>(end - first);
            for (std::size_t i = first; i < end; ++i)
            {
                const auto step = static_cast<double>(i - first + 1);
                if (low.has_value() && high.has_value())
                {
                    keys[i].order = *low + (*high - *low) * step / (count + 1.0);
                }
                else if (high.has_value())
                {
                    keys[i].order = *high - (count - step + 1.0);
                }
                else
                {
                    keys[i].order = low.value_or(0.0) + step;
                }
            }
        }

        // Gives @p keys, the top-level nodes in sibling order, the GUIDs and
        // orders a split save writes: a nil or repeated GUID gets a new one,
        // and the orders are made to ascend in sibling order while changing
        // as few as possible — the longest run of objects whose orders
        // already ascend keeps them, and each one between is placed between
        // its neighbours (after the last, before the first) — so moving,
        // adding or removing one object rewrites no other object's file.
        // @p held are the objects the scene holds back, whose files are not
        // this save's to write: no key takes the GUID of one, and an order
        // given here falls beside theirs, not on one. An object after the
        // last is after them all, one before the first before them all, and
        // one between two ahead of those held back between the two.
        void assign_object_orders(std::vector<object_key>& keys, std::vector<object_key> held)
        {
            std::set<core::guid> seen;
            for (const object_key& other : held)
            {
                seen.insert(other.id);
            }
            for (object_key& key : keys)
            {
                if (key.id.is_nil() || !seen.insert(key.id).second)
                {
                    key.id = core::guid::generate();
                    seen.insert(key.id);
                }
            }
            std::erase_if(held, [](const object_key& other) { return !std::isfinite(other.order); });
            std::sort(held.begin(), held.end(), joined_before);
            const std::size_t count = keys.size();
            // The longest ascending run among the objects with an order:
            // tails[n] ends the best run of n + 1, previous links each back.
            std::vector<std::size_t> tails;
            std::vector<std::size_t> previous(count, count);
            for (std::size_t i = 0; i < count; ++i)
            {
                if (!std::isfinite(keys[i].order))
                {
                    continue;
                }
                const auto position = std::lower_bound(tails.begin(),
                                                       tails.end(),
                                                       i,
                                                       [&](std::size_t tail, std::size_t item)
                                                       { return joined_before(keys[tail], keys[item]); });
                previous[i] = position == tails.begin() ? count : *(position - 1);
                if (position == tails.end())
                {
                    tails.push_back(i);
                }
                else
                {
                    *position = i;
                }
            }
            std::vector<bool> kept(count, false);
            for (std::size_t i = tails.empty() ? count : tails.back(); i < count; i = previous[i])
            {
                kept[i] = true;
            }
            for (std::size_t first = 0; first < count;)
            {
                if (kept[first])
                {
                    ++first;
                    continue;
                }
                std::size_t end = first;
                while (end < count && !kept[end])
                {
                    ++end;
                }
                std::optional<double> low = first > 0 ? std::optional<double>{keys[first - 1].order} : std::nullopt;
                std::optional<double> high = end < count ? std::optional<double>{keys[end].order} : std::nullopt;
                if (low.has_value() && high.has_value())
                {
                    const auto next = std::upper_bound(held.begin(), held.end(), keys[first - 1], joined_before);
                    high = next != held.end() ? std::min(*high, next->order) : *high;
                }
                else if (high.has_value() && !held.empty())
                {
                    high = std::min(*high, held.front().order);
                }
                else if (!held.empty())
                {
                    low = std::max(low.value_or(held.back().order), held.back().order);
                }
                number_between(keys, first, end, low, high);
                first = end;
            }
            // Orders bisected past what a double holds, or tied where a new
            // GUID sorts the wrong way: number them all afresh, each where it
            // was among the objects held back.
            const bool ascending = std::adjacent_find(keys.begin(),
                                                      keys.end(),
                                                      [](const object_key& a, const object_key& b)
                                                      { return !joined_before(a, b); }) == keys.end();
            auto next = held.begin();
            for (std::size_t first = 0; first < count && !ascending;)
            {
                next = std::upper_bound(next, held.end(), keys[first], joined_before);
                std::size_t end = first + 1;
                while (end < count && (next == held.end() || !joined_before(*next, keys[end])))
                {
                    ++end;
                }
                number_between(keys,
                               first,
                               end,
                               next != held.begin() ? std::optional<double>{(next - 1)->order} : std::nullopt,
                               next != held.end() ? std::optional<double>{next->order} : std::nullopt);
                first = end;
            }
        }

        // @p entry with its object's "guid" (and, when set, "order") right after its "id".
        json with_object_keys(json entry, const core::guid& id, std::optional<double> order)
        {
            json out = json::object();
            const auto entry_id = entry.find("id");
            if (entry_id != entry.end())
            {
                out["id"] = std::move(*entry_id);
            }
            out["guid"] = id.to_string();
            if (order.has_value())
            {
                out["order"] = *order;
            }
            for (auto it = entry.begin(); it != entry.end(); ++it)
            {
                if (it.key() != "id" && it.key() != "guid" && it.key() != "order")
                {
                    out[it.key()] = std::move(it.value());
                }
            }
            return out;
        }

        // Saves every node under @p scene's root. Each top-level node that has
        // an object GUID carries it; with @p split every one gets a GUID and an
        // order (assign_object_orders, beside the objects @p held), kept on the
        // node and written with it. @p left_out, when not null, receives the
        // objects whose nodes are in the scene but not in the document.
        scene_document save_scene_nodes(runtime::scene& scene,
                                        bool split,
                                        const std::vector<object_key>& held = {},
                                        std::set<core::guid>* left_out = nullptr)
        {
            save_state state{.registry = default_type_registry(), .database = database_of(scene.services())};
            std::vector<std::pair<std::size_t, node*>> tops;
            for (node* child : scene.root.children())
            {
                if (child == nullptr)
                {
                    continue;
                }
                const std::size_t first = state.nodes.size();
                save_node(state, *child, json(nullptr));
                if (state.nodes.size() > first)
                {
                    tops.emplace_back(first, child);
                }
            }
            if (split)
            {
                std::vector<object_key> keys;
                keys.reserve(tops.size());
                for (const auto& [index, top] : tops)
                {
                    keys.push_back(object_key{top->object_id(), top->object_order()});
                }
                assign_object_orders(keys, held);
                for (std::size_t i = 0; i < tops.size(); ++i)
                {
                    tops[i].second->set_object_id(keys[i].id);
                    tops[i].second->set_object_order(keys[i].order);
                }
            }
            for (const auto& [index, top] : tops)
            {
                if (!top->object_id().is_nil())
                {
                    state.nodes[index] =
                        with_object_keys(std::move(state.nodes[index]),
                                         top->object_id(),
                                         split ? std::optional<double>{top->object_order()} : std::nullopt);
                }
            }
            if (left_out != nullptr)
            {
                *left_out = std::move(state.left_out);
            }
            return finish(state);
        }

        std::string object_file_name(const core::guid& id)
        {
            return id.to_string() + std::string{assets::scene_object_extension};
        }

        // The object files of the split form of @p whole, a document's
        // contents, by object: each top-level node entry with the entries
        // below it, ids renumbered from 1 in the file, under the entry's
        // "guid" and "order" (given where it has none, assign_object_orders,
        // beside the objects @p held, which @p whole leaves out).
        std::vector<std::pair<core::guid, std::string>> split_objects(const json& whole,
                                                                      const std::vector<object_key>& held)
        {
            struct pending_object
            {
                json nodes = json::array();
                std::unordered_map<int64_t, int64_t> local;
            };
            std::vector<pending_object> objects;
            std::vector<object_key> keys;
            std::unordered_map<int64_t, std::size_t> object_of;
            const auto nodes = whole.find("nodes");
            if (nodes == whole.end() || !nodes->is_array())
            {
                return {};
            }
            for (const json& entry : *nodes)
            {
                if (!entry.is_object())
                {
                    continue;
                }
                const auto parent = entry.find("parent");
                const auto owner = parent != entry.end() && parent->is_number_integer()
                                       ? object_of.find(parent->get<int64_t>())
                                       : object_of.end();
                const bool top = owner == object_of.end();
                std::size_t index = 0;
                if (top)
                {
                    object_key key;
                    const auto guid = entry.find("guid");
                    if (guid != entry.end() && guid->is_string())
                    {
                        key.id = core::guid::parse(guid->get<std::string>()).value_or(core::guid{});
                    }
                    const auto order = entry.find("order");
                    if (order != entry.end() && order->is_number())
                    {
                        key.order = order->get<double>();
                    }
                    index = objects.size();
                    objects.emplace_back();
                    keys.push_back(key);
                }
                else
                {
                    index = owner->second;
                }
                pending_object& object = objects[index];
                const int64_t local_id = static_cast<int64_t>(object.nodes.size()) + 1;
                const auto id = entry.find("id");
                if (id != entry.end() && id->is_number_integer())
                {
                    object_of[id->get<int64_t>()] = index;
                    object.local[id->get<int64_t>()] = local_id;
                }
                json local = json::object();
                local["id"] = local_id;
                for (auto it = entry.begin(); it != entry.end(); ++it)
                {
                    if (it.key() == "id" || it.key() == "guid" || it.key() == "order")
                    {
                        continue;
                    }
                    if (it.key() == "parent")
                    {
                        local["parent"] = top ? json(nullptr) : json(object.local.at(it.value().get<int64_t>()));
                        continue;
                    }
                    local[it.key()] = it.value();
                }
                object.nodes.push_back(std::move(local));
            }
            assign_object_orders(keys, held);
            std::vector<std::pair<core::guid, std::string>> files;
            files.reserve(objects.size());
            for (std::size_t i = 0; i < objects.size(); ++i)
            {
                json document = json::object();
                document["format"] = std::string{assets::scene_object_format};
                document["version"] = k_version;
                document["guid"] = keys[i].id.to_string();
                document["order"] = keys[i].order;
                document["nodes"] = std::move(objects[i].nodes);
                std::string text;
                print(document, text, 0);
                text += '\n';
                files.emplace_back(keys[i].id, std::move(text));
            }
            return files;
        }

        // Whether @p entry, of a document joined from object files, is an object's own node, which carries its GUID.
        bool is_object_entry(const json& entry)
        {
            return entry.is_object() && entry.contains("guid");
        }

        // The objects of @p contents, a document joined from object files.
        std::set<core::guid> object_ids_of(const json& contents)
        {
            std::set<core::guid> ids;
            for (const json& entry : contents["nodes"])
            {
                if (is_object_entry(entry))
                {
                    ids.insert(core::guid::parse(entry["guid"].get<std::string>()).value_or(core::guid{}));
                }
            }
            return ids;
        }

        struct load_state
        {
            const type_registry& registry;
            // The services of the scene being loaded into, for the setters
            // and factories that need its engine; null when it has none.
            const engine_services* services{nullptr};
            // Whether an object whose own node cannot be built, an instance of a prefab that cannot be read, leaves
            // out the rest of its file too, which a save then keeps: the document is joined from object files.
            bool whole_objects{false};
            std::size_t kept{0};
        };

        // Parks @p entry on @p owner so the next save writes it back.
        void park(load_state& state, node& owner, std::size_t position, const json& entry)
        {
            placeholder_component* parked = owner.get_component<placeholder_component>();
            if (parked == nullptr)
            {
                parked = owner.add_component(placeholder_component{});
            }
            if (parked == nullptr)
            {
                return;
            }
            parked->entries.push_back(
                placeholder_component::entry{position, entry.dump(-1, ' ', false, json::error_handler_t::replace)});
            ++state.kept;
        }

        // Applies the registered fields present in @p fields to @p object, in
        // the type's field order. A field of the wrong shape (or one that does
        // not apply) is skipped with a warning; false when a setter refused
        // its value, which leaves the object unfit to attach.
        bool apply_fields(
            load_state& state, const std::string& where, const type_info& type, void* object, const json& fields)
        {
            bool applied = true;
            auto apply_one = [&](const field_info& field)
            {
                const auto it = fields.find(field.name);
                if (it == fields.end())
                {
                    return;
                }
                if (!field.applies_to(object))
                {
                    LOG_WRN("%s: field '%s' does not apply here; ignored", where.c_str(), field.name.c_str());
                    return;
                }
                std::string problem;
                std::optional<field_value> decoded =
                    decode_value(state.registry, field, *it, database_of(state.services), problem);
                if (!decoded.has_value())
                {
                    LOG_WRN("%s: field '%s' %s; ignored", where.c_str(), field.name.c_str(), problem.c_str());
                    return;
                }
                if (!field.set(object, *decoded, state.services))
                {
                    LOG_WRN("%s: field '%s' could not be applied", where.c_str(), field.name.c_str());
                    applied = false;
                }
            };
            for (const field_info& field : type.fields)
            {
                apply_one(field);
            }
            // Asked only once the type's own fields are in: they can decide
            // what the object carries (a script path, its properties). An
            // object that refused one of those is not asked, and the entry
            // is kept as it is, so its other fields are not called unknown.
            const bool complete = applied || !type.instance_fields;
            const std::vector<field_info> extra = applied ? type.extra_fields(object) : std::vector<field_info>{};
            for (const field_info& field : extra)
            {
                apply_one(field);
            }
            for (auto it = fields.begin(); it != fields.end() && complete; ++it)
            {
                const bool known = type.find_field(it.key()) != nullptr ||
                                   std::any_of(extra.begin(),
                                               extra.end(),
                                               [&](const field_info& field) { return field.name == it.key(); });
                if (!known)
                {
                    LOG_WRN("%s: unknown field '%s' ignored", where.c_str(), it.key().c_str());
                }
            }
            return applied;
        }

        void load_component(load_state& state, node& owner, std::size_t position, const json& entry)
        {
            PROFILE_SCOPE("scene: load component");
            const std::string label = "scene load: node '" + node_label(owner) + "'";
            if (!entry.is_object())
            {
                LOG_WRN("%s: component entry %zu is not an object; kept as a placeholder", label.c_str(), position);
                park(state, owner, position, entry);
                return;
            }
            const auto type_it = entry.find("type");
            if (entry.contains("placeholder") || type_it == entry.end() || !type_it->is_string())
            {
                // Saved as a placeholder: it stays one.
                park(state, owner, position, entry);
                return;
            }

            const std::string type_name = type_it->get<std::string>();
            const type_info* type = state.registry.find(type_name);
            if (type == nullptr || type->category == type_category::object)
            {
                LOG_WRN("%s: no component or behaviour is registered as '%s'; kept as a placeholder",
                        label.c_str(),
                        type_name.c_str());
                park(state, owner, position, entry);
                return;
            }

            const std::string where = label + ": " + type_name;
            static const json no_fields = json::object();
            const auto fields_it = entry.find("fields");
            if (fields_it != entry.end() && !fields_it->is_object())
            {
                LOG_WRN("%s: \"fields\" is not an object; ignored", where.c_str());
            }
            const json& fields = fields_it != entry.end() && fields_it->is_object() ? *fields_it : no_fields;

            // The fields are applied before the component attaches, so it
            // registers with the renderer (or the camera / light registry)
            // already configured, and one that turns out unfit is dropped
            // without ever having been attached.
            std::string refused;
            auto configure = [&](void* object)
            {
                if (!apply_fields(state, where, *type, object, fields))
                {
                    refused = "a field could not be applied";
                    return false;
                }
                if (type->placeholder_reason)
                {
                    refused = type->placeholder_reason(object);
                }
                return refused.empty();
            };

            bool attached = false;
            if (type->category == type_category::behavior)
            {
                // Behaviours add up: each entry joins the node's behaviours,
                // after those restored before it.
                std::unique_ptr<behavior> logic =
                    type->create_behavior ? type->create_behavior(state.services) : nullptr;
                if (logic != nullptr && configure(dynamic_cast<void*>(logic.get())))
                {
                    if (behavior_component* holder = owner.get_component<behavior_component>())
                    {
                        attached = holder->add(owner, std::move(logic)) != nullptr;
                    }
                    else
                    {
                        attached = owner.add_component(behavior_component{std::move(logic)}) != nullptr;
                    }
                }
            }
            else
            {
                if (type->find(owner) != nullptr)
                {
                    LOG_WRN("%s: the node already has one; this one replaces it", where.c_str());
                }
                attached = type->attach(owner, configure);
            }

            if (!attached)
            {
                LOG_WRN("%s: not restored (%s); kept as a placeholder",
                        where.c_str(),
                        refused.empty() ? "the node did not take it" : refused.c_str());
                park(state, owner, position, entry);
            }
        }

        void apply_transform(node& target, const json& entry)
        {
            const auto it = entry.find("transform");
            if (it == entry.end())
            {
                return;
            }
            if (!it->is_object())
            {
                LOG_WRN("scene load: node '%s': \"transform\" is not an object; ignored", node_label(target).c_str());
                return;
            }
            const json& transform = *it;
            auto numbers = [&](const char* key, std::size_t count) -> std::optional<std::array<float, 4>>
            {
                const auto field = transform.find(key);
                if (field == transform.end())
                {
                    return std::nullopt;
                }
                auto read = read_numbers(*field, count);
                if (!read.has_value())
                {
                    LOG_WRN("scene load: node '%s': transform %s is not an array of %zu numbers; ignored",
                            node_label(target).c_str(),
                            key,
                            count);
                }
                return read;
            };

            if (const auto field = transform.find("position"); field != transform.end())
            {
                if (const auto position = read_position(*field))
                {
                    target.transform.set_position(*position);
                }
                else
                {
                    LOG_WRN("scene load: node '%s': transform position is not an array of 3 numbers; ignored",
                            node_label(target).c_str());
                }
            }
            if (const auto rotation = numbers("rotation", 4))
            {
                const core::math::quat q{(*rotation)[0], (*rotation)[1], (*rotation)[2], (*rotation)[3]};
                const float length = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
                // A saved rotation is restored bit for bit (normalising it
                // again could move its last bit); a hand-written one that is
                // not unit length is normalised.
                if (std::abs(length - 1.0f) <= k_unit_tolerance)
                {
                    target.transform.set_quaternion_exact(q);
                }
                else
                {
                    target.transform.set_quaternion(q);
                }
            }
            if (const auto scale = numbers("scale", 3))
            {
                target.transform.set_scale(core::math::vec3{(*scale)[0], (*scale)[1], (*scale)[2]});
            }
        }

        std::string describe_id(const json& value)
        {
            return value.is_primitive() ? print_scalar(value) : std::string{"?"};
        }

        // Upgrades a version 1 or 2 document to the current version in
        // place. Version 2 changed only how an asset reference may be
        // written — also as {"guid", "path"} — so a version 1 reference, a
        // path string, is a valid reference as it is; version 3 added prefab
        // entries and version 4 the split form and a top-level node's object
        // keys, which an older document has none of. The migration therefore
        // only restamps the version; the next save writes each reference
        // whose file the asset database knows with its GUID.
        void migrate(json& document)
        {
            document["version"] = k_version;
        }

        node* instantiate_prefab_entry(
            load_state& state, runtime::scene& scene, const json& entry, node& parent, bool in_prefab);

        // Gives @p target the identity a top-level entry carries in a split
        // scene: its object file's "guid" and "order".
        void apply_object_keys(node& target, const json& entry)
        {
            const auto guid = entry.find("guid");
            if (guid != entry.end() && guid->is_string())
            {
                if (const std::optional<core::guid> id = core::guid::parse(guid->get<std::string>()))
                {
                    target.set_object_id(*id);
                }
            }
            const auto order = entry.find("order");
            if (order != entry.end() && order->is_number())
            {
                target.set_object_order(order->get<double>());
            }
        }

        // Builds the node entries @p nodes under @p parent, in file order,
        // recording each created node by its id in @p by_id and each top-level
        // one in @p roots. @p in_prefab is set while building a prefab's own
        // nodes, where a prefab entry (a nested prefab) is not supported yet.
        void instantiate_entries(load_state& state,
                                 runtime::scene& scene,
                                 const json& nodes,
                                 node& parent,
                                 std::vector<node*>& roots,
                                 std::unordered_map<int64_t, node*>& by_id,
                                 bool in_prefab)
        {
            // Whether the entries are those of an object that is left out. They go up to the next object's own.
            bool left_out = false;
            for (const json& entry : nodes)
            {
                if (!entry.is_object())
                {
                    LOG_WRN("scene load: a node entry is not an object; skipped");
                    continue;
                }
                left_out = left_out && !is_object_entry(entry);
                if (left_out)
                {
                    continue;
                }

                // The format lists every parent before its children.
                node* target_parent = &parent;
                const auto parent_it = entry.find("parent");
                if (parent_it != entry.end() && !parent_it->is_null())
                {
                    const auto found =
                        parent_it->is_number_integer() ? by_id.find(parent_it->get<int64_t>()) : by_id.end();
                    if (found != by_id.end())
                    {
                        target_parent = found->second;
                    }
                    else
                    {
                        LOG_WRN("scene load: node %s names parent %s, which is not listed before it; placed at the top "
                                "level",
                                describe_id(entry.value("id", json(nullptr))).c_str(),
                                describe_id(*parent_it).c_str());
                    }
                }

                if (entry.contains("prefab"))
                {
                    node* instance = instantiate_prefab_entry(state, scene, entry, *target_parent, in_prefab);
                    const auto instance_id = entry.find("id");
                    if (instance != nullptr && instance_id != entry.end() && instance_id->is_number_integer())
                    {
                        by_id.emplace(instance_id->get<int64_t>(), instance);
                    }
                    if (instance != nullptr && target_parent == &parent)
                    {
                        apply_object_keys(*instance, entry);
                        roots.push_back(instance);
                    }
                    left_out = instance == nullptr && state.whole_objects && !in_prefab && is_object_entry(entry);
                    continue;
                }

                const auto name_it = entry.find("name");
                const std::string name =
                    name_it != entry.end() && name_it->is_string() ? name_it->get<std::string>() : "";
                node& created = scene.create_node(core::string_id{name}, target_parent);

                const auto id_it = entry.find("id");
                if (id_it != entry.end() && id_it->is_number_integer())
                {
                    if (!by_id.emplace(id_it->get<int64_t>(), &created).second)
                    {
                        LOG_WRN("scene load: node id %s is used twice; children name the first",
                                describe_id(*id_it).c_str());
                    }
                }

                apply_transform(created, entry);

                const auto components = entry.find("components");
                if (components != entry.end() && components->is_array())
                {
                    for (std::size_t position = 0; position < components->size(); ++position)
                    {
                        load_component(state, created, position, (*components)[position]);
                    }
                }

                // After the components, so a disabled node hides them through
                // the usual on_active_changed (as scene::clone does it). From
                // inside a walk the flag waits for the scene's next drain, as
                // the node's link under its parent does.
                const auto active = entry.find("active");
                if (active != entry.end() && active->is_boolean() && !active->get<bool>())
                {
                    if (scene.is_traversing())
                    {
                        scene.defer_set_active(created, false);
                    }
                    else
                    {
                        created.set_active(false);
                    }
                }

                if (target_parent == &parent)
                {
                    apply_object_keys(created, entry);
                    roots.push_back(&created);
                }
            }
        }
        void warn_of_placeholders(const load_state& state)
        {
            if (state.kept > 0)
            {
                LOG_WRN("scene load: %zu component entr%s could not be restored and %s kept as placeholders",
                        state.kept,
                        state.kept == 1 ? "y" : "ies",
                        state.kept == 1 ? "is" : "are");
            }
        }

        // Applies one override of a prefab instance to the prefab's node
        // entries @p nodes (see the header for the form); a malformed one, or
        // one whose node, component or property the prefab no longer has, is
        // warned about and skipped, so the prefab's value stands.
        void apply_override(json& nodes, const json& item, const std::string& label)
        {
            const auto node_it = item.is_object() ? item.find("node") : item.end();
            const auto property_it = item.is_object() ? item.find("property") : item.end();
            const auto value_it = item.is_object() ? item.find("value") : item.end();
            if (node_it == item.end() || !node_it->is_array() || node_it->empty() || property_it == item.end() ||
                !property_it->is_string() || value_it == item.end())
            {
                LOG_WRN("scene load: prefab %s: an override is not {\"node\", \"property\", \"value\"}; skipped",
                        label.c_str());
                return;
            }
            if (node_it->size() != 1 || !(*node_it)[0].is_number_integer())
            {
                LOG_WRN(
                    "scene load: prefab %s: an override names a node inside a nested prefab, which is not supported; "
                    "skipped",
                    label.c_str());
                return;
            }
            const int64_t id = (*node_it)[0].get<int64_t>();
            const std::string property = property_it->get<std::string>();
            json* target = find_entry(nodes, id);
            if (target == nullptr)
            {
                LOG_WRN("scene load: prefab %s has no node %lld for the override of '%s'; skipped",
                        label.c_str(),
                        static_cast<long long>(id),
                        property.c_str());
                return;
            }
            if (property == "name" || property == "active")
            {
                (*target)[property] = *value_it;
                return;
            }
            const std::size_t dot = property.find('.');
            const std::string head = property.substr(0, dot);
            const std::string rest = dot == std::string::npos ? std::string{} : property.substr(dot + 1);
            if (head == "transform" && (rest == "position" || rest == "rotation" || rest == "scale"))
            {
                (*target)["transform"][rest] = *value_it;
                return;
            }
            const auto components = target->find("components");
            if (!rest.empty() && components != target->end() && components->is_array())
            {
                for (json& component : *components)
                {
                    if (component.is_object() && component.value("type", std::string{}) == head &&
                        !component.contains("placeholder"))
                    {
                        component["fields"][rest] = *value_it;
                        return;
                    }
                }
            }
            LOG_WRN("scene load: prefab %s: node %lld has no property '%s' to override; skipped",
                    label.c_str(),
                    static_cast<long long>(id),
                    property.c_str());
        }

        node* instantiate_prefab_entry(
            load_state& state, runtime::scene& scene, const json& entry, node& parent, bool in_prefab)
        {
            const std::string where = "node " + describe_id(entry.value("id", json(nullptr)));
            if (in_prefab)
            {
                LOG_WRN("scene load: %s is a prefab inside a prefab; nested prefabs are not supported yet, so it is "
                        "skipped",
                        where.c_str());
                return nullptr;
            }
            std::string problem;
            const std::optional<std::string> reference =
                decode_asset_reference(entry["prefab"], database_of(state.services), problem);
            if (!reference.has_value())
            {
                LOG_WRN("scene load: %s: its \"prefab\" %s; skipped", where.c_str(), problem.c_str());
                return nullptr;
            }
            std::string error;
            const std::optional<scene_document> prefab = scene_document::read(core::os::utf8_path(*reference), &error);
            if (!prefab.has_value())
            {
                LOG_WRN("scene load: %s: the prefab %s could not be read (%s); skipped",
                        where.c_str(),
                        reference->c_str(),
                        error.c_str());
                return nullptr;
            }

            // The prefab's root, its first top-level node, and the nodes
            // under it; anything else at its top level is not part of it.
            json patched = scene_io::contents_of(*prefab)["nodes"];
            json kept = json::array();
            std::unordered_map<int64_t, bool> inside;
            int64_t root_id = 0;
            for (const json& node_entry : patched)
            {
                const auto id = node_entry.is_object() ? node_entry.find("id") : node_entry.end();
                if (id == node_entry.end() || !id->is_number_integer())
                {
                    continue;
                }
                const auto parent_id = node_entry.find("parent");
                const bool top = parent_id == node_entry.end() || parent_id->is_null();
                const bool under = !top && parent_id->is_number_integer() && inside.contains(parent_id->get<int64_t>());
                if ((top && kept.empty()) || under)
                {
                    if (top)
                    {
                        root_id = id->get<int64_t>();
                    }
                    inside.emplace(id->get<int64_t>(), true);
                    kept.push_back(node_entry);
                }
                else if (top)
                {
                    LOG_WRN("scene load: prefab %s has more than one top-level node; only the first is the prefab",
                            reference->c_str());
                }
            }
            if (kept.empty())
            {
                LOG_WRN("scene load: %s: the prefab %s has no node; skipped", where.c_str(), reference->c_str());
                return nullptr;
            }

            // The instance's own name, flag and pose replace the root's; then
            // the overrides, over the prefab as it is now.
            json& root = kept[0];
            for (const char* key : {"name", "active", "transform"})
            {
                if (const auto own = entry.find(key); own != entry.end())
                {
                    root[key] = *own;
                }
            }
            if (const auto overrides = entry.find("overrides"); overrides != entry.end())
            {
                if (overrides->is_array())
                {
                    for (const json& item : *overrides)
                    {
                        apply_override(kept, item, *reference);
                    }
                }
                else
                {
                    LOG_WRN("scene load: %s: \"overrides\" is not an array; ignored", where.c_str());
                }
            }

            std::vector<node*> created_roots;
            std::unordered_map<int64_t, node*> created;
            instantiate_entries(state, scene, kept, parent, created_roots, created, true);
            const auto made_root = created.find(root_id);
            if (made_root == created.end())
            {
                return nullptr;
            }
            for (const auto& [id, made] : created)
            {
                made->add_component(prefab_node_component{id});
            }
            made_root->second->add_component(prefab_instance_component{*reference, *prefab});
            return made_root->second;
        }
    } // namespace

    std::string save_object_fields(const type_info& type, const void* object, const engine_services* services)
    {
        const type_registry& registry = default_type_registry();
        const assets::asset_database* database = database_of(services);
        json fields = json::object();
        auto save_one = [&](const field_info& field)
        {
            if (field.has_value() && field.applies_to(object))
            {
                fields[field.name] = encode_value(registry, field.get(object), &field, database);
            }
        };
        for (const field_info& field : type.fields)
        {
            save_one(field);
        }
        for (const field_info& field : type.extra_fields(object))
        {
            save_one(field);
        }
        return fields.dump(-1, ' ', false, json::error_handler_t::replace);
    }

    bool load_object_fields(const type_info& type,
                            void* object,
                            std::string_view fields,
                            const engine_services* services,
                            std::string_view where)
    {
        const json parsed = json::parse(fields, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object())
        {
            LOG_WRN("%.*s: the fields are no JSON object; not applied", static_cast<int>(where.size()), where.data());
            return false;
        }
        load_state state{default_type_registry(), services};
        return apply_fields(state, std::string{where}, type, object, parsed);
    }

    scene_document::scene_document()
    {
        json document = json::object();
        document["format"] = k_format;
        document["version"] = k_version;
        document["nodes"] = json::array();
        auto data = std::make_shared<contents>();
        data->document = std::move(document);
        data->source_version = k_version;
        m_data = std::move(data);
    }

    scene_document::scene_document(std::shared_ptr<const contents> data) : m_data{std::move(data)} {}

    std::optional<scene_document> scene_document::parse(std::string_view text, std::string* error)
    {
        auto fail = [&](std::string reason) -> std::optional<scene_document>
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
            return fail("not valid JSON");
        }
        if (!document.is_object())
        {
            return fail("not a JSON object");
        }
        const auto format = document.find("format");
        if (format == document.end() || !format->is_string() || format->get<std::string>() != k_format)
        {
            return fail(std::string{"\"format\" is not \""} + k_format + "\"");
        }
        const auto version = document.find("version");
        if (version == document.end() || !version->is_number_integer())
        {
            return fail("\"version\" is missing or not an integer");
        }
        if (version->get<int64_t>() > k_version || version->get<int64_t>() < 1)
        {
            return fail("version " + std::to_string(version->get<int64_t>()) + " is not one this build reads (1 to " +
                        std::to_string(k_version) + ")");
        }
        if (const auto layout = document.find("layout"); layout != document.end())
        {
            if (!layout->is_string() || layout->get<std::string>() != "split")
            {
                return fail("\"layout\" is not \"split\"");
            }
            return fail("a scene file of the split form, whose nodes are in its object files; read it from its file");
        }
        const auto nodes = document.find("nodes");
        if (nodes == document.end() || !nodes->is_array())
        {
            return fail("\"nodes\" is missing or not an array");
        }
        const int64_t source_version = version->get<int64_t>();
        if (source_version < k_version)
        {
            migrate(document);
        }
        return scene_io::make(std::move(document), source_version);
    }

    std::optional<scene_document> scene_document::read(const std::filesystem::path& path, std::string* error)
    {
        std::string text;
        std::string reason;
        if (!core::default_vfs().read_text_file(path, text, &reason))
        {
            if (error != nullptr)
            {
                *error = reason;
            }
            return std::nullopt;
        }
        if (!assets::is_split_scene(text))
        {
            return parse(text, error);
        }
        return read_split_scene(path, text, nullptr, nullptr, error);
    }

    std::optional<scene_document> scene_document::read_objects(const std::filesystem::path& path,
                                                               const std::set<core::guid>& objects,
                                                               std::set<core::guid>* held_back,
                                                               std::string* error)
    {
        std::string text;
        std::string reason;
        if (!core::default_vfs().read_text_file(path, text, &reason))
        {
            if (error != nullptr)
            {
                *error = reason;
            }
            return std::nullopt;
        }
        if (!assets::is_split_scene(text))
        {
            if (error != nullptr)
            {
                *error = "it is a scene file of the whole form, whose objects cannot be loaded one by one";
            }
            return std::nullopt;
        }
        return read_split_scene(path, text, &objects, held_back, error);
    }

    std::optional<scene_document> scene_document::read_split_scene(const std::filesystem::path& path,
                                                                   const std::string& text,
                                                                   const std::set<core::guid>* chosen,
                                                                   std::set<core::guid>* held_back,
                                                                   std::string* error)
    {
        std::string reason;
        const std::filesystem::path directory = assets::scene_objects_directory(path);
        std::vector<assets::scene_object_source> objects;
        for (std::string& name : core::default_vfs().list_directory(directory))
        {
            if (!name.ends_with(assets::scene_object_extension))
            {
                continue;
            }
            if (chosen != nullptr)
            {
                // An object is the GUID its file gives it, whatever the file is named, as the join takes it.
                const std::optional<assets::scene_object_header> header =
                    assets::read_scene_object_header(directory / core::os::utf8_path(name));
                if (held_back != nullptr && header.has_value())
                {
                    held_back->insert(header->id);
                }
                else if (held_back != nullptr)
                {
                    LOG_WRN("scene load: %s: %s gives its object no GUID; left out",
                            core::os::path_to_utf8(path).c_str(),
                            name.c_str());
                }
                if (!header.has_value() || !chosen->contains(header->id))
                {
                    continue;
                }
            }
            assets::scene_object_source object{std::move(name), {}};
            if (!core::default_vfs().read_text_file(directory / core::os::utf8_path(object.name), object.text, &reason))
            {
                if (error != nullptr)
                {
                    *error = "could not read " + object.name + ": " + reason;
                }
                return std::nullopt;
            }
            objects.push_back(std::move(object));
        }
        std::vector<std::string> problems;
        std::map<std::string, core::guid> files;
        const std::optional<std::string> joined =
            assets::join_scene_objects(text, objects, true, problems, error, &files);
        for (const std::string& problem : problems)
        {
            LOG_WRN("scene load: %s: %s", core::os::path_to_utf8(path).c_str(), problem.c_str());
        }
        if (!joined.has_value())
        {
            return std::nullopt;
        }
        std::optional<scene_document> document = parse(*joined, error);
        if (!document.has_value())
        {
            return std::nullopt;
        }
        if (held_back != nullptr)
        {
            for (const core::guid& id : object_ids_of(scene_io::contents_of(*document)))
            {
                held_back->erase(id);
            }
        }
        // Every object file is written in the current version.
        return scene_io::make(scene_io::contents_of(*document), document->source_version(), true, std::move(files));
    }

    bool scene_document::is_split() const noexcept
    {
        return m_data->split;
    }

    std::string scene_document::to_string() const
    {
        std::string out;
        print(m_data->document, out, 0);
        out += '\n';
        return out;
    }

    bool scene_document::write(const std::filesystem::path& path, std::string* error) const
    {
        return core::default_vfs().write_text_file(path, to_string(), error);
    }

    int64_t scene_document::source_version() const noexcept
    {
        return m_data->source_version;
    }

    std::size_t scene_document::node_count() const noexcept
    {
        const auto nodes = m_data->document.find("nodes");
        return nodes != m_data->document.end() && nodes->is_array() ? nodes->size() : 0;
    }

    prefab_document save_subtree(node& root)
    {
        save_state state{.registry = default_type_registry(), .database = database_of(services_of(root))};
        save_node(state, root, json(nullptr));
        return finish(state);
    }

    scene_document save_scene(runtime::scene& scene)
    {
        return save_scene_nodes(scene, false);
    }

    bool save_scene(runtime::scene& scene, const std::filesystem::path& path)
    {
        return save_scene(scene, path, scene.source_split() ? scene_layout::split : scene_layout::whole);
    }

    namespace
    {
        // An object file a save leaves as it is.
        struct object_file
        {
            std::string name;
            // The object it holds, by the GUID it gives. A file that gives none, as when it cannot be read or a merge
            // left its conflict markers in it, holds the one the scene knows it by, or else the one it is named after;
            // nil when neither tells.
            core::guid object;
            double order{std::numeric_limits<double>::quiet_NaN()};
            // Whether the file gave the GUID itself.
            bool readable{false};
        };

        // The objects directory a save writes into.
        struct save_target
        {
            std::filesystem::path directory;
            // Whether it is another directory than that of the scene's source.
            bool elsewhere{true};
            // The files there that are the scene's own (scene::own_files), brought up to date as the save goes.
            own_object_files own;
            // Whether what is there gives way to what is saved, so every other object file is deleted, and not only the
            // scene's own.
            bool replaced{true};
            // The objects the scene holds back, whose files stay.
            std::set<core::guid> held_back;
            // Those of its own files, by file key, whose held-back object has a newer one of another name, copied from
            // the scene's source. They go once the scene is saved.
            std::set<std::string> outdated;
            // The files the save leaves as they are, those of the objects held back among them.
            std::vector<object_file> kept;
            // The objects whose nodes are in the scene but not in what is saved, whose files stay too.
            std::set<core::guid> left_out;
            // The number of this save among the scene's.
            std::uint64_t save{1};
        };

        // The object file @p name as a key: one for both spellings where the filesystem takes them for one file.
        std::string file_key(std::string name)
        {
            return core::os::case_insensitive_paths() ? core::os::fold_path_case(std::move(name)) : name;
        }

        // Whether the scene files @p a and @p b keep their objects in one directory, however the paths spell it.
        bool share_objects_directory(const std::filesystem::path& a, const std::filesystem::path& b)
        {
            const auto directory_of = [](const std::filesystem::path& scene)
            { return assets::scene_objects_directory(scene).lexically_normal(); };
            if (a.empty() || b.empty() || directory_of(a) == directory_of(b))
            {
                return !a.empty() && !b.empty();
            }
            const auto canonical = [](const std::filesystem::path& scene)
            { return core::os::utf8_path(core::default_vfs().canonical_key(scene)); };
            return directory_of(canonical(a)) == directory_of(canonical(b));
        }

        // What @p scene knows of its own files in the objects directory of the scene file @p path, or null when it has
        // neither loaded from there nor saved there.
        own_object_files* own_files_of(runtime::scene& scene, const std::filesystem::path& path)
        {
            for (auto& [file, own] : scene.own_files())
            {
                if (share_objects_directory(file, path))
                {
                    return &own;
                }
            }
            return nullptr;
        }

        // What @p scene knows of its own files in the objects directory of its source, begun when it is not yet known.
        own_object_files& own_source_files_of(runtime::scene& scene)
        {
            own_object_files* known = own_files_of(scene, scene.source_path());
            return known != nullptr ? *known : scene.own_files()[scene.source_path()];
        }

        // Follows the files in @p own that were renamed on disk: one that is gone from @p directory, where a file that
        // is not in @p own gives its object, is that file from now on.
        void follow_renamed_files(const std::filesystem::path& directory, own_object_files& own)
        {
            if (own.empty())
            {
                return;
            }
            std::set<std::string> there;
            std::vector<std::string> unknown;
            for (std::string& name : core::default_vfs().list_directory(directory))
            {
                std::string key = file_key(name);
                if (!own.contains(key) && name.ends_with(assets::scene_object_extension))
                {
                    unknown.push_back(std::move(name));
                }
                there.insert(std::move(key));
            }
            std::map<core::guid, std::string> gone;
            for (const auto& [name, file] : own)
            {
                if (!there.contains(name))
                {
                    gone.emplace(file.object, name);
                }
            }
            for (const std::string& name : unknown)
            {
                if (gone.empty())
                {
                    return;
                }
                const std::optional<assets::scene_object_header> header =
                    assets::read_scene_object_header(directory / core::os::utf8_path(name));
                const auto renamed = header.has_value() ? gone.find(header->id) : gone.end();
                if (renamed != gone.end())
                {
                    own[file_key(name)] = own.at(renamed->second);
                    own.erase(renamed->second);
                    gone.erase(renamed);
                }
            }
        }

        // The object files among @p names, those of @p directory, that a save leaves as they are: the ones of the
        // objects @p held_back, which are in @p own from then on, and every one that is not in @p own, which may hold
        // an object nobody removed.
        std::vector<object_file> files_to_keep(const std::filesystem::path& directory,
                                               std::vector<std::string> names,
                                               own_object_files& own,
                                               const std::set<core::guid>& held_back)
        {
            std::vector<object_file> kept;
            for (std::string& name : names)
            {
                const auto known = own.find(file_key(name));
                const bool loaded = known != own.end() && !held_back.contains(known->second.object);
                if (!name.ends_with(assets::scene_object_extension) || (loaded && held_back.empty()))
                {
                    continue;
                }
                const std::optional<assets::scene_object_header> header =
                    assets::read_scene_object_header(directory / core::os::utf8_path(name));
                const bool holds_back = header.has_value() && held_back.contains(header->id);
                // The file of an object that is loaded is kept only when it has come to hold one that is not.
                if (loaded && !holds_back)
                {
                    continue;
                }
                object_file file;
                if (header.has_value())
                {
                    file.object = header->id;
                    file.order = header->order;
                    file.readable = true;
                }
                else
                {
                    const std::string_view stem =
                        std::string_view{name}.substr(0, name.size() - assets::scene_object_extension.size());
                    file.object =
                        known != own.end() ? known->second.object : core::guid::parse(stem).value_or(core::guid{});
                }
                if (holds_back && (known == own.end() || known->second.object != header->id))
                {
                    own[file_key(name)] = own_object_file{header->id};
                }
                file.name = std::move(name);
                kept.push_back(std::move(file));
            }
            return kept;
        }

        // Whether each of @p objects, which the scene holds back, has one of @p files, those of @p directory; false
        // names one that has none in @p error.
        bool all_have_files(const std::set<core::guid>& objects,
                            const std::vector<object_file>& files,
                            const std::filesystem::path& directory,
                            std::string* error)
        {
            std::set<core::guid> missing = objects;
            for (const object_file& file : files)
            {
                missing.erase(file.object);
            }
            if (!missing.empty())
            {
                *error = "no file in " + core::os::path_to_utf8(directory) + " holds " +
                         std::to_string(missing.size()) + " of the objects the scene holds back, " +
                         missing.begin()->to_string() + " among them";
            }
            return missing.empty();
        }

        // Whether there is a scene at @p path already: its scene file, or object files where that one's would be.
        bool scene_exists(const std::filesystem::path& path)
        {
            const std::vector<std::string> names =
                core::default_vfs().list_directory(assets::scene_objects_directory(path));
            return core::default_vfs().exists(path) ||
                   std::any_of(names.begin(),
                               names.end(),
                               [](const std::string& name) { return name.ends_with(assets::scene_object_extension); });
        }

        // Writes @p text to @p file unless it holds that already. What a write that fails leaves of a new file, the
        // start of @p text, is deleted again.
        bool write_if_changed(const std::filesystem::path& file, const std::string& text, std::string* error)
        {
            core::vfs& files = core::default_vfs();
            const bool exists = files.exists(file);
            std::string existing;
            if (exists && files.read_text_file(file, existing) && existing == text)
            {
                return true;
            }
            if (files.write_text_file(file, text, error))
            {
                return true;
            }
            std::string written;
            if (!exists && files.exists(file) && files.read_text_file(file, written) && text.starts_with(written))
            {
                files.remove_file(file);
            }
            return false;
        }

        // Copies each file @p target keeps that is about to be written over by another object, one of @p written by
        // file key, to a name nothing has, before anything is written.
        bool copy_aside(save_target& target, const std::map<std::string, core::guid>& written, std::string* error)
        {
            core::vfs& files = core::default_vfs();
            for (object_file& file : target.kept)
            {
                const auto over = written.find(file_key(file.name));
                if (over == written.end() || (file.readable && file.object == over->second))
                {
                    continue;
                }
                std::string text;
                if (!files.read_text_file(target.directory / core::os::utf8_path(file.name), text, error))
                {
                    return false;
                }
                std::string name = object_file_name(file.object);
                const auto taken = [&]
                {
                    const std::filesystem::path path = target.directory / core::os::utf8_path(name);
                    std::string there;
                    return written.contains(name) ||
                           (files.exists(path) && (!files.read_text_file(path, there) || there != text));
                };
                for (int number = 2; taken(); ++number)
                {
                    name = file.object.to_string() + "_" + std::to_string(number) +
                           std::string{assets::scene_object_extension};
                }
                if (!write_if_changed(target.directory / core::os::utf8_path(name), text, error))
                {
                    return false;
                }
                if (target.held_back.contains(file.object))
                {
                    const auto known = target.own.find(file_key(file.name));
                    target.own[name] = known != target.own.end() ? known->second : own_object_file{file.object};
                }
                file.name = std::move(name);
            }
            return true;
        }

        // Deletes the object files in @p target that are none of @p written, by file key, nor kept: the removed
        // objects' files.
        void remove_object_files(save_target& target, const std::map<std::string, core::guid>& written)
        {
            core::vfs& files = core::default_vfs();
            const auto remove = [&](const std::string& name)
            {
                std::string reason;
                const bool removed = files.remove_file(target.directory / core::os::utf8_path(name), &reason);
                if (!removed)
                {
                    LOG_WRN("scene save: could not delete the object file %s of a removed object: %s",
                            name.c_str(),
                            reason.c_str());
                }
                return removed;
            };
            if (target.replaced)
            {
                for (const std::string& name : files.list_directory(target.directory))
                {
                    if (name.ends_with(assets::scene_object_extension) && !written.contains(file_key(name)))
                    {
                        remove(name);
                    }
                }
                return;
            }
            for (const object_file& file : target.kept)
            {
                if (!target.held_back.contains(file.object) && !written.contains(file_key(file.name)))
                {
                    LOG_WRN("scene save: %s stays, as the scene neither loaded nor saved it", file.name.c_str());
                }
            }
            std::erase_if(target.own,
                          [&](const auto& entry)
                          {
                              const auto& [name, file] = entry;
                              const bool stays =
                                  target.held_back.contains(file.object) || target.left_out.contains(file.object);
                              if (written.contains(name) || (stays && !target.outdated.contains(name)))
                              {
                                  return false;
                              }
                              const std::filesystem::path path = target.directory / core::os::utf8_path(name);
                              if (!files.exists(path))
                              {
                                  return true;
                              }
                              const std::optional<assets::scene_object_header> header =
                                  assets::read_scene_object_header(path);
                              if (header.has_value() && header->id == file.object)
                              {
                                  return remove(name);
                              }
                              // Another program wrote it since, so it may hold more than what was removed.
                              LOG_WRN("scene save: %s stays, as it does not give the removed object %s any more",
                                      name.c_str(),
                                      file.object.to_string().c_str());
                              return header.has_value();
                          });
        }

        // The objects @p target's scene holds back, which the GUIDs and orders a save gives others go beside.
        std::vector<object_key> held_back_keys(const save_target& target)
        {
            std::vector<object_key> keys;
            for (const object_file& file : target.kept)
            {
                if (target.held_back.contains(file.object))
                {
                    keys.push_back(object_key{file.object, file.order});
                }
            }
            return keys;
        }

        // Writes @p document as the scene file @p path in the form @p layout, its object files into @p target.
        bool write_scene_files(const scene_document& document,
                               const std::filesystem::path& path,
                               scene_layout layout,
                               save_target& target,
                               std::string* error)
        {
            std::map<std::string, core::guid> written;
            std::string text;
            if (layout == scene_layout::whole)
            {
                text = document.to_string();
            }
            else
            {
                const std::vector<std::pair<core::guid, std::string>> objects =
                    split_objects(scene_io::contents_of(document), held_back_keys(target));
                for (const auto& [id, object] : objects)
                {
                    written.emplace(object_file_name(id), id);
                }
                if (!copy_aside(target, written, error))
                {
                    return false;
                }
                for (const auto& [id, object] : objects)
                {
                    const std::string name = object_file_name(id);
                    if (!write_if_changed(target.directory / core::os::utf8_path(name), object, error))
                    {
                        return false;
                    }
                    target.own[name] = own_object_file{id, target.save};
                }
                json header = json::object();
                header["format"] = k_format;
                header["version"] = k_version;
                header["layout"] = "split";
                print(header, text, 0);
                text += '\n';
            }
            if (!write_if_changed(path, text, error))
            {
                return false;
            }
            remove_object_files(target, written);
            return true;
        }

        // Before @p scene, which holds objects back, is saved to another objects directory than its source's, copies
        // the files a save there leaves as they are into @p target. An object the scene saved to @p target since it
        // last saved it to its source is newer there, and stays. False, with @p error, when a held-back object has no
        // file or one cannot be copied; what was copied is then deleted again.
        bool copy_kept_files(runtime::scene& scene, save_target& target, std::string* error)
        {
            if (scene.source_path().empty())
            {
                *error = "the scene has no source file to read the objects it holds back from";
                return false;
            }
            const std::filesystem::path from = assets::scene_objects_directory(scene.source_path());
            own_object_files& own = own_source_files_of(scene);
            follow_renamed_files(from, own);
            std::map<core::guid, std::uint64_t> saves;
            for (const auto& [name, file] : own)
            {
                saves[file.object] = std::max(saves[file.object], file.save);
            }
            std::set<core::guid> copied = target.held_back;
            for (const auto& [name, file] : target.own)
            {
                if (file.save > saves[file.object] && core::default_vfs().exists(target.directory / name))
                {
                    copied.erase(file.object);
                }
            }
            core::vfs& files = core::default_vfs();
            const std::vector<object_file> kept =
                files_to_keep(from, files.list_directory(from), own, target.held_back);
            if (!all_have_files(copied, kept, from, error))
            {
                *error += "; load the scene again";
                return false;
            }
            std::vector<std::filesystem::path> made;
            own_object_files there;
            std::set<core::guid> readable;
            for (const object_file& file : kept)
            {
                if (target.held_back.contains(file.object))
                {
                    if (!copied.contains(file.object))
                    {
                        continue;
                    }
                    there[file_key(file.name)] = own_object_file{file.object, saves[file.object]};
                    if (file.readable)
                    {
                        readable.insert(file.object);
                    }
                }
                const std::filesystem::path name = core::os::utf8_path(file.name);
                const bool exists = files.exists(target.directory / name);
                std::string text;
                if (!files.read_text_file(from / name, text, error) ||
                    !write_if_changed(target.directory / name, text, error))
                {
                    for (const std::filesystem::path& copy : made)
                    {
                        files.remove_file(copy);
                    }
                    return false;
                }
                if (!exists)
                {
                    made.push_back(target.directory / name);
                }
            }
            for (const auto& [name, file] : target.own)
            {
                if (readable.contains(file.object) && !there.contains(name))
                {
                    target.outdated.insert(name);
                }
            }
            for (auto& [name, file] : there)
            {
                target.own[name] = file;
            }
            return true;
        }

        // Saves @p scene to the scene file @p path in the form @p layout, its object files into @p target, and gives
        // the document saved, or nothing with @p error set. An object the scene holds back that has no file in its
        // source any more was deleted by another program, which a save to the source warns of and one to another path
        // fails for. No file at all is a directory that cannot be listed, and nothing is written.
        std::optional<scene_document> save_scene_files(runtime::scene& scene,
                                                       const std::filesystem::path& path,
                                                       scene_layout layout,
                                                       save_target& target,
                                                       std::string* error)
        {
            if (!target.held_back.empty())
            {
                std::string text;
                if (target.elsewhere)
                {
                    if (!copy_kept_files(scene, target, error))
                    {
                        return std::nullopt;
                    }
                }
                else if (core::default_vfs().exists(path) && core::default_vfs().read_text_file(path, text) &&
                         !assets::is_split_scene(text))
                {
                    *error = "another program wrote it in the whole form since the scene was loaded in part; load the "
                             "scene again";
                    return std::nullopt;
                }
            }
            if (!target.replaced)
            {
                std::vector<std::string> names = core::default_vfs().list_directory(target.directory);
                const bool lists_nothing = names.empty();
                target.kept = files_to_keep(target.directory, std::move(names), target.own, target.held_back);
                std::erase_if(target.kept,
                              [&target](const object_file& file)
                              { return target.outdated.contains(file_key(file.name)); });
                if (!all_have_files(target.held_back, target.kept, target.directory, error))
                {
                    if (target.elsewhere || lists_nothing)
                    {
                        *error += "; load the scene again";
                        return std::nullopt;
                    }
                    LOG_WRN("scene save: %s; another program deleted them", error->c_str());
                    error->clear();
                }
            }
            scene_document document =
                save_scene_nodes(scene, layout == scene_layout::split, held_back_keys(target), &target.left_out);
            if (!write_scene_files(document, path, layout, target, error))
            {
                return std::nullopt;
            }
            return document;
        }
    } // namespace

    bool save_scene(runtime::scene& scene, const std::filesystem::path& path, scene_layout layout)
    {
        const std::string label = core::os::path_to_utf8(path);
        if (layout == scene_layout::whole && !scene.held_back_objects().empty())
        {
            LOG_ERR("scene save: %s is loaded in part (%zu of its objects held back), so it cannot be written whole",
                    label.c_str(),
                    scene.held_back_objects().size());
            return false;
        }
        save_target target;
        target.directory = assets::scene_objects_directory(path);
        target.elsewhere = !share_objects_directory(path, scene.source_path());
        target.held_back = scene.held_back_objects();
        own_object_files* known = own_files_of(scene, path);
        target.own = known != nullptr ? *known : own_object_files{};
        follow_renamed_files(target.directory, target.own);
        // Saved for the first time over another scene, a scene replaces it. In its own directory, and wherever it
        // leaves objects out, it deletes only what it knows.
        target.replaced = known == nullptr && target.held_back.empty() && (target.elsewhere || !scene.source_split());
        if (known == nullptr && !target.held_back.empty() && target.elsewhere && scene_exists(path))
        {
            LOG_ERR("scene save: another scene is at %s already, and one loaded in part (%zu of its objects held back) "
                    "does not replace it; load the rest first, or save it under a new name",
                    label.c_str(),
                    target.held_back.size());
            return false;
        }
        for (const auto& [file, own] : scene.own_files())
        {
            for (const auto& [name, object] : own)
            {
                target.save = std::max(target.save, object.save + 1);
            }
        }
        std::string error;
        const std::optional<scene_document> document = save_scene_files(scene, path, layout, target, &error);
        // A save that failed keeps what it wrote before it did, so it can be tried again, but has not replaced the
        // scene that was there.
        if (known != nullptr)
        {
            *known = std::move(target.own);
        }
        else if (layout == scene_layout::split && (document.has_value() || (!target.replaced && scene_exists(path))))
        {
            scene.own_files()[path] = std::move(target.own);
        }
        if (!document.has_value())
        {
            LOG_ERR("scene save: could not write %s: %s", label.c_str(), error.c_str());
            return false;
        }
        scene.set_source_split(layout == scene_layout::split);
        LOG_INF("Saved scene %s (%zu nodes%s)",
                label.c_str(),
                document->node_count(),
                layout == scene_layout::split ? ", one file per object" : "");
        return true;
    }

    bool write_scene_file(const scene_document& document,
                          const std::filesystem::path& path,
                          scene_layout layout,
                          std::string* error)
    {
        save_target target;
        target.directory = assets::scene_objects_directory(path);
        return write_scene_files(document, path, layout, target, error);
    }

    namespace
    {
        // Builds the nodes of @p document as instantiate does; @p whole_objects is load_state's.
        std::vector<node*> build_nodes(const scene_document& document, node& parent, bool whole_objects)
        {
            PROFILE_SCOPE("scene: instantiate");
            std::vector<node*> roots;
            runtime::scene* scene = parent.scene();
            if (scene == nullptr)
            {
                LOG_ERR("scene load: the parent node belongs to no scene; nothing instantiated");
                return roots;
            }
            load_session session;
            load_state state{
                .registry = default_type_registry(), .services = scene->services(), .whole_objects = whole_objects};
            std::unordered_map<int64_t, node*> by_id;

            const json& contents = scene_io::contents_of(document);
            const auto nodes = contents.find("nodes");
            if (nodes == contents.end() || !nodes->is_array())
            {
                return roots;
            }

            instantiate_entries(state, *scene, *nodes, parent, roots, by_id, false);
            warn_of_placeholders(state);
            return roots;
        }

        // Counts the files @p document was joined from, those of @p scene's source, among the scene's own where it
        // holds their object, one of @p built.
        void own_loaded_files(runtime::scene& scene, const scene_document& document, const std::set<core::guid>& built)
        {
            own_object_files& own = own_source_files_of(scene);
            for (const auto& [name, object] : scene_io::files_of(document))
            {
                if (built.contains(object))
                {
                    own_object_file& file = own[file_key(name)];
                    if (file.object != object)
                    {
                        file = own_object_file{object};
                    }
                }
            }
        }
    } // namespace

    std::vector<node*> instantiate(const scene_document& document, node& parent)
    {
        return build_nodes(document, parent, false);
    }

    std::filesystem::path default_scene_path(const runtime::scene& scene, std::string_view name)
    {
        if (!scene.source_path().empty())
        {
            return scene.source_path();
        }
        const std::string file = std::string{name.empty() ? std::string_view{"scene"} : name} + ".scene.json";
        return std::filesystem::path{"scenes"} / core::os::utf8_path(file);
    }

    core::string_id scene_name_of_file(const std::filesystem::path& path)
    {
        const std::string file = core::os::path_to_utf8(path.filename());
        const std::size_t dot = file.find('.');
        return core::string_id{dot == std::string::npos || dot == 0 ? file : file.substr(0, dot)};
    }

    runtime::scene* load_scene(scene_manager& scenes, const std::filesystem::path& path, bool additive)
    {
        const std::string label = core::os::path_to_utf8(path);
        std::string error;
        const std::optional<scene_document> document = scene_document::read(path, &error);
        if (!document.has_value())
        {
            LOG_ERR("scene load: could not load %s: %s", label.c_str(), error.c_str());
            return nullptr;
        }
        return load_scene(scenes, *document, path, additive);
    }

    runtime::scene*
    load_scene(scene_manager& scenes, const scene_document& document, const std::filesystem::path& path, bool additive)
    {
        const std::string label = core::os::path_to_utf8(path);
        if (document.source_version() != k_version)
        {
            LOG_INF("scene load: %s is format version %lld, migrated to %lld; saving it writes the new version",
                    label.c_str(),
                    static_cast<long long>(document.source_version()),
                    static_cast<long long>(k_version));
        }

        const core::string_id name = scene_name_of_file(path);
        if (runtime::scene* existing = scenes.find(name))
        {
            if (existing == &scenes.persistent_scene() || existing->is_traversing())
            {
                LOG_ERR("scene load: cannot replace scene '%s' %s",
                        name.c_str(),
                        existing->is_traversing() ? "while it is updating" : "(it is the persistent scene)");
                return nullptr;
            }
            scenes.unload(*existing);
            if (scenes.find(name) != nullptr)
            {
                LOG_ERR("scene load: scene '%s' could not be unloaded to be replaced (the scenes are updating)",
                        name.c_str());
                return nullptr;
            }
        }

        runtime::scene& scene = scenes.load(name, additive ? load_mode::additive : load_mode::single);
        scene.set_source_path(path);
        scene.set_source_split(document.is_split());
        std::set<core::guid> built;
        for (const node* top : build_nodes(document, scene.root, document.is_split()))
        {
            built.insert(top->object_id());
        }
        if (document.is_split())
        {
            own_loaded_files(scene, document, built);
        }
        // What the level gave the nodes marked for save games, which a save
        // is a difference against.
        mark_save_baseline(scene);
        LOG_INF("Loaded %zu nodes into scene '%s' from %s", document.node_count(), name.c_str(), label.c_str());
        return &scene;
    }

    node* instantiate_prefab(std::string_view reference, node& parent)
    {
        json link = json(std::string{reference});
        if (const std::optional<core::guid> id = core::guid::parse(reference))
        {
            link = json::object();
            link["guid"] = id->to_string();
        }
        json entry = json::object();
        entry["id"] = 1;
        entry["parent"] = nullptr;
        entry["prefab"] = std::move(link);
        json document = json::object();
        document["format"] = k_format;
        document["version"] = k_version;
        document["nodes"] = json::array({std::move(entry)});
        const std::vector<node*> roots = instantiate(scene_io::make(std::move(document), k_version), parent);
        return roots.empty() ? nullptr : roots.front();
    }

    runtime::scene* load_scene(scene_manager& scenes, const core::guid& id, bool additive)
    {
        const assets::asset_database* database = database_of(scenes.services());
        if (database == nullptr)
        {
            LOG_ERR("scene load: no asset database to look up scene %s in", id.to_string().c_str());
            return nullptr;
        }
        const std::optional<std::string> path = database->path_of(id);
        if (!path.has_value())
        {
            LOG_ERR("scene load: the asset database has no asset %s", id.to_string().c_str());
            return nullptr;
        }
        return load_scene(scenes, core::os::utf8_path(*path), additive);
    }

    runtime::scene* load_scene_reference(scene_manager& scenes, std::string_view reference, bool additive)
    {
        if (const std::optional<core::guid> id = core::guid::parse(reference))
        {
            return load_scene(scenes, *id, additive);
        }
        return load_scene(scenes, core::os::utf8_path(reference), additive);
    }

    namespace
    {
        // Where the object @p key goes among the first @p count of @p siblings: as a join places it, after the last
        // one with an order that a join puts before it, so the orders still ascend and a save rewrites no file for it.
        // Those without an order that follow that one, new ones or an object's second top-level node, stay behind it.
        std::size_t object_place(const std::vector<node*>& siblings, std::size_t count, const object_key& key)
        {
            std::size_t place = 0;
            for (std::size_t i = 0; i < count; ++i)
            {
                const object_key other{siblings[i]->object_id(), siblings[i]->object_order()};
                if (std::isfinite(other.order) ? joined_before(other, key) : place == i)
                {
                    place = i + 1;
                }
            }
            return place;
        }

        // Builds the objects of @p document, joined from @p target's object files, in @p target, taking those it built
        // off the objects the scene holds back. An object whose own node cannot be built, an instance of a prefab
        // that cannot be read, stays held back with nothing of it in the scene, so a save keeps its file. Returns how
        // many it built.
        std::size_t load_objects(runtime::scene& target, const scene_document& document)
        {
            const load_session session;
            load_state state{.registry = default_type_registry(), .services = target.services(), .whole_objects = true};
            std::set<core::guid> built;
            const json& nodes = scene_io::contents_of(document)["nodes"];
            for (auto entry = nodes.begin(); entry != nodes.end();)
            {
                // An object's entries are its own node's and those up to the next object's.
                json object = json::array();
                do
                {
                    object.push_back(*entry);
                    ++entry;
                } while (entry != nodes.end() && !is_object_entry(*entry));
                std::vector<node*> tops;
                std::unordered_map<int64_t, node*> by_id;
                instantiate_entries(state, target, object, target.root, tops, by_id, false);
                if (tops.empty())
                {
                    continue;
                }
                const object_key key{tops.front()->object_id(), tops.front()->object_order()};
                built.insert(key.id);
                // Its file may hold more than one top-level node, which a whole load leaves behind the object's own.
                const std::vector<node*>& siblings = target.root.children();
                const std::size_t place = object_place(siblings, siblings.size() - tops.size(), key);
                for (std::size_t i = 0; i < tops.size(); ++i)
                {
                    target.root.insert(*tops[i], place + i);
                }
            }
            warn_of_placeholders(state);
            std::set<core::guid> held_back = target.held_back_objects();
            std::erase_if(held_back, [&built](const core::guid& id) { return built.contains(id); });
            target.set_held_back_objects(std::move(held_back));
            own_loaded_files(target, document, built);
            return built.size();
        }

        // The objects of @p document, joined from object files, that a load can build with all they hold: an instance
        // of a prefab needs the prefab's file.
        std::set<core::guid> buildable_objects(const scene_document& document, const assets::asset_database* database)
        {
            std::set<core::guid> objects;
            std::map<std::string, bool> prefabs;
            core::guid current;
            for (const json& entry : scene_io::contents_of(document)["nodes"])
            {
                if (is_object_entry(entry))
                {
                    current = core::guid::parse(entry["guid"].get<std::string>()).value_or(core::guid{});
                    objects.insert(current);
                }
                const auto prefab = entry.find("prefab");
                if (prefab == entry.end())
                {
                    continue;
                }
                std::string problem;
                const std::optional<std::string> reference = decode_asset_reference(*prefab, database, problem);
                const auto [read, first] = prefabs.try_emplace(reference.value_or(""), false);
                if (first && reference.has_value())
                {
                    read->second = scene_document::read(core::os::utf8_path(*reference)).has_value();
                }
                if (!read->second)
                {
                    objects.erase(current);
                }
            }
            return objects;
        }
    } // namespace

    runtime::scene* load_scene_objects(scene_manager& scenes,
                                       const std::filesystem::path& path,
                                       const std::set<core::guid>& objects,
                                       bool additive)
    {
        const std::string label = core::os::path_to_utf8(path);
        std::string error;
        std::set<core::guid> held_back;
        const std::optional<scene_document> document = scene_document::read_objects(path, objects, &held_back, &error);
        if (!document.has_value())
        {
            LOG_ERR("scene load: could not load %s: %s", label.c_str(), error.c_str());
            return nullptr;
        }
        // The scene first, with every object held back, then the chosen ones into it, as later ones are loaded.
        json empty = json::object();
        empty["format"] = k_format;
        empty["version"] = k_version;
        empty["nodes"] = json::array();
        runtime::scene* scene = load_scene(scenes, scene_io::make(std::move(empty), k_version, true), path, additive);
        if (scene == nullptr)
        {
            return nullptr;
        }
        held_back.merge(object_ids_of(scene_io::contents_of(*document)));
        scene->set_held_back_objects(std::move(held_back));
        const std::size_t count = load_objects(*scene, *document);
        mark_save_baseline(*scene);
        LOG_INF("Loaded %zu objects of %s, %zu held back", count, label.c_str(), scene->held_back_objects().size());
        return scene;
    }

    std::size_t load_held_back_objects(runtime::scene& target, const std::set<core::guid>& objects)
    {
        std::set<core::guid> wanted;
        for (const core::guid& id : objects)
        {
            if (target.held_back_objects().contains(id))
            {
                wanted.insert(id);
            }
        }
        if (wanted.empty())
        {
            return 0;
        }
        const std::string label = core::os::path_to_utf8(target.source_path());
        std::string error;
        const std::optional<scene_document> document =
            scene_document::read_objects(target.source_path(), wanted, nullptr, &error);
        if (!document.has_value())
        {
            LOG_ERR("scene load: could not load objects of %s: %s", label.c_str(), error.c_str());
            return 0;
        }
        const std::size_t count = load_objects(target, *document);
        if (count < wanted.size())
        {
            LOG_WRN("scene load: %zu of %zu objects of %s could not be loaded and stay held back",
                    wanted.size() - count,
                    wanted.size(),
                    label.c_str());
        }
        return count;
    }

    std::size_t hold_back_objects(runtime::scene& target, const std::set<core::guid>& objects)
    {
        const std::string label = core::os::path_to_utf8(target.source_path());
        if (!target.source_split())
        {
            LOG_ERR("scene: %s is not of the split form, so its objects cannot be held back", label.c_str());
            return 0;
        }
        // With an object go those moved below it since the last save, whose files are still there.
        std::vector<std::pair<node*, std::set<core::guid>>> chosen;
        std::set<core::guid> wanted;
        for (node* child : target.root.children())
        {
            if (child->is_destroy_pending() || child->object_id().is_nil() || !objects.contains(child->object_id()))
            {
                continue;
            }
            std::set<core::guid> below;
            std::vector<const node*> pending{child};
            while (!pending.empty())
            {
                const node* current = pending.back();
                pending.pop_back();
                if (!current->object_id().is_nil())
                {
                    below.insert(current->object_id());
                }
                pending.insert(pending.end(), current->children().begin(), current->children().end());
            }
            wanted.insert(below.begin(), below.end());
            chosen.emplace_back(child, std::move(below));
        }
        if (chosen.empty())
        {
            return 0;
        }
        // What is held back is in its object's file alone, so that is read first, as loading it again would.
        std::string error;
        std::set<core::guid> unfit;
        const std::optional<scene_document> document =
            scene_document::read_objects(target.source_path(), wanted, &unfit, &error);
        if (!document.has_value())
        {
            LOG_ERR("scene: could not read the objects of %s, so they stay loaded: %s", label.c_str(), error.c_str());
            return 0;
        }
        const std::set<core::guid> fit = buildable_objects(*document, database_of(target.services()));
        for (const core::guid& id : object_ids_of(scene_io::contents_of(*document)))
        {
            if (!fit.contains(id))
            {
                unfit.insert(id);
            }
        }
        std::set<core::guid> held_back = target.held_back_objects();
        std::size_t count = 0;
        for (const auto& [child, below] : chosen)
        {
            if (!fit.contains(child->object_id()) ||
                std::any_of(below.begin(), below.end(), [&unfit](const core::guid& id) { return unfit.contains(id); }))
            {
                LOG_WRN("scene: the object %s of %s has no file it can be loaded from again, so it stays loaded",
                        child->object_id().to_string().c_str(),
                        label.c_str());
                continue;
            }
            std::copy_if(below.begin(),
                         below.end(),
                         std::inserter(held_back, held_back.end()),
                         [&fit](const core::guid& id) { return fit.contains(id); });
            target.destroy_node(*child);
            ++count;
        }
        target.set_held_back_objects(std::move(held_back));
        return count;
    }

    void keep_alive_while_loading(std::shared_ptr<const void> resource)
    {
        if (load_session* session = load_session::current())
        {
            session->held.push_back(std::move(resource));
        }
    }
} // namespace runtime
