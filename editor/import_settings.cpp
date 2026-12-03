// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <editor/import_settings.hpp>

#include <algorithm>

#include <assets/asset_database.hpp>

namespace editor
{
    namespace
    {
        import_setting
        choice(std::string key, std::string default_value, std::vector<std::string> choices, std::string description)
        {
            import_setting setting;
            setting.key = std::move(key);
            setting.kind = import_setting_kind::choice;
            setting.default_value = std::move(default_value);
            setting.choices = std::move(choices);
            setting.description = std::move(description);
            return setting;
        }

        import_setting flag(std::string key, bool default_value, std::string description)
        {
            import_setting setting;
            setting.key = std::move(key);
            setting.kind = import_setting_kind::boolean;
            setting.default_value = default_value;
            setting.description = std::move(description);
            return setting;
        }

        import_setting number(std::string key, double default_value, double minimum, std::string description)
        {
            import_setting setting;
            setting.key = std::move(key);
            setting.kind = import_setting_kind::number;
            setting.default_value = default_value;
            setting.minimum = minimum;
            setting.description = std::move(description);
            return setting;
        }
    } // namespace

    const std::vector<import_setting>& import_settings_schema(std::string_view importer)
    {
        static const std::vector<import_setting> texture = {
            choice("color_space",
                   "srgb",
                   {"srgb", "linear"},
                   "The colour space the image was authored in: srgb for colour, linear for data maps"),
            flag("mipmaps", true, "Build the texture's mip chain"),
            choice("compression",
                   "none",
                   {"none", "etc1s", "uastc"},
                   "How the cooked texture is compressed: none, or a Basis Universal mode"),
        };
        static const std::vector<import_setting> model = {
            number("scale", 1.0, 0.0001, "The scale the model is placed at"),
            flag("optimize", true, "Reorder the meshes for the vertex cache, overdraw and vertex fetch when cooked"),
            flag("lods", true, "Give the meshes levels of detail when cooked"),
        };
        static const std::vector<import_setting> audio = {
            choice("streaming",
                   "auto",
                   {"auto", "stream", "decode"},
                   "auto: stream a long clip, decode a short one; stream: always; decode: never"),
        };
        static const std::vector<import_setting> none;
        if (importer == "texture")
        {
            return texture;
        }
        if (importer == "model")
        {
            return model;
        }
        if (importer == "audio")
        {
            return audio;
        }
        return none;
    }

    bool valid_import_setting(const import_setting& setting, const nlohmann::json& value)
    {
        switch (setting.kind)
        {
        case import_setting_kind::boolean:
            return value.is_boolean();
        case import_setting_kind::number:
            return value.is_number() && value.get<double>() >= setting.minimum;
        case import_setting_kind::choice:
            return value.is_string() &&
                   std::find(setting.choices.begin(), setting.choices.end(), value.get<std::string>()) !=
                       setting.choices.end();
        }
        return false;
    }

    nlohmann::json effective_import_settings(std::string_view importer, const nlohmann::json& stored)
    {
        nlohmann::json settings = stored.is_object() ? stored : nlohmann::json::object();
        for (const import_setting& setting : import_settings_schema(importer))
        {
            const auto found = settings.find(setting.key);
            if (found == settings.end() || !valid_import_setting(setting, *found))
            {
                settings[setting.key] = setting.default_value;
            }
        }
        return settings;
    }

    bool write_import_settings(assets::asset_database& database,
                               const std::string& path,
                               const nlohmann::json& settings,
                               std::string& error)
    {
        const assets::asset_record* record = database.find(path);
        if (record == nullptr)
        {
            error = "'" + path + "' is not an asset";
            return false;
        }
        if (!settings.is_object())
        {
            error = "import settings must be an object";
            return false;
        }
        for (const import_setting& setting : import_settings_schema(record->importer))
        {
            const auto found = settings.find(setting.key);
            if (found != settings.end() && !valid_import_setting(setting, *found))
            {
                error = "'" + found->dump() + "' is not a valid " + setting.key;
                return false;
            }
        }
        return database.set_import_settings(path, settings, error);
    }

    bool reimport_asset(assets::asset_database& database, const std::string& path, std::string& error)
    {
        database.scan();
        if (database.find(path) == nullptr)
        {
            error = "'" + path + "' is no longer an asset";
            return false;
        }
        return true;
    }
} // namespace editor
