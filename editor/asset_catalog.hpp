// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file asset_catalog.hpp
 * @brief What the Assets panel shows and what it hands on: an asset's kind,
 *        the search and type filters, the folder tree, the reference an
 *        asset makes in a component field it is dropped on, and the key a
 *        thumbnail is cached under.
 *
 * Every path is relative to the database's root, with @c / separators, as
 * the asset database names assets. Device-free and ImGui-free: the unit
 * tests run every function on a database over a temporary directory.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <editor/asset_files.hpp>

namespace assets
{
    struct asset_database;
    struct asset_record;
} // namespace assets

namespace editor
{
    /** @brief What an entry of the Assets panel is, as its filter and its icon tell it. */
    enum class asset_kind : uint8_t
    {
        folder,
        texture,
        model,
        scene,
        prefab,
        ui,
        script,
        audio,
        font,
        shader,
        // A file no importer claims: shown, never referenced.
        other,
    };

    /** @brief The number of @ref asset_kind values. */
    inline constexpr std::size_t asset_kind_count = static_cast<std::size_t>(asset_kind::other) + 1;

    /** @brief The kind of the asset an importer name claims (@c "texture" ...); @ref asset_kind::other for the rest. */
    asset_kind kind_of_importer(std::string_view importer) noexcept;

    /** @brief The kind of @p entry: a folder, or the kind of its importer. */
    asset_kind kind_of(const folder_entry& entry) noexcept;

    /** @brief The kind's name as the panel's type filter lists it (@c "Textures", ...). */
    const char* kind_label(asset_kind kind) noexcept;

    /** @brief The bit of @p kind in an @ref asset_filter::kinds mask. */
    constexpr uint32_t kind_bit(asset_kind kind) noexcept
    {
        return 1u << static_cast<uint32_t>(kind);
    }

    /** @brief Which entries the Assets panel lists. */
    struct asset_filter
    {
        /**
         * @brief Text the entry's name must contain, ignoring case; empty
         *        for any name. With a search, the panel lists every match
         *        under the root rather than one folder's entries.
         */
        std::string search;
        /** @brief The kinds listed, as @ref kind_bit bits; folders always pass. */
        uint32_t kinds{~0u};
    };

    /** @brief Whether @p entry passes @p filter (folders pass whatever their kind bit). */
    bool matches(const folder_entry& entry, const asset_filter& filter);

    /**
     * @brief The entries @p filter lists in @p folder: with no search, the
     *        folder's own entries (@ref list_folder) that pass; with one,
     *        every asset under the root whose name contains it and whose
     *        kind passes, in path order, no folder among them.
     */
    std::vector<folder_entry>
    filter_assets(const assets::asset_database& database, const std::string& folder, const asset_filter& filter);

    /** @brief Every folder under the root, depth first and by name, as paths ("" for the root itself left out). */
    std::vector<std::string> list_folders(const assets::asset_database& database);

    /**
     * @brief The value an asset-reference field of @p asset_type (a
     *        component's @c runtime::field_info::asset_type: @c "texture",
     *        @c "mesh", @c "audio", @c "script", @c "prefab", ...) takes
     *        for the asset at @p path, which @p importer claims, or
     *        @c std::nullopt when the field cannot reference it.
     *
     * The path itself where the importer's kind is the field's; a model's
     * first primitive, @c "gltf:<path>#mesh0/prim0", for a mesh field.
     */
    std::optional<std::string>
    field_reference(std::string_view asset_type, const std::string& path, std::string_view importer);

    /**
     * @brief The key the thumbnail of @p record is cached under: its GUID,
     *        the time its file was last written and its import settings, so
     *        an edit to the file or to the settings asks for a new one.
     *        Empty when the file cannot be read.
     */
    std::string thumbnail_key(const assets::asset_database& database, const assets::asset_record& record);
} // namespace editor
