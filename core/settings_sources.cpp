// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/settings_sources.hpp>

#include <algorithm>
#include <utility>

namespace core
{
    const char* settings_layer_name(settings_layer layer) noexcept
    {
        switch (layer)
        {
        case settings_layer::compiled_default:
            return "compiled default";
        case settings_layer::project:
            return "project";
        case settings_layer::settings_file:
            return "settings file";
        case settings_layer::environment:
            return "environment";
        case settings_layer::command_line:
            return "command line";
        }
        return "unknown";
    }

    const settings_value_source* settings_sources::find(std::string_view section, std::string_view key) const noexcept
    {
        const auto it = std::find_if(m_values.begin(),
                                     m_values.end(),
                                     [&](const settings_value_source& source)
                                     { return source.section == section && source.key == key; });
        return it != m_values.end() ? &*it : nullptr;
    }

    settings_value_source* settings_sources::find_mutable(std::string_view section, std::string_view key) noexcept
    {
        return const_cast<settings_value_source*>(std::as_const(*this).find(section, key));
    }

    void settings_sources::add(std::string section, std::string key, nlohmann::json value)
    {
        settings_value_source source{.section = std::move(section),
                                     .key = std::move(key),
                                     .layer = settings_layer::compiled_default,
                                     .value = value,
                                     .layers = {}};
        source.layers.push_back({settings_layer::compiled_default, std::move(value)});
        m_values.push_back(std::move(source));
    }

    void
    settings_sources::record(std::string_view section, std::string_view key, settings_layer layer, nlohmann::json value)
    {
        settings_value_source* source = find_mutable(section, key);
        if (source == nullptr)
        {
            return;
        }
        source->layer = layer;
        source->value = value;
        // Layers apply in order, so a layer seen already is the last one recorded.
        if (!source->layers.empty() && source->layers.back().layer == layer)
        {
            source->layers.back().value = std::move(value);
        }
        else
        {
            source->layers.push_back({layer, std::move(value)});
        }
    }
} // namespace core
