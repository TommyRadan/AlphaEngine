// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/reflection.hpp>

#include <algorithm>

#include <alpha/config.hpp>
#include <core/log.hpp>
#include <runtime/components/component_types.hpp>

#if ALPHA_WITH_SCRIPTING
#include <runtime/scripting/lua_behavior.hpp>
#endif

const char* runtime::field_kind_name(field_kind kind) noexcept
{
    switch (kind)
    {
    case field_kind::boolean:
        return "boolean";
    case field_kind::integer:
        return "integer";
    case field_kind::number:
        return "number";
    case field_kind::vec2:
        return "vec2";
    case field_kind::vec3:
        return "vec3";
    case field_kind::vec4:
        return "vec4";
    case field_kind::quat:
        return "quat";
    case field_kind::color:
        return "color";
    case field_kind::string:
        return "string";
    case field_kind::string_id:
        return "string_id";
    case field_kind::enumeration:
        return "enumeration";
    case field_kind::asset_ref:
        return "asset_ref";
    case field_kind::object:
        return "object";
    case field_kind::vec3_list:
        return "vec3_list";
    case field_kind::handle:
        return "handle";
    case field_kind::dvec3:
        return "dvec3";
    }
    return "unknown";
}

const runtime::field_value* runtime::find_field(const object_value& object, std::string_view name) noexcept
{
    for (const field_entry& entry : object.fields)
    {
        if (entry.name == name)
        {
            return &entry.value;
        }
    }
    return nullptr;
}

const runtime::enum_entry* runtime::field_info::find_enumerator(std::string_view enumerator_name) const noexcept
{
    for (const enum_entry& entry : enumerators)
    {
        if (entry.name == enumerator_name)
        {
            return &entry;
        }
    }
    return nullptr;
}

const runtime::enum_entry* runtime::field_info::find_enumerator(int64_t value) const noexcept
{
    for (const enum_entry& entry : enumerators)
    {
        if (entry.value == value)
        {
            return &entry;
        }
    }
    return nullptr;
}

const runtime::field_info* runtime::type_info::find_field(std::string_view field_name) const noexcept
{
    for (const field_info& field : fields)
    {
        if (field.name == field_name)
        {
            return &field;
        }
    }
    return nullptr;
}

std::vector<runtime::field_info> runtime::type_info::extra_fields(const void* object) const
{
    if (!instance_fields)
    {
        return {};
    }
    std::vector<field_info> extra = instance_fields(object);
    std::erase_if(extra, [this](const field_info& field) { return find_field(field.name) != nullptr; });
    return extra;
}

std::vector<runtime::field_info> runtime::type_info::extra_fields_of(const object_value& value) const
{
    if (!instance_fields || !create)
    {
        return {};
    }
    const std::shared_ptr<void> object = create();
    if (object == nullptr)
    {
        return {};
    }
    for (const field_info& field : fields)
    {
        const field_value* incoming = field.has_value() ? runtime::find_field(value, field.name) : nullptr;
        // A value the object refuses leaves the fields it would decide unknown, which the reader reports.
        if (incoming != nullptr && field.applies_to(object.get()) && !field.set(object.get(), *incoming, nullptr))
        {
            break;
        }
    }
    return extra_fields(object.get());
}

runtime::object_value runtime::type_info::snapshot(const void* object) const
{
    object_value value;
    value.type = name;
    auto read = [&](const field_info& field)
    {
        if (field.has_value() && field.applies_to(object))
        {
            value.fields.push_back(field_entry{field.name, field.get(object)});
        }
    };
    for (const field_info& field : fields)
    {
        read(field);
    }
    for (const field_info& field : extra_fields(object))
    {
        read(field);
    }
    return value;
}

bool runtime::type_info::apply(void* object, const object_value& value, const engine_services* services) const
{
    bool applied = true;
    auto write = [&](const field_info& field)
    {
        const field_value* incoming = field.has_value() ? runtime::find_field(value, field.name) : nullptr;
        if (incoming == nullptr || !field.applies_to(object))
        {
            return;
        }
        if (!field.set(object, *incoming, services))
        {
            applied = false;
        }
    };
    for (const field_info& field : fields)
    {
        write(field);
    }
    // Asked only now: the type's own fields may have decided what they are.
    for (const field_info& field : extra_fields(object))
    {
        write(field);
    }
    return applied;
}

bool runtime::type_info::copy(const void* from, void* to, const engine_services* services) const
{
    bool copied = true;
    for (const field_info& field : fields)
    {
        // Checked on both: a field copied before (a light's kind, a
        // camera's projection) decides what the copy carries.
        if (!field.applies_to(from) || !field.applies_to(to))
        {
            continue;
        }
        const bool taken =
            field.copy ? field.copy(from, to, services) : field.has_value() && field.set(to, field.get(from), services);
        copied = copied && taken;
    }
    // Asked only now, of the copy too: its own fields (a script path) decide
    // what it carries beyond them.
    const std::vector<field_info> source_extra = extra_fields(from);
    for (const field_info& field : extra_fields(to))
    {
        const auto source = std::find_if(source_extra.begin(),
                                         source_extra.end(),
                                         [&](const field_info& candidate) { return candidate.name == field.name; });
        if (source == source_extra.end() || !source->has_value() || !field.has_value() || !source->applies_to(from) ||
            !field.applies_to(to))
        {
            continue;
        }
        copied = field.set(to, source->get(from), services) && copied;
    }
    return copied;
}

const runtime::type_info* runtime::type_registry::find(std::string_view name) const noexcept
{
    auto it = m_by_name.find(name);
    return it != m_by_name.end() ? it->second : nullptr;
}

const runtime::type_info* runtime::type_registry::find(std::type_index type) const noexcept
{
    auto it = m_by_type.find(core::type_key_of(type));
    return it != m_by_type.end() ? it->second : nullptr;
}

bool runtime::type_registry::unregister(std::string_view name)
{
    const auto named = m_by_name.find(name);
    if (named == m_by_name.end())
    {
        return false;
    }
    const type_info* doomed = named->second;
    m_by_name.erase(named);
    if (const auto typed = m_by_type.find(core::type_key_of(doomed->type));
        typed != m_by_type.end() && typed->second == doomed)
    {
        m_by_type.erase(typed);
    }
    std::erase_if(m_types, [doomed](const std::unique_ptr<type_info>& info) { return info.get() == doomed; });
    return true;
}

std::vector<const runtime::type_info*> runtime::type_registry::types() const
{
    std::vector<const type_info*> all;
    all.reserve(m_types.size());
    for (const std::unique_ptr<type_info>& info : m_types)
    {
        all.push_back(info.get());
    }
    return all;
}

runtime::type_info& runtime::type_registry::add(std::string name, type_category category, std::type_index type)
{
    auto created = std::make_unique<type_info>();
    created->name = std::move(name);
    created->category = category;
    created->type = type;

    const bool name_empty = created->name.empty();
    const bool name_taken = !name_empty && m_by_name.contains(created->name);
    // Objects may share a C++ type (two material templates over one data
    // struct); components and behaviours are also found by type, so one of
    // those C++ types carries exactly one name.
    const bool type_taken = category != type_category::object && m_by_type.contains(core::type_key_of(type));
    if (name_empty || name_taken || type_taken)
    {
        const char* reason = name_empty   ? "the name is empty"
                             : name_taken ? "the name is already registered"
                                          : "the type is already registered under another name";
        LOG_ERR("runtime::type_registry: cannot register '%s': %s; ignored", created->name.c_str(), reason);
        m_rejected.push_back(std::move(created));
        return *m_rejected.back();
    }

    type_info& added = *created;
    m_by_name.emplace(added.name, &added);
    if (category != type_category::object)
    {
        m_by_type.emplace(core::type_key_of(type), &added);
    }
    m_types.push_back(std::move(created));
    return added;
}

namespace
{
    // The process-wide registry, with the engine's own types in it from the
    // start. They are registered by these calls and not from static
    // initialisers in their own translation units: the engine is linked as
    // a static library, and the linker leaves out a library object that
    // nothing references, static initialiser and all.
    struct default_registry
    {
        runtime::type_registry registry;

        default_registry()
        {
            runtime::register_component_types(registry);
#if ALPHA_WITH_SCRIPTING
            runtime::register_lua_behavior(registry);
#endif
        }
    };
} // namespace

runtime::type_registry& runtime::default_type_registry()
{
    static default_registry instance;
    return instance.registry;
}

bool runtime::add_type_registration(type_registration registration)
{
    if (registration != nullptr)
    {
        registration(default_type_registry());
    }
    return true;
}
