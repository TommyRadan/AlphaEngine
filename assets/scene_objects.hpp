// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene_objects.hpp
 * @brief The split form of a scene file, one file per top-level object, at
 *        the level of its JSON: where its object files live and how they
 *        join into the one document the scene would be whole.
 *
 * A scene file in the split form (format version 4) holds no nodes:
 * @code
 * {"format": "alphaengine.scene", "version": 4, "layout": "split"}
 * @endcode
 * Each child of the scene's root, with its subtree, is a file of its own in
 * the directory beside it named after the scene (@ref scene_objects_directory:
 * @c levels/forest.objects/ for @c levels/forest.scene.json), named by the
 * object's GUID:
 * @code
 * {
 *     "format": "alphaengine.scene.object",
 *     "version": 4,
 *     "guid": "6ca1602902a7322edb2b85be293ae6a1",
 *     "order": 2.5,
 *     "nodes": [{"id": 1, "name": "crate", "parent": null, ...}, {"id": 2, "parent": 1, ...}]
 * }
 * @endcode
 * The scene file lists no objects, so adding or removing one touches no other
 * file. @c "order" places the object among its siblings: the objects are
 * joined by ascending order, ties broken by GUID. The nodes are a scene
 * file's node entries (runtime/scene_serializer.hpp), the object's own node
 * first, with no parent, and their ids local to the file.
 *
 * Joining (@ref join_scene_objects) gives the whole form of the same scene:
 * the objects' nodes in order, renumbered to be unique, each object's own
 * node carrying its @c "guid" and @c "order" after its @c "id" when the
 * keys are kept, so a load gives the node its identity back. Object files
 * have no meta and no importer: the asset database does not list them, and
 * the cook joins a split scene into one file without the keys, as an
 * unsplit scene's would be.
 */

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/guid.hpp>

namespace assets
{
    /** @brief The @c "format" of an object file. */
    inline constexpr std::string_view scene_object_format = "alphaengine.scene.object";

    /** @brief The ending of an object file's name, after the object's GUID. */
    inline constexpr std::string_view scene_object_extension = ".object.json";

    /**
     * @brief The directory holding the object files of the scene file
     *        @p scene: beside it, named after the scene's file name up to
     *        its first dot, with @c ".objects".
     */
    ALPHA_API std::filesystem::path scene_objects_directory(const std::filesystem::path& scene);

    /** @brief Whether @p scene_text is a scene file of the split form (it need not be valid otherwise). */
    ALPHA_API bool is_split_scene(std::string_view scene_text);

    /** @brief One object file of a split scene: its file name and its text. */
    struct scene_object_source
    {
        std::string name;
        std::string text;
    };

    /**
     * @brief The whole form of the split scene @p scene_text whose object
     *        files are @p objects, as JSON text, or @c std::nullopt (with
     *        @p error set) when @p scene_text is no split scene file.
     *
     * Every file in @p objects whose name does not end in
     * @ref scene_object_extension is ignored. An object file that cannot be
     * read as one, or whose GUID another file has already given, is left
     * out, with a line in @p problems naming it. With @p keep_object_keys
     * each object's own node carries its @c "guid" and @c "order".
     */
    ALPHA_API std::optional<std::string> join_scene_objects(std::string_view scene_text,
                                                            const std::vector<scene_object_source>& objects,
                                                            bool keep_object_keys,
                                                            std::vector<std::string>& problems,
                                                            std::string* error = nullptr);

    /**
     * @brief The GUID an object file's text @p text gives its object, its
     *        top-level @c "guid", read without parsing the rest of the file;
     *        @c std::nullopt when it has none that is 32 hex digits. The
     *        object's identity wherever its file is named otherwise, as
     *        @ref join_scene_objects takes it.
     */
    ALPHA_API std::optional<core::guid> scene_object_id(std::string_view text);

    /**
     * @brief The native scene file @p scene as one document: its text when
     *        it is whole, its objects joined (@ref join_scene_objects, without
     *        the object keys) when it is split. @c std::nullopt, with
     *        @p error set, when it cannot be read or an object file is
     *        unfit; for the cook.
     */
    ALPHA_API std::optional<std::string> read_scene_source(const std::filesystem::path& scene,
                                                           std::string* error = nullptr);
} // namespace assets
