// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file import_settings.hpp
 * @brief The import settings the Assets panel edits per importer, as a
 *        schema of named fields, and how an edit reaches the asset's
 *        @c .meta file.
 *
 * Each importer's settings are a JSON object in its meta (see
 * assets/asset_database.hpp). The schema lists the ones the editor shows,
 * with the default each takes when the meta lacks it:
 * - a texture's @c color_space (@c "srgb" or @c "linear"), @c mipmaps and
 *   @c compression (@c "none", or Basis Universal's @c "etc1s" or
 *   @c "uastc", which the runtime transcodes);
 * - a model's @c scale (the editor places the model at it), @c optimize
 *   (reorder its meshes for the GPU when cooked) and @c lods (give its
 *   meshes levels of detail when cooked);
 * - an audio clip's @c streaming: @c "auto" (by the mixer's length
 *   threshold), @c "stream" (always read from the file while it plays) or
 *   @c "decode" (always decoded whole).
 * A key the schema does not list is kept as it is.
 *
 * Device-free and ImGui-free: the unit tests run it on a database over a
 * temporary directory.
 */

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace assets
{
    struct asset_database;
} // namespace assets

namespace editor
{
    /** @brief The kind of value one import setting holds. */
    enum class import_setting_kind
    {
        boolean,
        number,
        // One of @ref import_setting::choices.
        choice,
    };

    /** @brief One import setting of the schema. */
    struct import_setting
    {
        /** @brief Its key in the meta's @c settings object. */
        std::string key;
        import_setting_kind kind{import_setting_kind::boolean};
        /** @brief The value a meta without the key stands for. */
        nlohmann::json default_value;
        /** @brief A choice setting's values. */
        std::vector<std::string> choices;
        /** @brief A number setting's smallest value. */
        double minimum{0.0};
        /** @brief What the setting does, for the panel's tooltip. */
        std::string description;
    };

    /** @brief The settings @p importer's assets have; empty for an importer with none. */
    const std::vector<import_setting>& import_settings_schema(std::string_view importer);

    /**
     * @brief @p stored with every setting of @p importer's schema it lacks,
     *        or holds as the wrong kind of value, at its default; the keys
     *        the schema does not list are kept. An object whatever
     *        @p stored is.
     */
    nlohmann::json effective_import_settings(std::string_view importer, const nlohmann::json& stored);

    /**
     * @brief Whether @p value is a valid value of @p setting: the right JSON
     *        kind, a number at least its minimum, a choice among its choices.
     */
    bool valid_import_setting(const import_setting& setting, const nlohmann::json& value);

    /**
     * @brief Writes @p settings as the import settings of the asset at
     *        @p path, through @c assets::asset_database::set_import_settings,
     *        after checking every schema setting it holds; false, with the
     *        reason in @p error, when a value is not valid or the meta
     *        cannot be written.
     */
    bool write_import_settings(assets::asset_database& database,
                               const std::string& path,
                               const nlohmann::json& settings,
                               std::string& error);

    /**
     * @brief Reimports the asset at @p path: rescans the database, which
     *        reads the file again (its meta's source hash follows the
     *        content) and keeps its GUID. False, with the reason in
     *        @p error, when no asset is at @p path afterwards.
     */
    bool reimport_asset(assets::asset_database& database, const std::string& path, std::string& error);
} // namespace editor
