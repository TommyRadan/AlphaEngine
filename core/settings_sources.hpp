// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file settings_sources.hpp
 * @brief Which settings layer gave each registered field its value: the record @ref core::load_settings keeps
 *        as it applies the layers, which a tool reads (AlphaEditor's project settings window, say) instead of
 *        layering the settings again itself.
 *
 * Every field of every section registered when the settings were resolved has one @ref settings_value_source:
 * its effective value and the layer that gave it, and the value each layer that named the field gave it, in the
 * order @ref core::load_settings applies them. A layer's value that was refused (of the wrong type, out of its
 * range) is not recorded, since it gave the field nothing. A section's custom JSON keys (`input.bindings`) are
 * not fields and have no record.
 */

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/export.hpp>

namespace core
{
    /** @brief The layers @ref load_settings applies, in its order: each overrides the ones before it. */
    enum class settings_layer
    {
        compiled_default, /**< The value the owning module's struct is constructed with. */
        preset,           /**< The preset @ref load_settings is handed, under every layer a game or a user writes. */
        project,          /**< The project's @c settings (the base layers @ref load_settings is handed). */
        settings_file,    /**< The user's `settings.json` in the preference directory, or the file @c --settings
                               names. */
        environment,      /**< An `ALPHAENGINE_*` environment variable. */
        command_line,     /**< A command-line option. */
    };

    /** @brief The lowercase name of @p layer, for a log line or a tool's label ("compiled default", ...). */
    ALPHA_API const char* settings_layer_name(settings_layer layer) noexcept;

    /** @brief The value one layer gave a field. */
    struct settings_layer_value
    {
        settings_layer layer{settings_layer::compiled_default};

        /** @brief The field's value once the layer applied it, as `settings.json` would hold it. */
        nlohmann::json value;
    };

    /** @brief Where one registered field's effective value came from (see the file notes). */
    struct settings_value_source
    {
        /** @brief The section's name, its key in `settings.json` (e.g. "window"). */
        std::string section;

        /** @brief The field's key inside its section (e.g. "width"). */
        std::string key;

        /** @brief The layer the effective value came from: the last one that named the field. */
        settings_layer layer{settings_layer::compiled_default};

        /** @brief The effective value, as `settings.json` would hold it. */
        nlohmann::json value;

        /**
         * @brief Every layer that gave the field a value, in the order they applied, each once (a layer applied
         *        more than once, such as several project documents, keeps its last value); the compiled default
         *        first.
         */
        std::vector<settings_layer_value> layers;

        /** @brief The value @p which gave the field, or null when that layer did not name it. */
        const nlohmann::json* value_from(settings_layer which) const noexcept
        {
            for (const settings_layer_value& entry : layers)
            {
                if (entry.layer == which)
                {
                    return &entry.value;
                }
            }
            return nullptr;
        }
    };

    /**
     * @brief The sources of every registered field's value (see the file notes), in registration order: the
     *        engine's sections, then a game's or a plugin's.
     */
    class ALPHA_API settings_sources
    {
    public:
        /** @brief Every field's source, in registration order. */
        const std::vector<settings_value_source>& values() const noexcept
        {
            return m_values;
        }

        /** @brief The source of the field @p key of the section @p section, or null when none is recorded. */
        const settings_value_source* find(std::string_view section, std::string_view key) const noexcept;

        /**
         * @brief Adds the field @p key of @p section at its compiled default, @p value. Called by
         *        @ref settings_registry::default_sources before any layer applies.
         */
        void add(std::string section, std::string key, nlohmann::json value);

        /**
         * @brief Notes that @p layer gave the field @p key of @p section the value @p value, which is now its
         *        effective one, unless a layer above @p layer gave it one already: the value then goes under that
         *        layer's. A field with no record is ignored.
         */
        void record(std::string_view section, std::string_view key, settings_layer layer, nlohmann::json value);

    private:
        settings_value_source* find_mutable(std::string_view section, std::string_view key) noexcept;

        std::vector<settings_value_source> m_values;
    };
} // namespace core
