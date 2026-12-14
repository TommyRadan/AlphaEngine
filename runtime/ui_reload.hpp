// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_reload.hpp
 * @brief Live reload of UI documents and stylesheets: a changed `.ui.json`
 *        or `.uistyle` file applied to every instance of it that lives in a
 *        scene, restyled and laid out again in place, its nodes and its
 *        widgets' state kept.
 *
 * A stylesheet takes the place of the sheet of the same path in every live
 * document that cascades it (one its @c stylesheets list, or its theme). A
 * document takes the place of a live one read from the same path
 * (@c ui_document_state::source) when its widget tree has the same shape —
 * the same widgets, by name and kind, under the same parents, in the same
 * order — so its nodes stay as they are: its styles, rules, stylesheets,
 * classes, inline declarations, rects and layout take effect, each
 * widget's states, value (with the parts it sizes), a text field's text,
 * scroll and listeners stay, and so do the
 * classes code added to a widget beyond the document's. A document whose
 * tree changed shape, or one whose collection rows were taken out of it to
 * be built from a view model, is left as it is (counted as refused), to be
 * instantiated again.
 *
 * Tools builds over loose content watch the files of every live document
 * and the stylesheets they cascade (@ref ui_file_watcher, which the engine
 * polls once a second, while paused too), beside the asset cache's texture
 * reload and the script host's; a tool that saves one reloads it at once
 * with @ref reload_ui_file. Main-thread-only, as the scenes are.
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/ui/document.hpp>

namespace runtime
{
    struct scene;
    struct scene_manager;
    struct ui_document_state;

    /** @brief What a reload did. */
    struct ui_reload_report
    {
        /** @brief Live documents that took the new document. */
        std::size_t documents{0};
        /** @brief Live documents that took the new stylesheet. */
        std::size_t stylesheets{0};
        /** @brief Live documents of the path left as they were: their tree changed shape. */
        std::size_t refused{0};

        std::size_t applied() const noexcept
        {
            return documents + stylesheets;
        }
    };

    /**
     * @brief Puts the document @p read, as a file holds it, in place of
     *        @p state's when their widget trees, the parts of each widget
     *        added as instantiation adds them, have the same shape (see the
     *        file notes), marking it for a restyle and a layout; false,
     *        changing nothing, when they do not.
     */
    ALPHA_API bool reload_ui_document(ui_document_state& state, const rendering_engine::ui::document& read);

    /**
     * @brief Reads the UI document or stylesheet @p path (a VFS path, as a
     *        document names its stylesheets and as it was instantiated from)
     *        and applies it to every live document of @p target that uses it.
     *        Nothing is applied when it does not read, which is logged.
     */
    ALPHA_API ui_reload_report reload_ui_file(scene& target, const std::string& path);

    /** @brief @ref reload_ui_file over every scene of @p scenes. */
    ALPHA_API ui_reload_report reload_ui_file(scene_manager& scenes, const std::string& path);

    /**
     * @brief Watches the files of the live UI documents of a set of scenes
     *        and the stylesheets they cascade, by their modification times
     *        under a content root, and reloads each that changed.
     */
    class ALPHA_API ui_file_watcher
    {
    public:
        /** @brief Watches files as the content root @p root holds them (a VFS path under it). */
        explicit ui_file_watcher(std::filesystem::path root);

        /**
         * @brief Reloads every watched file whose modification time moved
         *        since the last poll in the documents that poll saw, and starts
         *        watching the files of the documents instantiated since; a
         *        file seen for the first time is only noted, and one no live
         *        document reads any more is forgotten.
         */
        ui_reload_report poll(scene_manager& scenes);

    private:
        std::filesystem::path m_root;
        std::map<std::string, std::filesystem::file_time_type> m_times;
        // The live documents the last poll saw; only they are reloaded, a document instantiated since being as its
        // file is.
        std::vector<std::weak_ptr<ui_document_state>> m_seen;
    };
} // namespace runtime
