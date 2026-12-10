// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/icon_atlas.hpp>

#include <cmath>
#include <exception>

#include <nlohmann/json.hpp>

namespace assets
{
    std::optional<icon_atlas> parse_icon_atlas(std::string_view text, std::string& error)
    {
        using json = nlohmann::json;
        json root;
        try
        {
            root = json::parse(text);
        }
        catch (const std::exception& failure)
        {
            error = std::string{"not JSON: "} + failure.what();
            return std::nullopt;
        }
        if (!root.is_object())
        {
            error = "an icon atlas is a JSON object";
            return std::nullopt;
        }
        if (root.value("format", std::string{}) != "alphaengine.icons" || !root.contains("version") ||
            !root["version"].is_number_integer() || root["version"].get<int>() != 1)
        {
            error = "expected \"format\": \"alphaengine.icons\" and \"version\": 1";
            return std::nullopt;
        }
        if (!root.contains("texture") || !root["texture"].is_string() || root["texture"].get<std::string>().empty())
        {
            error = "'texture' names the atlas's texture";
            return std::nullopt;
        }
        icon_atlas out;
        out.texture = root["texture"].get<std::string>();
        if (!root.contains("icons") || !root["icons"].is_object())
        {
            error = "'icons' is an object of icon rects by name";
            return std::nullopt;
        }
        for (const auto& [name, value] : root["icons"].items())
        {
            if (name.empty() || !value.is_array() || value.size() != 4)
            {
                error = "icon '" + name + "' is [x, y, width, height]";
                return std::nullopt;
            }
            float numbers[4]{};
            for (std::size_t index = 0; index < 4; ++index)
            {
                if (!value[index].is_number() || !std::isfinite(value[index].get<double>()) ||
                    value[index].get<double>() < 0.0)
                {
                    error = "icon '" + name + "' is [x, y, width, height] of numbers, none negative";
                    return std::nullopt;
                }
                numbers[index] = value[index].get<float>();
            }
            if (numbers[2] <= 0.0f || numbers[3] <= 0.0f)
            {
                error = "icon '" + name + "' has a width and a height";
                return std::nullopt;
            }
            out.icons.emplace(name, icon_rect{numbers[0], numbers[1], numbers[2], numbers[3]});
        }
        return out;
    }
} // namespace assets
