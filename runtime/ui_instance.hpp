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
 *
 * The document's stylesheets are read through the VFS as it is built, and
 * the document lives on in a @ref ui_document_component on the node it is
 * instantiated under (the scene's root when none is given), which keeps
 * each widget's classes, states and computed style: a change of a class
 * (@ref ui_instance::add_class), a state (@ref ui_instance::set_state) or
 * the theme (@ref ui_instance::set_theme) restyles the widgets it reaches
 * before the next render extraction.
 */

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/ui/document.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/ui_binding.hpp>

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

        /** @brief The live document the widgets belong to; null for an instance built without one. */
        std::shared_ptr<ui_document_state> document;

        /** @brief Adds the class @p class_name to the widget @p name; false for an unknown widget or one it has. */
        bool add_class(std::string_view name, const std::string& class_name) const;

        /** @brief Removes the class @p class_name from the widget @p name; false when it lacks it. */
        bool remove_class(std::string_view name, std::string_view class_name) const;

        /** @brief Whether the widget @p name has the class @p class_name. */
        bool has_class(std::string_view name, std::string_view class_name) const;

        /**
         * @brief Sets (@p on) or clears the states @p state
         *        (@c rendering_engine::ui::widget_state bits) of the widget
         *        @p name; false for an unknown widget.
         */
        bool set_state(std::string_view name, rendering_engine::ui::state_flags state, bool on) const;

        /** @brief The states of the widget @p name; none for an unknown widget. */
        rendering_engine::ui::state_flags states(std::string_view name) const;

        /**
         * @brief Swaps the document's theme sheet for the stylesheet
         *        @p path (read through the VFS), last in its cascade; an
         *        empty path drops the theme.
         * @return False, with @p error saying why, when the sheet does not
         *         read; the theme is then left as it was.
         */
        bool set_theme(const std::string& path, std::string& error) const;

        /**
         * @brief Calls @p handler with every event of @p type of the widget
         *        @p name (runtime/components/ui_document_component.hpp),
         *        whether the pointer or code caused it; false for an unknown
         *        widget.
         */
        bool on(std::string_view name, ui_event_type type, std::function<void(const ui_event&)> handler) const;

        /** @brief Clicks the widget @p name as the pointer does; false for an unknown widget. */
        bool click(std::string_view name) const;

        /**
         * @brief Sets the value of the toggle, slider or progress bar @p name
         *        (held and stepped as its kind holds it), emitting its
         *        value change; false when it did not change.
         */
        bool set_value(std::string_view name, float value) const;

        /** @brief Opens (@p open) or closes the dropdown or dialog @p name; false for another widget. */
        bool set_open(std::string_view name, bool open) const;

        /** @brief Scrolls the scroll or list view @p name to @p offset points; false for another widget. */
        bool scroll_to(std::string_view name, float offset) const;

        /**
         * @brief Calls @p handler with each input event of @p type that
         *        reaches the widget @p name (runtime/ui_events.hpp): at it and
         *        on the way back up from a widget inside it, or with
         *        @p capture on the way down to one; false for no such widget.
         */
        bool listen(std::string_view name,
                    ui_input_type type,
                    std::function<void(ui_input&)> handler,
                    bool capture = false) const;

        /** @brief The text of the text field @p name as UTF-8; empty for another widget or none. */
        std::string text(std::string_view name) const;

        /**
         * @brief Replaces the text of the text field @p name with @p text,
         *        emitting @c text_changed when it changed; false for another
         *        widget or none.
         */
        bool set_text(std::string_view name, std::string_view text) const;

        /** @brief Gives the list view @p name @p items items, binding its rows again; false for another widget. */
        bool set_items(std::string_view name, int items) const;

        /** @brief The value of the widget @p name; 0 for an unknown widget or one of no value. */
        float value(std::string_view name) const;

        /** @brief The style the widget @p name was last given, or @c nullptr. */
        const rendering_engine::ui::computed_style* style(std::string_view name) const;

        /**
         * @brief Binds the document's widgets to @p model (runtime/ui_binding.hpp;
         *        null unbinds them): their @c bind entries read it before the
         *        next layout and whenever it notifies, and the two-way ones
         *        write the player's changes into it.
         */
        void set_view_model(std::shared_ptr<ui_view_model> model) const;

        /**
         * @brief Plays the document's animation @p name (its own, or one
         *        @ref load_animations added) on real time; see
         *        ui_document_state::play.
         * @return false for an animation the document lacks.
         */
        bool play(std::string_view name,
                  const rendering_engine::ui::ui_play_options& options = {},
                  std::function<void(const std::string&)> on_event = {},
                  std::function<void()> on_finished = {}) const;

        /** @brief Stops the animation @p name, its widgets taking their styles back; false when it was not playing. */
        bool stop(std::string_view name) const;

        /** @brief Whether the animation @p name is playing. */
        bool is_playing(std::string_view name) const;

        /**
         * @brief Adds the animations of the @c .uianim.json asset @p path
         *        (read through the VFS) to the document's, each in place of
         *        one of the same name.
         * @return false, with @p error saying why, when it does not read.
         */
        bool load_animations(const std::string& path, std::string& error) const;
    };

    /**
     * @brief Brings the rows of each of @p document's @c items bindings
     *        (ui_document_state::row_lists) in step with its view model's
     *        collections: a row made from the template for each new key,
     *        each row whose key is gone destroyed, and the rows put in the
     *        collection's order, every other row kept with its nodes and
     *        its state; then gives each row's widgets the element they bind
     *        to. Builds the new rows' elements through @p services, as
     *        @ref instantiate_ui does. Run by
     *        ui_document_state::update_bindings.
     */
    void reconcile_ui_rows(ui_document_state& document, const engine_services* services);

    /**
     * @brief Reads the @c .uianim.json asset @p path through the VFS
     *        (rendering_engine/ui/ui_animation.hpp).
     * @return Its animations, or nothing with @p error saying why.
     */
    ALPHA_API std::optional<std::vector<rendering_engine::ui::ui_animation>> load_ui_animations(const std::string& path,
                                                                                                std::string& error);

    /** @brief What @ref instantiate_ui needs besides the document. */
    struct ui_instantiate_options
    {
        /**
         * @brief The font of a label whose document gives none (neither it
         *        nor its style); with none here either, that label is built
         *        as a node without an element.
         */
        std::string font;
        /** @brief What logs name the document by: the path it was read from, say. */
        std::string source;
        /** @brief The world panel's canvas it draws into and is laid out in; none for the screen. */
        std::optional<ui_canvas_target> canvas;
        /** @brief The anchor it follows on the screen, as it starts; none for a document of the drawable. */
        std::optional<ui_anchor_target> anchor;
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
