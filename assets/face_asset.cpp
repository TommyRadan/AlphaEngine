// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/face_asset.hpp>

#include <algorithm>
#include <cctype>

#include <nlohmann/json.hpp>

namespace assets
{
    using json = nlohmann::json;

    bool is_face_path(std::string_view path) noexcept
    {
        if (path.size() < face_extension.size())
        {
            return false;
        }
        const std::string_view ending = path.substr(path.size() - face_extension.size());
        return std::equal(ending.begin(),
                          ending.end(),
                          face_extension.begin(),
                          [](char a, char b)
                          { return std::tolower(static_cast<unsigned char>(a)) == static_cast<unsigned char>(b); });
    }

    const face_expression* face_asset::find_expression(std::string_view name) const noexcept
    {
        const auto found = std::find_if(expressions.begin(),
                                        expressions.end(),
                                        [name](const face_expression& expression) { return expression.name == name; });
        return found != expressions.end() ? &*found : nullptr;
    }

    std::optional<face_asset> parse_face_asset(std::string_view text, std::string_view label, std::string& error)
    {
        const json document = json::parse(text, nullptr, false);
        const std::string name{label};
        if (document.is_discarded() || !document.is_object())
        {
            error = name + " is not a JSON object";
            return std::nullopt;
        }
        if (document.value("format", std::string{}) != "alphaengine.face")
        {
            error = name + " is not a face (its format is not \"alphaengine.face\")";
            return std::nullopt;
        }
        if (!document.contains("version") || !document["version"].is_number_integer() ||
            document["version"].get<int>() != 1)
        {
            error = name + " is of a face version this build does not read (it reads 1)";
            return std::nullopt;
        }
        face_asset face;
        const auto expressions = document.find("expressions");
        if (expressions == document.end())
        {
            return face;
        }
        if (!expressions->is_object())
        {
            error = name + ": \"expressions\" is not an object of expressions";
            return std::nullopt;
        }
        for (const auto& [expression_name, shapes] : expressions->items())
        {
            const std::string where =
                std::string{name}.append(": the expression '").append(expression_name).append("'");
            if (!shapes.is_object())
            {
                error = where + " is not an object of shapes' weights";
                return std::nullopt;
            }
            face_expression expression;
            expression.name = expression_name;
            for (const auto& [shape_name, weight] : shapes.items())
            {
                const std::optional<face_shape> shape = find_face_shape(shape_name);
                if (!shape.has_value())
                {
                    error = std::string{where}
                                .append(" names '")
                                .append(shape_name)
                                .append("', which is no shape of the face rig");
                    return std::nullopt;
                }
                if (!weight.is_number() || !(weight.get<double>() >= 0.0 && weight.get<double>() <= 1.0))
                {
                    error = std::string{where}
                                .append(" gives '")
                                .append(shape_name)
                                .append("' a weight that is not a number from 0 to 1");
                    return std::nullopt;
                }
                expression.weights.emplace_back(*shape, weight.get<float>());
            }
            face.expressions.push_back(std::move(expression));
        }
        return face;
    }
} // namespace assets
