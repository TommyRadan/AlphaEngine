// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_accessibility.hpp
 * @brief What the UI shows, as meaning rather than quads: the accessibility
 *        tree a screen reader, a tool or a test reads, built device-free from
 *        the UI documents' state.
 *
 * Each widget that means something is a node: its role (a button, a
 * checkbox, a slider, ...), its name, its description, its value and its
 * states, under the node of the nearest widget above it that is one.
 *
 * - **Roles** follow the widget's kind: a button is a @c button, a toggle a
 *   @c checkbox, a slider a @c slider, a progress bar a @c progress_bar, a
 *   text field a @c text_field, a list view a @c list (each of its rows
 *   that shows an item a @c list_item), a tab view a @c tab_list (each of
 *   its tab buttons a @c tab, and the page shown after them), a dropdown a
 *   @c combo_box (each of its options an @c option while it is open), a
 *   dialog a @c dialog, a label a @c text. A group, a panel, a scroll view
 *   and a shape mean nothing unless the document names them
 *   (@c accessible_name), as a @c group; an image means something only when
 *   it is named, as an @c image; either way their children go under the
 *   nearest node above. A widget's parts (a slider's thumb, a toggle's box)
 *   are its own drawing and no nodes, but the parts that hold children (a
 *   scroll view's content, a dialog's box, a tab view's pages) pass them
 *   through. What a part is comes from the parts the widget's kind is
 *   expanded into (rendering_engine/ui/widgets.hpp), so a list row's own
 *   widgets, named under the row, are nodes of their own.
 * - **The name** is the widget's @c accessible_name, else the text it shows
 *   (its label's, as a script or a binding last set it, in the locale shown
 *   while it follows a text key). A text field is never named by what was
 *   typed in it, but by its text key's text or its placeholder, and a
 *   dropdown by its own text key's text or text, not the option it shows,
 *   which is its value; a text with no name is left out.
 * - **The description** is its @c accessible_description, else its tooltip,
 *   else a text field's placeholder where that is not its name.
 * - **The value** is a slider's or progress bar's number with its range, a
 *   toggle's checked state, a dropdown's option and a text field's text (a
 *   password's left out).
 * - **The states**: disabled, focused, selected, checked and expanded. A
 *   widget its style hides (@c visibility: hidden), or whose node is not
 *   active, is left out with everything under it.
 *
 * The **focus order** is the order the UI's navigation moves the focus in
 * (runtime/ui_pointer.hpp): the controls that take the focus, not disabled
 * and shown, in paint order; the focused node is the one in @c :focus.
 *
 * A node's id stays the same while its document and its widget do: a hash
 * of the document's key and the widget's name, which a document holds
 * once. The tree's @c revision is a
 * hash of everything it holds, so it moves when, and only when, what a
 * reader of it would be told changes.
 *
 * The engine's tree (@ref collect_accessibility_tree) holds every document
 * of every scene in the order the pointer visits them, without the
 * documents a modal screen of the screen stack covers (runtime/ui_screens.hpp),
 * a screen being popped or an anchored document that is hidden
 * (runtime/components/ui_anchor_component.hpp); Lua reads it as @c ui.accessibility_tree().
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec2.hpp>

namespace runtime
{
    class localization;
    struct scene_manager;
    class ui_screens;
    struct ui_document_state;

    /** @brief What a node of the accessibility tree is (see the file comment). */
    enum class accessibility_role : std::uint8_t
    {
        group,
        text,
        image,
        button,
        checkbox,
        slider,
        progress_bar,
        text_field,
        list,
        list_item,
        tab_list,
        tab,
        combo_box,
        option,
        dialog,
    };

    /** @brief The name scripts and logs give @p role: @c "button", @c "checkbox", ... */
    ALPHA_API std::string_view accessibility_role_name(accessibility_role role);

    /** @brief One node of the accessibility tree. */
    struct accessibility_node
    {
        static constexpr std::size_t npos = static_cast<std::size_t>(-1);

        /** @brief Stays the same while its document and widget do (see the file comment). */
        std::uint64_t id{0};
        accessibility_role role{accessibility_role::group};
        std::string name;
        std::string description;
        /** @brief The value as a reader says it: a number, a dropdown's option, a text field's text; empty for none. */
        std::string value;
        /** @brief Whether the node has a number in a range: a slider's or a progress bar's. */
        bool has_range{false};
        float number{0.0f};
        float min{0.0f};
        float max{0.0f};
        /** @brief A slider's step; 0 for none. */
        float step{0.0f};
        bool disabled{false};
        bool focused{false};
        bool selected{false};
        bool checked{false};
        /** @brief Whether a dropdown is open; only a combo box reads it. */
        bool expanded{false};
        /** @brief Whether the node takes the focus (see the file comment). */
        bool focusable{false};
        /** @brief Index of its parent in @ref accessibility_tree::nodes; @ref npos at the top. */
        std::size_t parent{npos};
        /** @brief Indices of its children, in order. */
        std::vector<std::size_t> children;
        /** @brief The widget's name in its document. */
        std::string widget;
        /** @brief The corners of the widget's rect, in drawable pixels. */
        core::math::vec2 bounds_min{0.0f, 0.0f};
        core::math::vec2 bounds_max{0.0f, 0.0f};

        bool operator==(const accessibility_node&) const = default;
    };

    /** @brief The accessibility tree of one document, or of every document shown. */
    struct accessibility_tree
    {
        /** @brief Every node, each after its parent. */
        std::vector<accessibility_node> nodes;
        /** @brief The nodes at the top, in order. */
        std::vector<std::size_t> roots;
        /** @brief The nodes that take the focus, in the order the focus moves through them. */
        std::vector<std::size_t> focus_order;
        /** @brief The focused node, or @ref accessibility_node::npos. */
        std::size_t focused{accessibility_node::npos};
        /** @brief A hash of everything the tree holds (see the file comment). */
        std::uint64_t revision{0};

        /** @brief The node of id @p id, or null. */
        ALPHA_API const accessibility_node* find(std::uint64_t id) const;

        /** @brief The node of the widget named @p widget, or null (the first, across several documents). */
        ALPHA_API const accessibility_node* find_widget(std::string_view widget) const;
    };

    /** @brief The text of a string table's key in the locale shown; null for no table, which leaves keys as they are.
     */
    using accessibility_text = std::function<std::string(std::string_view key)>;

    /**
     * @brief The tree of @p document (see the file comment), its ids made with
     *        @p document_key, its text keys read through @p text.
     */
    ALPHA_API accessibility_tree build_accessibility_tree(const ui_document_state& document,
                                                          std::uint64_t document_key,
                                                          const accessibility_text& text = {});

    /** @brief Appends @p tree's nodes to @p into, as roots after its own, its focus order after its own. */
    ALPHA_API void append_accessibility_tree(accessibility_tree& into, const accessibility_tree& tree);

    /** @brief Where a node of the engine's tree comes from: its document and its widget's name there. */
    struct accessibility_target
    {
        ui_document_state* document{nullptr};
        std::string widget;
    };

    /**
     * @brief The engine's tree: every document shown in the scenes of
     *        @p scenes, but those a modal screen of @p screens covers or a
     *        popped screen's, each keyed by its node, its text keys read
     *        through @p strings (either may be null). With @p targets, also
     *        each node's document and widget, by the node's index, for an
     *        action a reader takes on it.
     */
    ALPHA_API accessibility_tree collect_accessibility_tree(scene_manager& scenes,
                                                            const ui_screens* screens,
                                                            const localization* strings,
                                                            std::vector<accessibility_target>* targets = nullptr);
} // namespace runtime
