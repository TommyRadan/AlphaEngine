// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/physics_material.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

#include <nlohmann/json.hpp>

#include <core/log.hpp>

namespace assets
{
    namespace
    {
        struct named_mode
        {
            std::string_view name;
            physics_combine mode;
        };

        constexpr std::array<named_mode, 5> k_modes = {{
            {"average", physics_combine::average},
            {"geometric_mean", physics_combine::geometric_mean},
            {"minimum", physics_combine::minimum},
            {"multiply", physics_combine::multiply},
            {"maximum", physics_combine::maximum},
        }};

        bool fail(std::string* error, std::string message)
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
            return false;
        }

        // Reads the non-negative number at @p key into @p out, up to @p max.
        bool read_number(const nlohmann::json& document, const char* key, float max, float& out, std::string* error)
        {
            const auto it = document.find(key);
            if (it == document.end())
            {
                return true;
            }
            if (!it->is_number())
            {
                return fail(error, std::string{"'"} + key + "' is not a number");
            }
            const double value = it->get<double>();
            if (!std::isfinite(value) || value < 0.0 || value > static_cast<double>(max))
            {
                return fail(error,
                            std::string{"'"} + key + "' is " + it->dump() + ", outside 0 to " +
                                std::to_string(static_cast<int>(max)));
            }
            out = static_cast<float>(value);
            return true;
        }

        bool read_mode(const nlohmann::json& document, const char* key, physics_combine& out, std::string* error)
        {
            const auto it = document.find(key);
            if (it == document.end())
            {
                return true;
            }
            const std::optional<physics_combine> mode =
                it->is_string() ? physics_combine_from_name(it->get<std::string>()) : std::nullopt;
            if (!mode.has_value())
            {
                return fail(error,
                            std::string{"'"} + key + "' is " + it->dump() +
                                ", not one of average|geometric_mean|minimum|multiply|maximum");
            }
            out = *mode;
            return true;
        }
    } // namespace

    std::string_view physics_combine_name(physics_combine mode) noexcept
    {
        for (const named_mode& entry : k_modes)
        {
            if (entry.mode == mode)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::optional<physics_combine> physics_combine_from_name(std::string_view name) noexcept
    {
        for (const named_mode& entry : k_modes)
        {
            if (entry.name == name)
            {
                return entry.mode;
            }
        }
        return std::nullopt;
    }

    float combine_physics_values(physics_combine a_mode, float a, physics_combine b_mode, float b) noexcept
    {
        switch (std::max(a_mode, b_mode))
        {
        case physics_combine::average:
            return 0.5f * (a + b);
        case physics_combine::geometric_mean:
            return std::sqrt(std::max(a * b, 0.0f));
        case physics_combine::minimum:
            return std::min(a, b);
        case physics_combine::multiply:
            return a * b;
        case physics_combine::maximum:
            break;
        }
        return std::max(a, b);
    }

    std::optional<physics_material>
    parse_physics_material(std::string_view text, std::string_view label, std::string* error)
    {
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            fail(error, "not a JSON object");
            return std::nullopt;
        }
        physics_material material;
        // Restitution above 1 adds energy at every bounce; friction has no
        // upper bound in physics, but a coefficient past 100 is a typo.
        if (!read_number(document, "friction", 100.0f, material.friction, error) ||
            !read_number(document, "restitution", 1.0f, material.restitution, error) ||
            !read_mode(document, "friction_combine", material.friction_combine, error) ||
            !read_mode(document, "restitution_combine", material.restitution_combine, error))
        {
            return std::nullopt;
        }
        for (const auto& item : document.items())
        {
            const std::string& key = item.key();
            if (key != "friction" && key != "restitution" && key != "friction_combine" && key != "restitution_combine")
            {
                LOG_WRN("physics material %.*s: ignoring unknown key '%s'",
                        static_cast<int>(label.size()),
                        label.data(),
                        key.c_str());
            }
        }
        return material;
    }
} // namespace assets
