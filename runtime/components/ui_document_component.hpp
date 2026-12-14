// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_document_component.hpp
 * @brief The live UI tree of the documents instantiated under a node: each
 *        widget's classes, states and computed style, restyled and laid out
 *        again before the render extraction.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/stylesheet.hpp>
#include <rendering_engine/ui/ui_animation.hpp>
#include <rendering_engine/ui/widget_transform.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <rendering_engine/ui_proxy.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/ui_events.hpp>

namespace core
{
    struct event_bus;
}

namespace assets
{
    struct icon_atlas;
}

namespace core
{
    enum class key_code;
}

namespace rendering_engine
{
    struct font_asset;
    struct texture_asset;
} // namespace rendering_engine

namespace rendering_engine::ui
{
    struct mask_alpha;
    struct text_edit;
    class style_transitions;
} // namespace rendering_engine::ui

namespace runtime
{
    struct engine_services;
    struct node;
    class ui_view_model;

    /** @brief What happened to a widget of a UI document. */
    enum class ui_event_type
    {
        /** @brief A button or toggle was clicked, by the pointer or from code. */
        click,
        /** @brief A toggle's, slider's, progress bar's or tab view's value changed. */
        value_changed,
        /**
         * @brief A list view's row (the event's @c widget, @c "<list>/row_<n>")
         *        shows another item (its @c value): its widgets are the
         *        handler's to fill for it.
         */
        bind,
        /** @brief A text field's text changed, by typing, a paste, a cut, an undo or code. */
        text_changed,
        /** @brief Enter was pressed in a focused text field. */
        submit,
    };

    /**
     * @brief The name scripts give @p type: @c "click", @c "value_changed",
     *        @c "bind", @c "text_changed" or @c "submit".
     */
    ALPHA_API std::string_view ui_event_name(ui_event_type type);

    /** @brief The type @ref ui_event_name names @p name (also @c "change"), or nothing. */
    ALPHA_API std::optional<ui_event_type> ui_event_from_name(std::string_view name);

    /** @brief An event of a widget of a UI document, as its handlers get it. */
    struct ui_event
    {
        ui_event_type type{ui_event_type::click};
        /** @brief The widget's name in its document. */
        std::string widget;
        /** @brief The widget's node. */
        node_handle node;
        /** @brief The widget's value after the event. */
        float value{0.0f};
        /** @brief A text field's text after the event, as UTF-8; empty for another widget. */
        std::string text;
    };

    /**
     * @brief A @ref ui_event on the engine's event bus, which every widget's
     *        event is emitted as after its C++ handlers ran: how scripts hear
     *        them (Lua's @c widget:on).
     */
    struct ui_widget_event
    {
        ui_event event;
    };

    /**
     * @brief Where a document draws in place of the screen: a world
     *        panel's canvas (@c rendering_engine::ui_canvas), which it is
     *        laid out in as a screen document is in the drawable.
     */
    struct ui_canvas_target
    {
        /** @brief The canvas its widgets' elements draw into. */
        rendering_engine::ui_canvas_handle canvas{};
        /** @brief The canvas's size in pixels. */
        core::math::vec2 size{1.0f, 1.0f};
        /** @brief The pixels a point of its styles takes. */
        float scale{1.0f};
    };

    /**
     * @brief Where a document anchored to a point of the world stands
     *        (runtime/components/ui_anchor_component.hpp): laid out in a box
     *        of its own and carried onto the screen by a map, at an opacity.
     */
    struct ui_anchor_target
    {
        /** @brief The box it is laid out in, in points. */
        core::math::vec2 box{200.0f, 60.0f};
        /** @brief The map from the box's pixels to the screen's. */
        rendering_engine::ui::affine_2d map{};
        /** @brief What everything it draws is multiplied by, in [0, 1]. */
        float opacity{1.0f};
        /** @brief Whether it shows; the screen's pointer and focus pass a hidden one by. */
        bool shown{true};
    };

    /**
     * @brief One instantiated UI document as it lives on: the document, the
     *        stylesheets it cascades and each widget's classes, states and
     *        computed style.
     *
     * A change of a class, a state or the theme marks it for a restyle,
     * which @ref ui_document_component::restyle runs before the render
     * extraction: the cascade is computed again (@c ui::style_document),
     * and each widget whose style changed has it applied to its element
     * (its colours, opacity, border, corners, image, font and visibility).
     * The document is then laid out again (@c ui::place_document, its flex
     * and grid containers on Yoga) whenever its styles, the drawable's size,
     * the UI's scale (the display's times @c ui.scale), the display's safe
     * area or a label's text changed, a label's text measured at the width
     * it is given, and each widget whose rect moved is placed there, a
     * label in flow wrapping its text to its box. Nothing is applied to a
     * widget whose style and rect stayed the same, so what code set on an
     * element directly stays until they change.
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
            /** @brief The style last applied to its element: its target, with its transitions' values in flight. */
            rendering_engine::ui::computed_style style;
            /** @brief The style the cascade gave it last, which its transitions ease towards. */
            rendering_engine::ui::computed_style target;
            /** @brief Its style's transitions in flight (rendering_engine/ui/transitions.hpp); null until one starts.
             */
            std::shared_ptr<rendering_engine::ui::style_transitions> transitions;
            /** @brief The rect it was last placed at, relative to the drawable. */
            rendering_engine::ui::layout_rect rect;
            /** @brief The texture its background image draws, held while it is drawn. */
            std::shared_ptr<rendering_engine::texture_asset> image;
            /** @brief The image its mask takes its alpha from, held while it is drawn, its CPU copy and its path. */
            std::shared_ptr<rendering_engine::texture_asset> mask_image;
            std::shared_ptr<const rendering_engine::ui::mask_alpha> mask_alpha;
            std::string mask_path;
            /** @brief The font a label is laid out in, held while it is drawn, and the path it was read from. */
            std::shared_ptr<rendering_engine::font_asset> font;
            std::string font_path;
            /** @brief A rich label's bold, italic and bold italic font paths, as last applied. */
            std::string styled_fonts;
            /** @brief A rich label's icon atlas, held while drawn, and the path it was read from. */
            std::shared_ptr<const assets::icon_atlas> icons;
            std::string icon_atlas_path;
            /** @brief The scale its style was applied at, in pixels per point. */
            float scale{1.0f};
            /** @brief How much the transforms on it and above it scale a label's text. */
            float text_scale{1.0f};
            /** @brief A label's content revision at the last layout. */
            std::uint64_t content_revision{0};
            /** @brief Index of its parent in @ref ui_document_state::widgets, or @c npos for a top-level one. */
            std::size_t parent{static_cast<std::size_t>(-1)};
            /** @brief A scroll or list view's scroll offset and inertia, in points. */
            rendering_engine::ui::scroll_motion scroll;
            /** @brief A list view's item each row shows, by row; -1 for none. */
            std::vector<int> rows;
            /** @brief Whether a dropdown shows its options. */
            bool open{false};
            /** @brief Whether the widget has a tooltip part. */
            bool has_tooltip{false};
            /** @brief Whether it belongs to a list view's row that shows no item, so its bindings wait. */
            bool scope_unbound{false};
            /** @brief Whether the cascade styled it once: a style it is given later may start transitions. */
            bool styled{false};
            /** @brief A text field's text and editing state (rendering_engine/ui/text_edit.hpp). */
            std::shared_ptr<rendering_engine::ui::text_edit> edit;
            /** @brief How far a text field's text is scrolled left to keep the caret in view, in pixels. */
            float text_scroll{0.0f};
            /** @brief Where a text field's caret is drawn from the field's left edge, in pixels. */
            float caret_x{0.0f};
            /** @brief Seconds since a focused text field's caret last blinked on. */
            float blink{0.0f};
            /** @brief The listeners of its input events (runtime/ui_events.hpp), called in the order they were added.
             */
            std::vector<ui_input_listener> listeners;
            /** @brief The C++ handlers of its events, called in the order they were added. */
            std::vector<std::pair<ui_event_type, std::function<void(const ui_event&)>>> handlers;
            /** @brief What its document's view model drives (runtime/ui_binding.hpp), from its @c bind entries. */
            std::vector<rendering_engine::ui::widget_binding> bindings;
            /** @brief A bit per binding whose failure was logged, so each is logged once. */
            std::uint64_t binding_reported{0};
            /**
             * @brief The path of the collection element a row's widget binds
             *        relative to, with its trailing dot (@c "items.3."); empty
             *        outside a row.
             */
            std::string scope;
        };

        /**
         * @brief A container whose rows an @c items binding builds, one per
         *        element of a collection, from its first child.
         */
        struct row_list
        {
            /** @brief The widget with the binding. */
            std::string owner;
            /** @brief The widget the rows are children of: the owner, or a scroll view's content. */
            std::string container;
            /** @brief The rows' template, out of the document. */
            rendering_engine::ui::widget row_template;
            /** @brief Each row's key, in the order the rows stand. */
            std::vector<std::string> keys;
        };

        rendering_engine::ui::document doc;
        /** @brief The document's stylesheets as loaded, by @c doc.stylesheets' index; null for one that did not. */
        std::vector<std::shared_ptr<const rendering_engine::ui::stylesheet>> stylesheets;
        /** @brief The theme sheet, last in the cascade; null for none. */
        std::shared_ptr<const rendering_engine::ui::stylesheet> theme;
        /** @brief Each mask image's alpha, decoded once by @ref mask_alpha_of, by its path. */
        std::map<std::string, std::shared_ptr<const rendering_engine::ui::mask_alpha>, std::less<>> mask_alphas;
        /** @brief The path the theme was read from; empty for none. */
        std::string theme_path;
        /** @brief The font of a label whose style names none (the instantiation's). */
        std::string default_font;
        std::vector<widget_entry> widgets;
        /** @brief The bus its widgets' events are emitted on (for scripts); none in a scene of no engine. */
        core::event_bus* events{nullptr};
        /** @brief Whether a class, state or the theme changed since the last restyle. */
        bool dirty{false};
        /** @brief Whether it was laid out against @ref context at least once. */
        bool laid_out{false};
        /** @brief Whether the document is going away (a screen popped): the pointer passes it by. */
        bool closed{false};
        /** @brief Whether a widget's transition was in flight at the last tick, so the restyle shows its next step. */
        bool animating{false};
        /** @brief What it was last laid out against (its measure left empty). */
        rendering_engine::ui::layout_context context;
        /**
         * @brief The world panel's canvas it draws into and is laid out in;
         *        none for the screen. The screen's pointer and focus pass a
         *        document with one by.
         */
        std::optional<ui_canvas_target> canvas;
        /**
         * @brief The point of the world it follows on the screen; none for a
         *        document laid out in the drawable. Set each frame by its
         *        @c ui_anchor_component before the restyle.
         */
        std::optional<ui_anchor_target> anchor;
        /** @brief The anchor's map it was last laid out with. */
        rendering_engine::ui::affine_2d anchor_map{};
        /** @brief What logs name the document by: the path it was read from, or empty. */
        std::string source;
        /** @brief The view model its widgets' bindings read and write (runtime/ui_binding.hpp); null for none. */
        std::shared_ptr<ui_view_model> model;
        /** @brief The model's revision the bindings were last applied at; 0 for never. */
        std::uint64_t model_revision{0};
        /** @brief Whether the bindings are being applied, so a widget's change is not written back. */
        bool applying_bindings{false};
        /** @brief A play of one of its animations, playing or holding its last frame until it is stopped. */
        struct animation_play
        {
            std::shared_ptr<const rendering_engine::ui::ui_animation> animation;
            rendering_engine::ui::ui_animation_playhead playhead;
            /** @brief Called with each event its time passes. */
            std::function<void(const std::string&)> on_event;
            /** @brief Called once it reaches its end (never for a loop). */
            std::function<void()> on_finished;
        };
        /** @brief Its animations, the document's and those loaded since (@ref add_animations), by name. */
        std::vector<std::shared_ptr<const rendering_engine::ui::ui_animation>> animations;
        /** @brief Its animations' plays, the later's values over the earlier's. */
        std::vector<animation_play> plays;

        /** @brief The containers whose rows a collection builds (runtime/ui_binding.hpp). */
        std::vector<row_list> row_lists;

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

        /** @brief @p entry's value: a toggle's 0 or 1, a slider's, a progress bar's; 0 for another kind. */
        float value(const widget_entry& entry) const;

        /**
         * @brief Sets @p entry's value as its kind holds it (rendering_engine/ui/widgets.hpp),
         *        places its value's parts for it, selects a toggle that is on,
         *        and emits @ref ui_event_type::value_changed when it changed.
         * @return Whether it changed.
         */
        bool set_value(widget_entry& entry, float value);

        /**
         * @brief Clicks @p entry as the pointer does: a toggle flips its
         *        value, a dropdown opens or closes, a dropdown's option
         *        selects itself and closes it, a tab view's tab selects its
         *        page, and a button, toggle or dialog (its scrim) emits
         *        @ref ui_event_type::click. A disabled widget does nothing.
         */
        void click(widget_entry& entry);

        /** @brief Calls @p entry's handlers of @p type, then emits the event on @ref events. */
        void emit(widget_entry& entry, ui_event_type type);

        /** @brief Emits @p type as @p widget's, with @p value, to @p entry's handlers and on @ref events. */
        void emit(widget_entry& entry, ui_event_type type, const std::string& widget, float value);

        /**
         * @brief Opens (@p open) or closes the dropdown or dialog @p entry: a
         *        dropdown shows or hides its options (and is @c :selected
         *        while open), a dialog takes the value 1 or 0.
         */
        void set_open(widget_entry& entry, bool open);

        /** @brief Closes every open dropdown but the one whose node is @p keep. */
        void close_dropdowns(const node_handle& keep = {});

        /** @brief A text field's text as UTF-8; empty for another widget. */
        std::string text(const widget_entry& entry) const;

        /**
         * @brief Replaces a text field's text with @p utf8 (cut to its
         *        @c max_length), the caret at its end, and emits
         *        @c text_changed when it changed; false for another widget.
         */
        bool set_text(widget_entry& entry, std::string_view utf8);

        /**
         * @brief Gives a text field the keyboard (@p focused) or takes it:
         *        its @c :focus state and its caret, which blinks while it
         *        has it; a field losing it drops its composition.
         */
        void set_focused(widget_entry& entry, bool focused);

        /** @brief Types @p utf8 at a text field's caret, in place of its selection; whether the text changed. */
        bool type_text(widget_entry& entry, std::string_view utf8);

        /** @brief Shows @p utf8 as an input method's composition at a text field's caret, its cursor at @p cursor. */
        void compose_text(widget_entry& entry, std::string_view utf8, int cursor);

        /**
         * @brief Edits a focused text field by the key @p key: Backspace and
         *        Delete, the arrows, Home and End (with @p shift extending
         *        the selection), Enter (@c submit), and with @p command
         *        (Ctrl, or Cmd on macOS) A, C, X, V, Z and Y (or Shift+Z),
         *        through the clipboard (core/clipboard.hpp).
         * @return Whether the key was the field's.
         */
        bool edit_key(widget_entry& entry, core::key_code key, bool command, bool shift);

        /**
         * @brief Puts a text field's caret at the character boundary nearest
         *        @p x, in drawable pixels, extending the selection with
         *        @p extend.
         */
        void place_caret_at(widget_entry& entry, float x, bool extend);

        /**
         * @brief Places a text field's parts by its editing state: the text
         *        (or the placeholder, classing the field @c empty), the
         *        selection, the composition's underline and the caret,
         *        scrolling the text to keep the caret in view.
         */
        void place_text_field(widget_entry& entry);

        /** @brief Shows or hides @p entry's tooltip part, when it has one. */
        void show_tooltip(widget_entry& entry, bool shown);

        /** @brief Scrolls the scroll or list view @p entry to @p offset points, held to its range, stopping it. */
        void scroll_to(widget_entry& entry, float offset);

        /** @brief Scrolls the scroll or list view @p entry by @p delta points, held to its range. */
        void scroll_by(widget_entry& entry, float delta);

        /** @brief Gives the list view @p entry @p items items, binding its rows again. */
        void set_items(widget_entry& entry, int items);

        /** @brief How far the scroll or list view @p entry can scroll: its content's height and its viewport's, in
         * points. */
        std::pair<float, float> scroll_extent(const widget_entry& entry);

        /**
         * @brief Moves the scroll and list views by their inertia over
         *        @p seconds (but @p held, which the pointer drags), places
         *        their content and scroll bars, and binds each list row
         *        that shows another item, blinks the caret of a focused
         *        text field and moves the style transitions on.
         */
        void tick(float seconds, const node_handle& held = {});

        /** @brief Moves every widget's style transitions on by @p seconds of real time (run by @ref tick). */
        void advance_transitions(float seconds);

        /** @brief Adds @p added to its animations, each in place of one of the same name. */
        void add_animations(std::vector<rendering_engine::ui::ui_animation> added);

        /** @brief The animation named @p name, or null. */
        std::shared_ptr<const rendering_engine::ui::ui_animation> find_animation(std::string_view name) const;

        /**
         * @brief Plays the animation @p name from its start (its end in
         *        reverse), in place of a play of it already running, on real
         *        time, @p on_event called with each event its time passes and
         *        @p on_finished once it reaches its end; with reduced motion
         *        on (@ref ui_reduced_motion) it goes to its end at once.
         * @return false for an animation the document lacks.
         */
        bool play(std::string_view name,
                  const rendering_engine::ui::ui_play_options& options = {},
                  std::function<void(const std::string&)> on_event = {},
                  std::function<void()> on_finished = {});

        /** @brief Stops the animation @p name, its widgets taking their styles back; false when it was not playing. */
        bool stop(std::string_view name);

        /** @brief Whether the animation @p name is playing (not holding its end). */
        bool is_playing(std::string_view name) const;

        /** @brief Moves every play on by @p seconds of real time, calling its handlers (run by @ref tick). */
        void advance_animations(float seconds);

        /**
         * @brief Swaps the theme sheet for @p sheet, read from @p path;
         *        null (and an empty path) for none.
         */
        void set_theme(std::shared_ptr<const rendering_engine::ui::stylesheet> sheet, std::string path);

        /**
         * @brief The alpha of the mask image at @p path, which every widget cut to it shares: decoded through
         *        the VFS the first time a widget asks for it and kept while the document lives; null for an
         *        image that could not be read, which a hit test then takes by its rect alone.
         */
        std::shared_ptr<const rendering_engine::ui::mask_alpha> mask_alpha_of(const std::string& path);

        /**
         * @brief Binds the document to @p view_model (null: none), applying
         *        its bindings before the next layout.
         */
        void set_view_model(std::shared_ptr<ui_view_model> view_model);

        /**
         * @brief Applies every binding again from the view model when it
         *        notified since the last time (@p force: always): a widget's
         *        text, value, visibility, disabled state and classes, a text
         *        key through @p services' localization. A path the model
         *        lacks, or a value of the wrong kind, is logged once per
         *        binding. Run by @ref restyle, before the layout.
         */
        void update_bindings(const engine_services* services, bool force = false);

        /**
         * @brief Takes the template row (the first child) out of each
         *        container whose rows an @c items binding builds, into
         *        @ref row_lists; run on the expanded document before its
         *        widgets are built.
         */
        void take_row_templates();

        /** @brief @p binding's path as @p entry reads it: in its row's element, or the root's for one led by @c /. */
        static std::string bound_path(const widget_entry& entry, const rendering_engine::ui::widget_binding& binding);

        /**
         * @brief Writes @p entry's change back through its two-way bindings:
         *        its @p value on @c value_changed (a flag where the model
         *        holds one), its @p text on @c text_changed.
         */
        void write_back(widget_entry& entry, ui_event_type type, float value, const std::string& text);

        /** @brief Each widget's computed style from the cascade as it is now, in paint order. */
        std::vector<rendering_engine::ui::computed_style> compute() const;

        /**
         * @brief Computes the cascade again when it is marked, applies the
         *        styles that changed to the widgets' elements, loading fonts
         *        and images through @p services (none: the styles are only
         *        recorded), and lays the document out again when that or
         *        what it is laid out against changed (@p force: always).
         */
        void restyle(const engine_services* services, bool force = false);

        /**
         * @brief What the document is laid out against through @p services:
         *        the window's drawable, its display scale times
         *        @c ui.scale, and its safe area with @c ui.safe_area_margin;
         *        the defaults without a window.
         */
        static rendering_engine::ui::layout_context context_of(const engine_services* services);

        /**
         * @brief What this document is laid out against: its @ref canvas's
         *        size and scale, with no safe area, where it has one; its
         *        @ref anchor's box at the screen's scale, with no safe area,
         *        where it has one; and @ref context_of otherwise.
         */
        rendering_engine::ui::layout_context layout_of(const engine_services* services) const;
    };

    /**
     * @brief Turns reduced motion on or off for every UI document of the
     *        process: on, each transition and each play goes to its end at
     *        once, as a player who asks for less motion wants.
     */
    ALPHA_API void set_ui_reduced_motion(bool reduced);

    /** @brief Whether reduced motion is on (@ref set_ui_reduced_motion). */
    ALPHA_API bool ui_reduced_motion() noexcept;

    /**
     * @brief Applies @p style to the element of @p entry's node (a panel's
     *        fill, image, border, corners and opacity; a label's colour,
     *        font and size; either's visibility), its lengths in points
     *        drawn @p scale pixels each, loading its image and font through
     *        @p services, and records it as the entry's style.
     */
    ALPHA_API void apply_ui_style(ui_document_state::widget_entry& entry,
                                  const rendering_engine::ui::computed_style& style,
                                  const std::string& default_font,
                                  const engine_services* services,
                                  float scale = 1.0f);

    /**
     * @brief Reads the stylesheet @p path (a @c .uistyle asset) through the VFS.
     * @return The sheet, or null with @p error saying why.
     */
    /**
     * @brief The prompt resolver a rich label names its @c [action=...]
     *        icons by: player 0's prompt for the action, through
     *        @p services' input (@c core::input::prompt); none without one.
     */
    ALPHA_API std::function<std::string(std::string_view)> ui_prompts(const engine_services* services);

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
