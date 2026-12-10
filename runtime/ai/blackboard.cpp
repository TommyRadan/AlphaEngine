// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/ai/blackboard.hpp>

#include <cstdio>
#include <type_traits>
#include <utility>

#include <runtime/node.hpp>

namespace runtime::ai
{
    blackboard_value to_blackboard_value(const assets::behavior_tree_value& value)
    {
        return std::visit([](const auto& held) -> blackboard_value { return held; }, value);
    }

    std::string describe(const blackboard_value& value)
    {
        return std::visit(
            [](const auto& held) -> std::string
            {
                using held_type = std::decay_t<decltype(held)>;
                char text[96]{};
                if constexpr (std::is_same_v<held_type, std::monostate>)
                {
                    return "nil";
                }
                else if constexpr (std::is_same_v<held_type, bool>)
                {
                    return held ? "true" : "false";
                }
                else if constexpr (std::is_same_v<held_type, double>)
                {
                    std::snprintf(text, sizeof(text), "%g", held);
                    return text;
                }
                else if constexpr (std::is_same_v<held_type, std::string>)
                {
                    return "\"" + held + "\"";
                }
                else if constexpr (std::is_same_v<held_type, core::math::vec3>)
                {
                    std::snprintf(text,
                                  sizeof(text),
                                  "(%g, %g, %g)",
                                  static_cast<double>(held.x),
                                  static_cast<double>(held.y),
                                  static_cast<double>(held.z));
                    return text;
                }
                else
                {
                    const node* target = held.get();
                    return target != nullptr ? "node '" + std::string{target->name().view()} + "'" : "node (gone)";
                }
            },
            value);
    }

    blackboard::blackboard(const blackboard& other) : m_values{other.m_values}, m_version{other.m_version} {}

    blackboard& blackboard::operator=(const blackboard& other)
    {
        if (this != &other)
        {
            m_values = other.m_values;
            ++m_version;
        }
        return *this;
    }

    blackboard::blackboard(blackboard&& other) noexcept
        : m_values{std::move(other.m_values)}, m_version{other.m_version}
    {
    }

    blackboard& blackboard::operator=(blackboard&& other) noexcept
    {
        if (this != &other)
        {
            m_values = std::move(other.m_values);
            ++m_version;
        }
        return *this;
    }

    std::weak_ptr<blackboard* const> blackboard::weak_self() const
    {
        if (!m_self)
        {
            m_self = std::make_shared<blackboard* const>(const_cast<blackboard*>(this));
        }
        return m_self;
    }

    const blackboard_value* blackboard::find(std::string_view key) const
    {
        const auto it = m_values.find(key);
        return it != m_values.end() ? &it->second : nullptr;
    }

    bool blackboard::has(std::string_view key) const
    {
        const blackboard_value* value = find(key);
        if (value == nullptr || std::holds_alternative<std::monostate>(*value))
        {
            return false;
        }
        const node_handle* handle = std::get_if<node_handle>(value);
        return handle == nullptr || handle->get() != nullptr;
    }

    void blackboard::set(std::string_view key, blackboard_value value)
    {
        ++m_version;
        if (std::holds_alternative<std::monostate>(value))
        {
            m_values.erase(std::string{key});
            return;
        }
        if (const auto it = m_values.find(key); it != m_values.end())
        {
            it->second = std::move(value);
            return;
        }
        m_values.emplace(std::string{key}, std::move(value));
    }

    bool blackboard::erase(std::string_view key)
    {
        const auto it = m_values.find(key);
        if (it == m_values.end())
        {
            return false;
        }
        m_values.erase(it);
        ++m_version;
        return true;
    }

    void blackboard::clear()
    {
        if (!m_values.empty())
        {
            m_values.clear();
            ++m_version;
        }
    }

    bool blackboard::get_bool(std::string_view key, bool fallback) const
    {
        const blackboard_value* value = find(key);
        const bool* held = value != nullptr ? std::get_if<bool>(value) : nullptr;
        return held != nullptr ? *held : fallback;
    }

    double blackboard::get_number(std::string_view key, double fallback) const
    {
        const blackboard_value* value = find(key);
        const double* held = value != nullptr ? std::get_if<double>(value) : nullptr;
        return held != nullptr ? *held : fallback;
    }

    std::string blackboard::get_string(std::string_view key, std::string_view fallback) const
    {
        const blackboard_value* value = find(key);
        const std::string* held = value != nullptr ? std::get_if<std::string>(value) : nullptr;
        return held != nullptr ? *held : std::string{fallback};
    }

    node* blackboard::get_node(std::string_view key) const
    {
        const blackboard_value* value = find(key);
        const node_handle* held = value != nullptr ? std::get_if<node_handle>(value) : nullptr;
        return held != nullptr ? held->get() : nullptr;
    }

    std::optional<core::math::dvec3> blackboard::get_position(std::string_view key) const
    {
        const blackboard_value* value = find(key);
        if (value == nullptr)
        {
            return std::nullopt;
        }
        if (const core::math::vec3* held = std::get_if<core::math::vec3>(value))
        {
            return core::math::dvec3{*held};
        }
        if (const node* target = get_node(key))
        {
            return target->world_position();
        }
        return std::nullopt;
    }
} // namespace runtime::ai
