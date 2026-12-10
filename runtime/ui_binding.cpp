// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/ui_binding.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>

namespace runtime
{
    namespace
    {
        std::string number_text(double value, int decimals)
        {
            char buffer[64];
            if (decimals >= 0)
            {
                std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
                return buffer;
            }
            if (std::isfinite(value) && value == std::floor(value) && std::fabs(value) < 1e15)
            {
                std::snprintf(buffer, sizeof(buffer), "%.0f", value);
                return buffer;
            }
            std::snprintf(buffer, sizeof(buffer), "%g", value);
            return buffer;
        }

        std::string value_text(const ui_value& value, int decimals)
        {
            if (const auto* number = std::get_if<double>(&value))
            {
                return number_text(*number, decimals);
            }
            if (const auto* flag = std::get_if<bool>(&value))
            {
                return *flag ? "true" : "false";
            }
            if (const auto* text = std::get_if<std::string>(&value))
            {
                return *text;
            }
            return {};
        }

        /** @brief @p path cut at its dots. */
        std::vector<std::string_view> split_path(std::string_view path)
        {
            std::vector<std::string_view> parts;
            std::size_t start = 0;
            while (start <= path.size())
            {
                const std::size_t dot = path.find('.', start);
                const std::size_t end = dot == std::string_view::npos ? path.size() : dot;
                parts.push_back(path.substr(start, end - start));
                if (dot == std::string_view::npos)
                {
                    break;
                }
                start = dot + 1;
            }
            return parts;
        }

        std::optional<ui_value> to_ui_value(const field_value& value)
        {
            if (const auto* flag = std::get_if<bool>(&value))
            {
                return ui_value{*flag};
            }
            if (const auto* integer = std::get_if<int64_t>(&value))
            {
                return ui_value{static_cast<double>(*integer)};
            }
            if (const auto* number = std::get_if<float>(&value))
            {
                return ui_value{static_cast<double>(*number)};
            }
            if (const auto* text = std::get_if<std::string>(&value))
            {
                return ui_value{*text};
            }
            return std::nullopt;
        }

        /** @brief @p value in the form of @p current, the field's value now; nothing when it does not convert. */
        std::optional<field_value> to_field_value(const ui_value& value, const field_value& current)
        {
            if (std::holds_alternative<bool>(current))
            {
                if (const auto* flag = std::get_if<bool>(&value))
                {
                    return field_value{*flag};
                }
                return std::nullopt;
            }
            if (std::holds_alternative<int64_t>(current))
            {
                if (const auto* number = std::get_if<double>(&value))
                {
                    return field_value{static_cast<int64_t>(std::llround(*number))};
                }
                return std::nullopt;
            }
            if (std::holds_alternative<float>(current))
            {
                if (const auto* number = std::get_if<double>(&value))
                {
                    return field_value{static_cast<float>(*number)};
                }
                return std::nullopt;
            }
            if (std::holds_alternative<std::string>(current))
            {
                if (const auto* text = std::get_if<std::string>(&value))
                {
                    return field_value{*text};
                }
                return std::nullopt;
            }
            return std::nullopt;
        }

        field_value* find_entry(object_value& object, std::string_view name)
        {
            for (field_entry& entry : object.fields)
            {
                if (entry.name == name)
                {
                    return &entry.value;
                }
            }
            return nullptr;
        }

        /** @brief Writes @p value at @p parts within @p object; false when a part is missing or the value does not
         * convert. */
        bool set_nested(object_value& object, std::span<const std::string_view> parts, const ui_value& value)
        {
            field_value* entry = find_entry(object, parts.front());
            if (entry == nullptr)
            {
                return false;
            }
            if (parts.size() == 1)
            {
                std::optional<field_value> converted = to_field_value(value, *entry);
                if (!converted)
                {
                    return false;
                }
                *entry = std::move(*converted);
                return true;
            }
            auto* inner = std::get_if<object_value>(entry);
            return inner != nullptr && set_nested(*inner, parts.subspan(1), value);
        }
    } // namespace

    std::string ui_value_text(const ui_value& value)
    {
        return value_text(value, -1);
    }

    std::string format_ui_value(std::string_view format, const ui_value& value)
    {
        if (format.empty())
        {
            return ui_value_text(value);
        }
        std::string out;
        out.reserve(format.size() + 16);
        std::size_t at = 0;
        while (at < format.size())
        {
            const std::size_t open = format.find('{', at);
            if (open == std::string_view::npos)
            {
                out.append(format.substr(at));
                break;
            }
            const std::size_t close = format.find('}', open);
            if (close == std::string_view::npos)
            {
                out.append(format.substr(at));
                break;
            }
            out.append(format.substr(at, open - at));
            const std::string_view spec = format.substr(open + 1, close - open - 1);
            int decimals = -1;
            if (spec == ":d")
            {
                decimals = 0;
            }
            else if (spec.size() >= 4 && spec.substr(0, 2) == ":." && spec.back() == 'f')
            {
                decimals = 0;
                for (const char digit : spec.substr(2, spec.size() - 3))
                {
                    if (digit < '0' || digit > '9')
                    {
                        decimals = -1;
                        break;
                    }
                    decimals = std::min(decimals * 10 + (digit - '0'), 17);
                }
            }
            out += value_text(value, decimals);
            at = close + 1;
        }
        return out;
    }

    ui_view_model::~ui_view_model() = default;

    std::optional<std::size_t> ui_view_model::count(std::string_view /*path*/) const
    {
        return std::nullopt;
    }

    std::vector<std::string> ui_view_model::fields(std::string_view /*path*/) const
    {
        return {};
    }

    void ui_view_model::notify(std::string_view /*field*/)
    {
        ++m_revision;
    }

    reflected_view_model::reflected_view_model(void* object, const type_info& type) : m_object{object}, m_type{&type} {}

    std::optional<ui_value> reflected_view_model::get(std::string_view path) const
    {
        const std::vector<std::string_view> parts = split_path(path);
        const field_info* field = m_type->find_field(parts.front());
        if (field == nullptr || !field->get)
        {
            return std::nullopt;
        }
        field_value value = field->get(m_object);
        for (std::size_t i = 1; i < parts.size(); ++i)
        {
            const auto* object = std::get_if<object_value>(&value);
            const field_value* inner = object != nullptr ? find_field(*object, parts[i]) : nullptr;
            if (inner == nullptr)
            {
                return std::nullopt;
            }
            field_value next = *inner;
            value = std::move(next);
        }
        return to_ui_value(value);
    }

    bool reflected_view_model::set(std::string_view path, const ui_value& value)
    {
        const std::vector<std::string_view> parts = split_path(path);
        const field_info* field = m_type->find_field(parts.front());
        if (field == nullptr || !field->get || !field->set)
        {
            return false;
        }
        field_value current = field->get(m_object);
        std::optional<field_value> written;
        if (parts.size() == 1)
        {
            written = to_field_value(value, current);
        }
        else if (auto* object = std::get_if<object_value>(&current);
                 object != nullptr && set_nested(*object, std::span{parts}.subspan(1), value))
        {
            written = std::move(current);
        }
        if (!written || !field->set(m_object, *written, nullptr))
        {
            return false;
        }
        notify(path);
        return true;
    }

    std::vector<std::string> reflected_view_model::fields(std::string_view path) const
    {
        // A value a binding reads, or an object to walk into.
        const auto listed = [](const field_value& value)
        { return std::holds_alternative<object_value>(value) || to_ui_value(value).has_value(); };
        std::vector<std::string> out;
        if (path.empty())
        {
            for (const field_info& field : m_type->fields)
            {
                if (field.get && field.applies_to(m_object) && listed(field.get(m_object)))
                {
                    out.push_back(field.name);
                }
            }
            return out;
        }
        const std::vector<std::string_view> parts = split_path(path);
        const field_info* field = m_type->find_field(parts.front());
        if (field == nullptr || !field->get)
        {
            return out;
        }
        field_value value = field->get(m_object);
        for (std::size_t i = 1; i < parts.size(); ++i)
        {
            const auto* object = std::get_if<object_value>(&value);
            const field_value* inner = object != nullptr ? find_field(*object, parts[i]) : nullptr;
            if (inner == nullptr)
            {
                return out;
            }
            field_value next = *inner;
            value = std::move(next);
        }
        if (const auto* object = std::get_if<object_value>(&value))
        {
            for (const field_entry& entry : object->fields)
            {
                if (listed(entry.value))
                {
                    out.push_back(entry.name);
                }
            }
        }
        return out;
    }
} // namespace runtime
