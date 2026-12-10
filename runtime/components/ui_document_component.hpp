// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_document_component.hpp
 * @brief The live UI tree of the documents instantiated under a node: each
 *        widget's classes, states and computed style, restyled before the
 *        render extraction.
 */

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/stylesheet.hpp>
#include <runtime/node_handle.hpp>

namespace rendering_engine
{
    struct font_asset;
    struct texture_asset;
} // namespace rendering_engine

namespace runtime
{
    struct engine_services;
    struct node;

    /**
     * @brief One instantiated UI document as it lives on: the document, the
     *        stylesheets it cascades and each widget's classes, states and
     *        computed style.
     *
     * A change of a class, a state or the theme marks it for a restyle,
     * which @ref ui_document_component::restyle runs before the render
     * extraction: the cascade is computed again (@c ui::style_document),
     * and each widget whose style changed has it applied to its element
     * (its colours, opacity, border, corners, image, font and visibility),
     * and its rect set again when a change of padding moved it. Nothing is
     * applied to a widget whose style stayed the same, so what code set on
     * an element directly stays until its style changes.
     */
    struct ALPHA_API ui_document_state
    {
        /** @brief One widget, in the document's paint order. */
        struct widget_entry
        {
            std::string name;
            rendering_engine::ui::widget_kind kind{rendering_engine::ui::widget_kind::group};
            node_handle node;
            std::vector<std::string> classes;
            rendering_engine::ui::state_flags states{0};
            /** @brief The style last applied to its element. */
            rendering_engine::ui::computed_style style;
            /** @brief The rect it was last placed at, relative to the drawable. */
            rendering_engine::ui::layout_rect rect;
            /** @brief The texture its background image draws, held while it is drawn. */
            std::shared_ptr<rendering_engine::texture_asset> image;
            /** @brief The font a label is laid out in, held while it is drawn, and the path it was read from. */
            std::shared_ptr<rendering_engine::font_asset> font;
            std::string font_path;
        };

        rendering_engine::ui::document doc;
        /** @brief The document's stylesheets as loaded, by @c doc.stylesheets' index; null for one that did not. */
        std::vector<std::shared_ptr<const rendering_engine::ui::stylesheet>> stylesheets;
        /** @brief The theme sheet, last in the cascade; null for none. */
        std::shared_ptr<const rendering_engine::ui::stylesheet> theme;
        /** @brief The path the theme was read from; empty for none. */
        std::string theme_path;
        /** @brief The font of a label whose style names none (the instantiation's). */
        std::string default_font;
        std::vector<widget_entry> widgets;
        /** @brief Whether a class, state or the theme changed since the last restyle. */
        bool dirty{false};

        /** @brief The widget named @p name, or @c nullptr. */
        widget_entry* find(std::string_view name);

        /** @brief The widget whose node is @p target, or @c nullptr. */
        widget_entry* find(const node& target);

        /** @brief Adds @p name to @p entry's classes; false when it has it already. */
        bool add_class(widget_entry& entry, const std::string& name);

        /** @brief Removes @p name from @p entry's classes; false when it lacks it. */
        bool remove_class(widget_entry& entry, std::string_view name);

        /** @brief Sets (@p on) or clears @p state on @p entry. */
        void set_state(widget_entry& entry, rendering_engine::ui::state_flags state, bool on);

        /**
         * @brief Swaps the theme sheet for @p sheet, read from @p path;
         *        null (and an empty path) for none.
         */
        void set_theme(std::shared_ptr<const rendering_engine::ui::stylesheet> sheet, std::string path);

        /** @brief Each widget's computed style from the cascade as it is now, in paint order. */
        std::vector<rendering_engine::ui::computed_style> compute() const;

        /**
         * @brief Computes the cascade again and applies the styles that
         *        changed to the widgets' elements, loading fonts and images
         *        through @p services (none: the styles are only recorded).
         */
        void restyle(const engine_services* services);
    };

    /**
     * @brief Applies @p style to the element of @p entry's node (a panel's
     *        fill, image, border, corners and opacity; a label's colour,
     *        font and size; either's visibility), loading its image and
     *        font through @p services, and records it as the entry's style.
     */
    ALPHA_API void apply_ui_style(ui_document_state::widget_entry& entry,
                                  const rendering_engine::ui::computed_style& style,
                                  const std::string& default_font,
                                  const engine_services* services);

    /**
     * @brief Reads the stylesheet @p path (a @c .uistyle asset) through the VFS.
     * @return The sheet, or null with @p error saying why.
     */
    ALPHA_API std::shared_ptr<const rendering_engine::ui::stylesheet> load_ui_stylesheet(const std::string& path,
                                                                                         std::string& error);

    /**
     * @brief Keeps the UI documents instantiated under its node
     *        (@c runtime::instantiate_ui), each a @ref ui_document_state,
     *        and restyles them before the render extraction
     *        (@c runtime::extract_render_proxies calls @ref restyle).
     *        Move-only and built in code: a clone of the node leaves it off.
     */
    struct ALPHA_API ui_document_component
    {
        std::vector<std::shared_ptr<ui_document_state>> documents;

        /** @brief Restyles each document marked for it, through @p owner's engine services. */
        void restyle(node& owner);

        /** @brief The document holding a widget whose node is @p target, or @c nullptr. */
        ui_document_state* document_of(const node& target) const;
    };

    /**
     * @brief The document a widget's node @p target belongs to, found among
     *        the @ref ui_document_component s of its scene; @c nullptr for a
     *        widget of no document.
     */
    ALPHA_API ui_document_state* find_ui_document(node& target);
} // namespace runtime
