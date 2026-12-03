// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_instance.hpp
 * @brief Building a UI document's widgets in a scene, and finding them again
 *        by name from scripts and native code.
 *
 * A UI document (@c rendering_engine/ui/document.hpp, a @c .ui.json file)
 * becomes one node per widget, under the node it is instantiated on, named
 * as the widget and in the document's tree; a panel or a label gets a
 * @ref ui_element_component holding the element, placed at the rect
 * @c place_document resolves for it, so it follows the drawable through a
 * resize as a widget made in code does. Nodes are created in the document's
 * paint order, which is the order their UI proxies paint in. The returned
 * @ref ui_instance maps each widget's name to its node: a script or a
 * native behaviour binds its callbacks and changes its widgets through it,
 * right after instantiating, before the new nodes are linked into the
 * walk.
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/ui/document.hpp>
#include <runtime/node_handle.hpp>

namespace rendering_engine::ui
{
    struct element;
}

namespace runtime
{
    struct node;
    struct scene;

    /** @brief The widgets a UI document was built into, by name. */
    struct ALPHA_API ui_instance
    {
        /** @brief Each widget's name and node, in paint order. */
        std::vector<std::pair<std::string, node_handle>> widgets;

        /** @brief The node of the widget named @p name, or @c nullptr (also once it is destroyed). */
        node* find(std::string_view name) const;

        /**
         * @brief The UI element of the widget named @p name — a
         *        @c ui::panel or @c ui::label — or @c nullptr for a group,
         *        an unknown name or a widget built without an element.
         */
        rendering_engine::ui::element* element(std::string_view name) const;

        /** @brief @ref element as @p E, or @c nullptr when it is not one. */
        template<typename E>
        E* element_as(std::string_view name) const
        {
            return dynamic_cast<E*>(element(name));
        }
    };

    /** @brief What @ref instantiate_ui needs besides the document. */
    struct ui_instantiate_options
    {
        /**
         * @brief The font of a label whose document gives none (neither it
         *        nor its style); with none here either, that label is built
         *        as a node without an element.
         */
        std::string font;
    };

    /**
     * @brief Reads the UI document @p path through the VFS.
     * @return The document, or nothing with @p error saying why.
     */
    ALPHA_API std::optional<rendering_engine::ui::document> load_ui_document(const std::string& path,
                                                                             std::string& error);

    /**
     * @brief Builds @p doc's widgets in @p target_scene under @p parent
     *        (the scene's root when null), one node per widget.
     *
     * Panels and labels get their elements only in a scene of a running
     * engine (one whose services name a GPU device, a renderer and an asset
     * cache); in any other scene the nodes are built without them. A label
     * whose font does not load is built without an element, with a warning.
     * Callable from a behaviour's hook: it only creates nodes and adds
     * components.
     */
    ALPHA_API ui_instance instantiate_ui(scene& target_scene,
                                         node* parent,
                                         const rendering_engine::ui::document& doc,
                                         const ui_instantiate_options& options = {});
} // namespace runtime
