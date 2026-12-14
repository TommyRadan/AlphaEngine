// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ui"

#include <runtime/components/ui_document_component.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

#include <assets/color.hpp>
#include <assets/icon_atlas.hpp>
#include <assets/image.hpp>
#include <assets/text_shaping.hpp>
#include <core/clipboard.hpp>
#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/input.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <platform/window.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <rendering_engine/ui/label.hpp>
#include <rendering_engine/ui/mask.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/text_edit.hpp>
#include <rendering_engine/ui/transitions.hpp>
#include <rendering_engine/ui/widget_transform.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/localization.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/ui_binding.hpp>
#include <runtime/ui_instance.hpp>

namespace runtime
{
    namespace
    {
        namespace ui = rendering_engine::ui;

        assets::color faded(assets::color color, float opacity)
        {
            const float alpha = static_cast<float>(color.a) * std::clamp(opacity, 0.0f, 1.0f);
            color.a = static_cast<std::uint8_t>(std::lround(alpha));
            return color;
        }

        std::shared_ptr<rendering_engine::texture_asset>
        load_image(const std::string& path, const engine_services* services, const std::string& widget)
        {
            if (services == nullptr || services->assets == nullptr)
            {
                return nullptr;
            }
            try
            {
                // Linear, so the bytes reach the UI pass as they were authored (see ui::panel::set_image).
                return services->assets->load_texture(core::os::utf8_path(path), assets::color_space::linear);
            }
            catch (const std::exception& error)
            {
                LOG_WRN(
                    "widget '%s': background image '%s' did not load: %s", widget.c_str(), path.c_str(), error.what());
                return nullptr;
            }
        }

        void apply_to_panel(ui_document_state::widget_entry& entry,
                            ui::panel& panel,
                            const ui::computed_style& style,
                            const engine_services* services,
                            float scale)
        {
            const float opacity = style.effective_opacity;
            std::shared_ptr<rendering_engine::texture_asset> image;
            if (!style.background_image.empty())
            {
                image = entry.image != nullptr && entry.style.background_image == style.background_image
                            ? entry.image
                            : load_image(style.background_image, services, entry.name);
            }
            if (image != nullptr)
            {
                if (entry.image != image)
                {
                    panel.set_texture(image->texture);
                }
                // The slice's borders are image pixels in the texture and points on the panel.
                const ui::box_sides& slice = style.background_slice;
                panel.set_slice(
                    ui::box_sides{slice.top * scale, slice.right * scale, slice.bottom * scale, slice.left * scale},
                    core::math::vec2{static_cast<float>(image->width), static_cast<float>(image->height)} * scale);
                panel.set_background(style.background_color
                                         ? std::optional<assets::color>{faded(*style.background_color, opacity)}
                                         : std::nullopt);
                panel.set_color(faded(style.background_tint, opacity));
            }
            else
            {
                if (entry.image != nullptr)
                {
                    panel.set_texture(rendering_engine::gpu::texture{});
                }
                if (style.background_gradient)
                {
                    // The gradient is the fill, over the background colour when the style gives one too.
                    panel.set_background(style.background_color
                                             ? std::optional<assets::color>{faded(*style.background_color, opacity)}
                                             : std::nullopt);
                    panel.set_color(faded(assets::color{255, 255, 255, 255}, opacity));
                }
                else
                {
                    panel.set_background(std::nullopt);
                    panel.set_color(faded(style.background_color.value_or(assets::color{255, 255, 255, 255}), opacity));
                }
            }
            panel.set_background_gradient(image == nullptr ? style.background_gradient : std::nullopt);
            entry.image = std::move(image);
            panel.set_corner_radius(style.border_radius * scale);
            panel.set_border_gradient(style.border_gradient);
            panel.set_shape(style.shape);
            panel.set_backdrop_blur(style.backdrop_blur * scale);
            std::vector<ui::style_shadow> shadows = style.box_shadows;
            for (ui::style_shadow& shadow : shadows)
            {
                shadow.offset_x *= scale;
                shadow.offset_y *= scale;
                shadow.blur *= scale;
                shadow.spread *= scale;
                shadow.color = faded(shadow.color, opacity);
            }
            panel.set_box_shadows(std::move(shadows));
            panel.set_border(style.border_width * scale,
                             faded(style.border_gradient ? assets::color{255, 255, 255, 255}
                                                         : style.border_color.value_or(style.color),
                                   opacity));
        }

        // A font of a rich label's bold or italic runs, or null for none (or one that did not load).
        std::shared_ptr<rendering_engine::font_asset>
        load_styled_font(const std::string& path, const engine_services* services, const std::string& widget)
        {
            if (path.empty() || services == nullptr || services->assets == nullptr)
            {
                return nullptr;
            }
            try
            {
                return services->assets->load_font(core::os::utf8_path(path));
            }
            catch (const std::exception& error)
            {
                LOG_WRN("label '%s': font '%s' did not load: %s", widget.c_str(), path.c_str(), error.what());
                return nullptr;
            }
        }

        // Gives a rich label the faces of its bold and italic runs and the icon atlas its style names, loading
        // what changed.
        void apply_rich_style(ui_document_state::widget_entry& entry,
                              ui::label& label,
                              const ui::computed_style& style,
                              const engine_services* services)
        {
            const std::string fonts = style.font_bold + "\n" + style.font_italic + "\n" + style.font_bold_italic;
            if (fonts != entry.styled_fonts)
            {
                entry.styled_fonts = fonts;
                label.set_styled_fonts(load_styled_font(style.font_bold, services, entry.name),
                                       load_styled_font(style.font_italic, services, entry.name),
                                       load_styled_font(style.font_bold_italic, services, entry.name));
            }
            if (style.icon_atlas == entry.icon_atlas_path)
            {
                return;
            }
            entry.icon_atlas_path = style.icon_atlas;
            std::shared_ptr<const assets::icon_atlas> atlas;
            std::shared_ptr<rendering_engine::texture_asset> texture;
            if (!style.icon_atlas.empty())
            {
                std::string text;
                std::string error;
                if (!core::default_vfs().read_text_file(core::os::utf8_path(style.icon_atlas), text, &error))
                {
                    LOG_WRN("label '%s': icon atlas '%s' could not be read: %s",
                            entry.name.c_str(),
                            style.icon_atlas.c_str(),
                            error.c_str());
                }
                else if (std::optional<assets::icon_atlas> parsed = assets::parse_icon_atlas(text, error))
                {
                    texture = load_image(parsed->texture, services, entry.name);
                    atlas = std::make_shared<const assets::icon_atlas>(std::move(*parsed));
                }
                else
                {
                    LOG_WRN("label '%s': '%s' is no icon atlas: %s",
                            entry.name.c_str(),
                            style.icon_atlas.c_str(),
                            error.c_str());
                }
            }
            entry.icons = atlas;
            label.set_icons(std::move(atlas), std::move(texture));
        }

        void apply_to_label(ui_document_state::widget_entry& entry,
                            ui::label& label,
                            const ui::computed_style& style,
                            const std::string& default_font,
                            const engine_services* services,
                            float scale)
        {
            label.set_color(faded(style.color, style.effective_opacity));
            label.set_text_gradient(style.text_gradient);
            // The shadows and the outline in pixels, at the text's scale; their opacity is the text colour's.
            const float text_pixels = scale * entry.text_scale;
            std::vector<ui::style_shadow> text_shadows = style.text_shadows;
            for (ui::style_shadow& shadow : text_shadows)
            {
                shadow.offset_x *= text_pixels;
                shadow.offset_y *= text_pixels;
                shadow.blur *= text_pixels;
            }
            label.set_text_shadows(std::move(text_shadows));
            label.set_text_outline(style.text_outline_width * text_pixels, style.text_outline_color);
            label.set_font_size(style.font_size * scale * entry.text_scale);
            label.set_point_scale(scale * entry.text_scale);
            if (label.is_rich())
            {
                apply_rich_style(entry, label, style, services);
            }
            const std::string& path = style.font.empty() ? default_font : style.font;
            if (path.empty() || path == entry.font_path || services == nullptr || services->assets == nullptr)
            {
                return;
            }
            try
            {
                std::shared_ptr<rendering_engine::font_asset> font =
                    services->assets->load_font(core::os::utf8_path(path));
                if (font != nullptr)
                {
                    label.set_font(font);
                    entry.font = std::move(font);
                    entry.font_path = path;
                }
            }
            catch (const std::exception& error)
            {
                LOG_WRN("label '%s': font '%s' did not load: %s", entry.name.c_str(), path.c_str(), error.what());
            }
        }

        // Makes the widget named @p name and everything below it paint over every UI element there is now, in
        // their own order: an open dropdown's options, an open dialog and a tooltip shown go on top.
        void raise_subtree(ui_document_state& document, const std::string& name)
        {
            const auto first =
                std::find_if(document.widgets.begin(),
                             document.widgets.end(),
                             [&name](const ui_document_state::widget_entry& entry) { return entry.name == name; });
            if (first == document.widgets.end())
            {
                return;
            }
            const auto root = static_cast<std::size_t>(first - document.widgets.begin());
            for (std::size_t index = root; index < document.widgets.size(); ++index)
            {
                // The subtree is the run of widgets after its root whose parents lead back to it.
                std::size_t above = index;
                while (above != root && above != static_cast<std::size_t>(-1) && above < document.widgets.size())
                {
                    above = document.widgets[above].parent;
                }
                if (above != root)
                {
                    break;
                }
                node* target = document.widgets[index].node.get();
                if (auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr)
                {
                    component->raise();
                }
            }
        }

        // Cuts @p element to @p mask, or to none: the mask image's texture loaded once per widget and path, and its
        // alpha decoded once per path for the whole document (ui_document_state::mask_alpha_of).
        void apply_mask(ui_document_state& state,
                        ui_document_state::widget_entry& entry,
                        ui::element& element,
                        const std::optional<ui::placed_mask>& mask,
                        const engine_services* services)
        {
            if (!mask)
            {
                element.clear_mask();
                entry.mask_image.reset();
                entry.mask_alpha.reset();
                entry.mask_path.clear();
                return;
            }
            if (mask->image != entry.mask_path)
            {
                entry.mask_path = mask->image;
                entry.mask_image = mask->image.empty() ? nullptr : load_image(mask->image, services, entry.name);
                entry.mask_alpha = mask->image.empty() ? nullptr : state.mask_alpha_of(mask->image);
            }
            ui::element_mask applied;
            applied.rect = mask->rect;
            applied.radius = mask->radius;
            applied.image = entry.mask_image != nullptr ? entry.mask_image->texture : rendering_engine::gpu::texture{};
            applied.alpha = entry.mask_alpha;
            element.set_mask(applied);
        }

        bool same_map(const ui::affine_2d& left, const ui::affine_2d& right)
        {
            return left.a == right.a && left.b == right.b && left.c == right.c && left.d == right.d &&
                   left.tx == right.tx && left.ty == right.ty;
        }

        // Every element of an anchored @p document drawn at its anchor's opacity, none while it is hidden.
        void apply_anchor_opacity(ui_document_state& document)
        {
            const float opacity = document.anchor->shown ? document.anchor->opacity : 0.0f;
            for (const ui_document_state::widget_entry& entry : document.widgets)
            {
                node* target = entry.node.get();
                auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
                if (ui::element* element = component != nullptr ? component->get() : nullptr)
                {
                    element->set_opacity(opacity);
                }
            }
        }

        void place_element(ui::element& element, const ui::placed_widget& placed)
        {
            if (auto* panel = dynamic_cast<ui::panel*>(&element))
            {
                panel->set_rect(placed.rect);
            }
            else if (auto* label = dynamic_cast<ui::label*>(&element))
            {
                // A label given a width, by a layout or its style, wraps its text to it.
                const bool sized = placed.in_flow || placed.style.width.kind == ui::style_length::unit::points ||
                                   placed.style.width.kind == ui::style_length::unit::percent;
                label->set_wrap_width(placed.style.text_wrap && sized ? placed.rect.size.x : 0.0f);
                // A line that does not wrap and does not fit ends in an ellipsis, where its style asks for one.
                label->set_ellipsis_width(
                    placed.style.text_ellipsis && !placed.style.text_wrap && sized ? placed.rect.size.x : 0.0f);
                label->set_anchor(placed.rect.anchor_min);
                label->set_pivot(placed.rect.pivot);
                label->set_position(placed.rect.position);
                label->set_rotation(placed.rect.rotation);
            }
            if (placed.clip)
            {
                element.set_clip(*placed.clip);
            }
        }
    } // namespace

    namespace
    {
        // The process's reduced-motion hook, which a game's accessibility setting sets.
        std::atomic<bool> reduced_motion{false};
    } // namespace

    void set_ui_reduced_motion(bool reduced)
    {
        reduced_motion.store(reduced, std::memory_order_relaxed);
    }

    bool ui_reduced_motion() noexcept
    {
        return reduced_motion.load(std::memory_order_relaxed);
    }

    std::string_view ui_event_name(ui_event_type type)
    {
        switch (type)
        {
        case ui_event_type::click:
            return "click";
        case ui_event_type::value_changed:
            return "value_changed";
        case ui_event_type::bind:
            return "bind";
        case ui_event_type::text_changed:
            return "text_changed";
        case ui_event_type::submit:
            return "submit";
        }
        return "click";
    }

    std::optional<ui_event_type> ui_event_from_name(std::string_view name)
    {
        if (name == "click")
        {
            return ui_event_type::click;
        }
        if (name == "value_changed" || name == "change")
        {
            return ui_event_type::value_changed;
        }
        if (name == "bind")
        {
            return ui_event_type::bind;
        }
        if (name == "text_changed")
        {
            return ui_event_type::text_changed;
        }
        if (name == "submit")
        {
            return ui_event_type::submit;
        }
        return std::nullopt;
    }

    namespace
    {
        constexpr int unbound_row = -2;

        // Places @p entry's content, scroll bar and, for a list, its rows for its scroll offset, binding each row
        // that shows another item; marks the document for a restyle when a part moved.
        void place_scrolled(ui_document_state& document, ui_document_state::widget_entry& entry)
        {
            ui::widget* source = ui::find_widget(document.doc, entry.name);
            if (source == nullptr)
            {
                return;
            }
            const auto [content, viewport] = document.scroll_extent(entry);
            entry.scroll.offset = ui::clamp_scroll(entry.scroll.offset, content, viewport);
            bool moved = ui::place_scroll(*source, entry.scroll.offset, content, viewport);
            if (entry.kind == ui::widget_kind::list_view)
            {
                const int slots = ui::row_slots(*source);
                entry.rows.resize(static_cast<std::size_t>(std::max(slots, 0)), unbound_row);
                const ui::row_window window =
                    ui::visible_rows(entry.scroll.offset, ui::row_height(*source), source->items.value_or(0), slots);
                // Each item keeps the row its index wraps to, so only the rows of items coming into view rebind.
                std::vector<int> wanted(entry.rows.size(), -1);
                for (int item = window.first; item < window.first + window.count; ++item)
                {
                    wanted[static_cast<std::size_t>(item % slots)] = item;
                }
                for (std::size_t slot = 0; slot < wanted.size(); ++slot)
                {
                    if (entry.rows[slot] == wanted[slot])
                    {
                        continue;
                    }
                    entry.rows[slot] = wanted[slot];
                    ui::place_row(*source, static_cast<int>(slot), wanted[slot]);
                    moved = true;
                    // The row's bindings read the item it shows now.
                    document.model_revision = 0;
                    if (wanted[slot] >= 0)
                    {
                        document.emit(entry,
                                      ui_event_type::bind,
                                      ui::part_name(entry.name, "row_" + std::to_string(slot)),
                                      static_cast<float>(wanted[slot]));
                    }
                }
            }
            if (moved)
            {
                document.dirty = true;
            }
        }
    } // namespace

    namespace
    {
        // The label of the part @p part of @p owner, or null.
        ui::label* part_label(ui_document_state& document, const std::string& owner, std::string_view part)
        {
            const ui_document_state::widget_entry* entry = document.find(ui::part_name(owner, part));
            node* target = entry != nullptr ? entry->node.get() : nullptr;
            auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
            return component != nullptr ? component->get_as<ui::label>() : nullptr;
        }

        // Sets @p property of @p target's inline style to @p value; whether it changed.
        bool set_inline_value(ui::widget& target, std::string_view property, const std::string& value)
        {
            for (ui::declaration& declaration : target.inline_style)
            {
                if (declaration.property == property)
                {
                    if (declaration.value == value)
                    {
                        return false;
                    }
                    declaration.value = value;
                    return true;
                }
            }
            target.inline_style.push_back(ui::declaration{std::string{property}, value});
            return true;
        }

        std::string points_of(float value)
        {
            std::array<char, 32> text{};
            std::snprintf(text.data(), text.size(), "%.6gpx", static_cast<double>(value));
            return std::string{text.data()};
        }

        // How long a focused text field's caret shows, then hides, in seconds.
        constexpr float caret_blink = 0.53f;
    } // namespace

    std::string ui_document_state::text(const widget_entry& entry) const
    {
        return entry.edit != nullptr ? entry.edit->utf8() : std::string{};
    }

    bool ui_document_state::set_text(widget_entry& entry, std::string_view utf8)
    {
        if (entry.edit == nullptr)
        {
            return false;
        }
        const std::string before = entry.edit->utf8();
        // Text set from code is undone as one step.
        entry.edit->select_all();
        entry.edit->composition.clear();
        entry.edit->insert(utf8);
        entry.edit->move_to_end(true, false);
        entry.blink = 0.0f;
        place_text_field(entry);
        if (entry.edit->utf8() != before)
        {
            emit(entry, ui_event_type::text_changed);
        }
        return true;
    }

    void ui_document_state::set_focused(widget_entry& entry, bool focused)
    {
        if (entry.edit == nullptr || ((entry.states & ui::widget_state::focus) != 0) == focused)
        {
            return;
        }
        set_state(entry, ui::widget_state::focus, focused);
        entry.blink = 0.0f;
        if (!focused)
        {
            entry.edit->composition.clear();
            entry.edit->set_caret(entry.edit->caret, false);
        }
        place_text_field(entry);
    }

    bool ui_document_state::type_text(widget_entry& entry, std::string_view utf8)
    {
        if (entry.edit == nullptr || (entry.states & ui::widget_state::disabled) != 0)
        {
            return false;
        }
        // Committed text ends the composition it came from.
        entry.edit->composition.clear();
        const bool changed = entry.edit->insert(utf8);
        entry.blink = 0.0f;
        place_text_field(entry);
        if (changed)
        {
            emit(entry, ui_event_type::text_changed);
        }
        return changed;
    }

    void ui_document_state::compose_text(widget_entry& entry, std::string_view utf8, int cursor)
    {
        if (entry.edit == nullptr || (entry.states & ui::widget_state::disabled) != 0)
        {
            return;
        }
        entry.edit->set_composition(utf8, static_cast<std::size_t>(std::max(cursor, 0)));
        entry.blink = 0.0f;
        place_text_field(entry);
    }

    bool ui_document_state::edit_key(widget_entry& entry, core::key_code key, bool command, bool shift)
    {
        if (entry.edit == nullptr || (entry.states & ui::widget_state::disabled) != 0)
        {
            return false;
        }
        ui::text_edit& edit = *entry.edit;
        if (!edit.composition.empty())
        {
            // The input method edits its composition with these keys.
            return true;
        }
        // The arrows move in the order the text is drawn: in a right-to-left paragraph, left moves on.
        assets::text_direction direction = assets::text_direction::left_to_right;
        assets::visual_runs(edit.text, assets::paragraph_direction::automatic, &direction);
        const int forward = direction == assets::text_direction::right_to_left ? -1 : 1;
        bool changed = false;
        switch (key)
        {
        case core::key_code::backspace:
            changed = edit.erase_back();
            break;
        case core::key_code::del:
            changed = edit.erase_forward();
            break;
        case core::key_code::left:
            edit.move(-forward, shift);
            break;
        case core::key_code::right:
            edit.move(forward, shift);
            break;
        case core::key_code::home:
            edit.move_to_end(false, shift);
            break;
        case core::key_code::end:
            edit.move_to_end(true, shift);
            break;
        case core::key_code::enter:
        case core::key_code::keypad_enter:
            emit(entry, ui_event_type::submit);
            return true;
        case core::key_code::a:
            if (!command)
            {
                return false;
            }
            edit.select_all();
            break;
        case core::key_code::c:
        case core::key_code::x:
            if (!command)
            {
                return false;
            }
            // A password is never copied out of its field.
            if (edit.has_selection() && !edit.password)
            {
                core::set_clipboard_text(key == core::key_code::x ? edit.cut() : edit.selected());
                changed = key == core::key_code::x;
            }
            break;
        case core::key_code::v:
            if (!command)
            {
                return false;
            }
            changed = edit.insert(core::clipboard_text());
            break;
        case core::key_code::z:
            if (!command)
            {
                return false;
            }
            changed = shift ? edit.redo() : edit.undo();
            break;
        case core::key_code::y:
            if (!command)
            {
                return false;
            }
            changed = edit.redo();
            break;
        default:
            return false;
        }
        entry.blink = 0.0f;
        place_text_field(entry);
        if (changed)
        {
            emit(entry, ui_event_type::text_changed);
        }
        return true;
    }

    void ui_document_state::place_caret_at(widget_entry& entry, float x, bool extend)
    {
        if (entry.edit == nullptr)
        {
            return;
        }
        ui::text_edit& edit = *entry.edit;
        const ui::label* label = part_label(*this, entry.name, "text");
        const std::u32string shown = edit.display();
        if (label == nullptr || shown.empty() || !edit.composition.empty())
        {
            edit.set_caret(edit.caret, extend);
            return;
        }
        const float scale = context.scale > 0.0f ? context.scale : 1.0f;
        const float left = entry.rect.resolve(ui::drawable_rect(context.drawable)).min.x +
                           (entry.style.border_width + entry.style.padding.left) * scale;
        assets::shaped_line line;
        label->shape_line(ui::encode_utf8(shown), line);
        const float size = label->get_font_size() > 0.0f ? label->get_font_size() : 1.0f;
        edit.set_caret(ui::caret_index_at(line, shown, (x - left + entry.text_scroll) / size), extend);
        entry.blink = 0.0f;
        place_text_field(entry);
    }

    void ui_document_state::place_text_field(widget_entry& entry)
    {
        ui::widget* source = ui::find_widget(doc, entry.name);
        if (entry.edit == nullptr || source == nullptr)
        {
            return;
        }
        ui::text_edit& edit = *entry.edit;
        source->text = edit.utf8();
        const std::u32string shown = edit.display();
        const bool empty = shown.empty();
        if (empty)
        {
            add_class(entry, "empty");
        }
        else
        {
            remove_class(entry, "empty");
        }

        // The text part shows the text, or the placeholder while there is none.
        const std::string shown_text = empty ? source->placeholder : ui::encode_utf8(shown);
        ui::label* label = part_label(*this, entry.name, "text");
        bool moved = false;
        if (ui::widget* text_part = ui::find_widget(doc, ui::part_name(entry.name, "text"));
            text_part != nullptr && text_part->text != shown_text)
        {
            text_part->text = shown_text;
            moved = true;
        }
        if (label != nullptr && label->get_text() != shown_text)
        {
            label->set_text(shown_text);
        }

        // Where each character boundary is drawn, in pixels from the text's start.
        assets::shaped_line line;
        float size = 0.0f;
        if (label != nullptr && !empty)
        {
            label->shape_line(ui::encode_utf8(shown), line);
            size = label->get_font_size();
        }
        // The caret steps over the clusters the text was shaped into; without shaped glyphs, over codepoints.
        if (edit.composition.empty())
        {
            edit.set_boundaries(edit.password || line.glyphs.empty() ? std::vector<std::size_t>{}
                                                                     : ui::cluster_boundaries(line, edit.text.size()));
        }
        const auto offset = [&](std::size_t index) { return ui::caret_offset(line, shown, index) * size; };

        // The text scrolls so the caret stays inside the field's padding.
        const float scale = context.scale > 0.0f ? context.scale : 1.0f;
        const float inner = std::max(
            entry.rect.size.x -
                (2.0f * entry.style.border_width + entry.style.padding.left + entry.style.padding.right) * scale,
            0.0f);
        const float caret = offset(edit.display_caret());
        if (caret - entry.text_scroll > inner)
        {
            entry.text_scroll = caret - inner;
        }
        if (caret - entry.text_scroll < 0.0f)
        {
            entry.text_scroll = caret;
        }
        entry.text_scroll = std::clamp(entry.text_scroll, 0.0f, std::max(line.width * size - inner, 0.0f));
        entry.caret_x = (entry.style.border_width + entry.style.padding.left) * scale + caret - entry.text_scroll;
        // A part's left edge in points from the field's padding box.
        const auto left_of = [&](float pixels)
        { return points_of(entry.style.padding.left + (pixels - entry.text_scroll) / scale); };

        if (ui::widget* text_part = ui::find_widget(doc, ui::part_name(entry.name, "text")))
        {
            moved |= set_inline_value(*text_part, "margin", "0 0 0 " + points_of(-entry.text_scroll / scale));
        }
        const bool focused = (entry.states & ui::widget_state::focus) != 0;
        if (ui::widget* selection = ui::find_widget(doc, ui::part_name(entry.name, "selection")))
        {
            const auto [begin, end] = edit.selection();
            const bool shown_selection = focused && begin != end && edit.composition.empty();
            moved |= set_inline_value(*selection, "visibility", shown_selection ? "visible" : "hidden");
            if (shown_selection)
            {
                const float from = offset(begin);
                const float to = offset(end);
                moved |= set_inline_value(*selection, "left", left_of(std::min(from, to)));
                moved |= set_inline_value(*selection, "width", points_of(std::abs(to - from) / scale));
            }
        }
        if (ui::widget* underline = ui::find_widget(doc, ui::part_name(entry.name, "composition")))
        {
            const bool composing = focused && !edit.composition.empty();
            moved |= set_inline_value(*underline, "visibility", composing ? "visible" : "hidden");
            if (composing)
            {
                const float from = offset(edit.caret);
                const float to = offset(edit.caret + edit.composition.size());
                moved |= set_inline_value(*underline, "left", left_of(std::min(from, to)));
                moved |= set_inline_value(*underline, "width", points_of(std::abs(to - from) / scale));
            }
        }
        if (ui::widget* caret_part = ui::find_widget(doc, ui::part_name(entry.name, "caret")))
        {
            const bool lit = focused && entry.blink < caret_blink;
            moved |= set_inline_value(*caret_part, "visibility", lit ? "visible" : "hidden");
            moved |= set_inline_value(*caret_part, "left", left_of(caret));
        }
        if (moved)
        {
            dirty = true;
        }
    }

    void ui_document_state::set_open(widget_entry& entry, bool open)
    {
        if (entry.kind == ui::widget_kind::dialog)
        {
            if (set_value(entry, open ? 1.0f : 0.0f) && open)
            {
                raise_subtree(*this, entry.name);
            }
            return;
        }
        ui::widget* source = ui::find_widget(doc, entry.name);
        if (entry.kind != ui::widget_kind::dropdown || source == nullptr || entry.open == open)
        {
            return;
        }
        entry.open = open;
        ui::set_dropdown_open(*source, open);
        if (open)
        {
            raise_subtree(*this, ui::part_name(entry.name, "options"));
        }
        set_state(entry, ui::widget_state::selected, open);
        dirty = true;
    }

    void ui_document_state::close_dropdowns(const node_handle& keep)
    {
        for (widget_entry& entry : widgets)
        {
            if (entry.open && entry.node != keep)
            {
                set_open(entry, false);
            }
        }
    }

    void ui_document_state::show_tooltip(widget_entry& entry, bool shown)
    {
        ui::widget* source = ui::find_widget(doc, entry.name);
        if (!entry.has_tooltip || source == nullptr)
        {
            return;
        }
        ui::set_tooltip_shown(*source, shown);
        if (shown)
        {
            raise_subtree(*this, ui::part_name(entry.name, "tooltip"));
        }
        dirty = true;
    }

    std::pair<float, float> ui_document_state::scroll_extent(const widget_entry& entry)
    {
        const float scale = context.scale > 0.0f ? context.scale : 1.0f;
        const widget_entry* viewport = find(ui::part_name(entry.name, "viewport"));
        const float viewport_height = (viewport != nullptr ? viewport->rect.size.y : entry.rect.size.y) / scale;
        float content_height = 0.0f;
        if (entry.kind == ui::widget_kind::list_view)
        {
            if (const ui::widget* source = ui::find_widget(doc, entry.name))
            {
                content_height = ui::row_height(*source) * static_cast<float>(source->items.value_or(0));
            }
        }
        else if (const widget_entry* content = find(ui::part_name(entry.name, "content")))
        {
            content_height = content->rect.size.y / scale;
        }
        return {content_height, viewport_height};
    }

    void ui_document_state::scroll_to(widget_entry& entry, float offset)
    {
        if (!ui::is_scrollable(entry.kind))
        {
            return;
        }
        entry.scroll.offset = offset;
        entry.scroll.velocity = 0.0f;
        place_scrolled(*this, entry);
    }

    void ui_document_state::scroll_by(widget_entry& entry, float delta)
    {
        if (!ui::is_scrollable(entry.kind))
        {
            return;
        }
        entry.scroll.offset += delta;
        place_scrolled(*this, entry);
    }

    void ui_document_state::set_items(widget_entry& entry, int items)
    {
        ui::widget* source = ui::find_widget(doc, entry.name);
        if (source == nullptr || entry.kind != ui::widget_kind::list_view)
        {
            return;
        }
        ui::set_list_items(*source, items);
        entry.rows.assign(entry.rows.size(), unbound_row);
        dirty = true;
        place_scrolled(*this, entry);
    }

    void ui_document_state::advance_transitions(float seconds)
    {
        for (widget_entry& entry : widgets)
        {
            if (entry.transitions != nullptr && entry.transitions->active())
            {
                entry.transitions->advance(seconds);
                // The step after the last one still shows: the restyle samples the transition that just ended.
                animating = true;
            }
        }
    }

    void ui_document_state::add_animations(std::vector<ui::ui_animation> added)
    {
        for (ui::ui_animation& animation : added)
        {
            auto shared = std::make_shared<const ui::ui_animation>(std::move(animation));
            const auto same = std::find_if(animations.begin(),
                                           animations.end(),
                                           [&shared](const std::shared_ptr<const ui::ui_animation>& held)
                                           { return held->name == shared->name; });
            if (same != animations.end())
            {
                *same = std::move(shared);
            }
            else
            {
                animations.push_back(std::move(shared));
            }
        }
    }

    std::shared_ptr<const ui::ui_animation> ui_document_state::find_animation(std::string_view name) const
    {
        for (const std::shared_ptr<const ui::ui_animation>& animation : animations)
        {
            if (animation->name == name)
            {
                return animation;
            }
        }
        return nullptr;
    }

    bool ui_document_state::play(std::string_view name,
                                 const ui::ui_play_options& options,
                                 std::function<void(const std::string&)> on_event,
                                 std::function<void()> on_finished)
    {
        std::shared_ptr<const ui::ui_animation> animation = find_animation(name);
        if (animation == nullptr)
        {
            return false;
        }
        std::erase_if(plays, [name](const animation_play& held) { return held.animation->name == name; });
        animation_play started;
        started.playhead = ui::ui_animation_playhead{*animation, options};
        started.animation = std::move(animation);
        started.on_event = std::move(on_event);
        started.on_finished = std::move(on_finished);
        plays.push_back(std::move(started));
        animating = true;
        if (ui_reduced_motion())
        {
            // Straight to its end: its events and its end are heard at once.
            std::vector<std::string> events;
            animation_play& now = plays.back();
            const bool ended = now.playhead.finish(events);
            const std::function<void(const std::string&)> heard = now.on_event;
            const std::function<void()> finished = ended ? now.on_finished : nullptr;
            for (const std::string& event : events)
            {
                if (heard)
                {
                    heard(event);
                }
            }
            if (finished)
            {
                finished();
            }
        }
        return true;
    }

    bool ui_document_state::stop(std::string_view name)
    {
        const std::size_t before = plays.size();
        std::erase_if(plays, [name](const animation_play& held) { return held.animation->name == name; });
        if (plays.size() == before)
        {
            return false;
        }
        // The widgets it moved take their own styles again at the next restyle.
        animating = true;
        return true;
    }

    bool ui_document_state::is_playing(std::string_view name) const
    {
        return std::any_of(plays.begin(),
                           plays.end(),
                           [name](const animation_play& held)
                           { return held.animation->name == name && held.playhead.playing(); });
    }

    void ui_document_state::advance_animations(float seconds)
    {
        // The handlers run once every play has moved, since one may play or stop an animation.
        std::vector<std::function<void()>> calls;
        for (animation_play& held : plays)
        {
            if (!held.playhead.playing())
            {
                continue;
            }
            animating = true;
            std::vector<std::string> events;
            bool ended = false;
            if (ui_reduced_motion())
            {
                ended = held.playhead.finish(events);
            }
            else
            {
                ended = held.playhead.advance(seconds, events);
            }
            for (std::string& event : events)
            {
                if (held.on_event)
                {
                    calls.emplace_back([handler = held.on_event, event = std::move(event)]() { handler(event); });
                }
            }
            if (ended && held.on_finished)
            {
                calls.push_back(held.on_finished);
            }
        }
        for (const std::function<void()>& call : calls)
        {
            call();
        }
    }

    void ui_document_state::tick(float seconds, const node_handle& held)
    {
        advance_transitions(seconds);
        advance_animations(seconds);
        for (widget_entry& entry : widgets)
        {
            if (entry.edit != nullptr && (entry.states & ui::widget_state::focus) != 0)
            {
                const bool lit = entry.blink < caret_blink;
                entry.blink = std::fmod(entry.blink + seconds, 2.0f * caret_blink);
                if (lit != (entry.blink < caret_blink))
                {
                    place_text_field(entry);
                }
                continue;
            }
            if (!ui::is_scrollable(entry.kind))
            {
                continue;
            }
            if (entry.node != held && entry.scroll.velocity != 0.0f)
            {
                const auto [content, viewport] = scroll_extent(entry);
                ui::step_scroll(entry.scroll, seconds, content, viewport);
            }
            place_scrolled(*this, entry);
        }
    }

    namespace
    {
        // The widget a part named "<owner><marker><index>" belongs to, and the index; nothing for another name.
        std::optional<std::pair<ui_document_state::widget_entry*, int>>
        indexed_part(ui_document_state& document, const ui_document_state::widget_entry& part, std::string_view marker)
        {
            const std::size_t at = part.name.rfind(marker);
            if (at == std::string::npos)
            {
                return std::nullopt;
            }
            const std::string index = part.name.substr(at + marker.size());
            ui_document_state::widget_entry* owner = document.find(std::string_view{part.name}.substr(0, at));
            if (owner == nullptr || index.empty() || index.size() > 6 ||
                index.find_first_not_of("0123456789") != std::string::npos)
            {
                return std::nullopt;
            }
            return std::pair{owner, std::stoi(index)};
        }

        // Puts the parts "<owner><marker><n>" in the :selected state for n == @p selected, and the others out of it.
        void select_indexed(ui_document_state& document,
                            const ui_document_state::widget_entry& owner,
                            std::string_view marker,
                            int selected)
        {
            for (int index = 0;; ++index)
            {
                ui_document_state::widget_entry* part =
                    document.find(owner.name + std::string{marker} + std::to_string(index));
                if (part == nullptr)
                {
                    break;
                }
                document.set_state(*part, ui::widget_state::selected, index == selected);
            }
        }

        // Puts the tab button of page @p page of @p view in the :selected state, and the others out of it.
        void select_tab(ui_document_state& document, const ui_document_state::widget_entry& view, int page)
        {
            for (int index = 0;; ++index)
            {
                ui_document_state::widget_entry* tab =
                    document.find(ui::part_name(view.name, "tab_" + std::to_string(index)));
                if (tab == nullptr)
                {
                    break;
                }
                document.set_state(*tab, ui::widget_state::selected, index == page);
            }
        }
    } // namespace

    float ui_document_state::value(const widget_entry& entry) const
    {
        const ui::widget* source = ui::find_widget(doc, entry.name);
        return source != nullptr && source->value ? *source->value : 0.0f;
    }

    bool ui_document_state::set_value(widget_entry& entry, float value)
    {
        ui::widget* source = ui::find_widget(doc, entry.name);
        if (source == nullptr || (entry.kind != ui::widget_kind::toggle && entry.kind != ui::widget_kind::slider &&
                                  entry.kind != ui::widget_kind::progress_bar &&
                                  entry.kind != ui::widget_kind::tab_view && entry.kind != ui::widget_kind::dropdown &&
                                  entry.kind != ui::widget_kind::dialog && entry.kind != ui::widget_kind::shape))
        {
            return false;
        }
        if (!ui::set_widget_value(*source, value))
        {
            return false;
        }
        // The parts' sizes moved with the value: the next restyle lays them out again.
        dirty = true;
        if (entry.kind == ui::widget_kind::toggle)
        {
            set_state(entry, ui::widget_state::selected, *source->value >= 0.5f);
        }
        if (entry.kind == ui::widget_kind::tab_view)
        {
            select_tab(*this, entry, static_cast<int>(*source->value));
        }
        if (entry.kind == ui::widget_kind::dropdown)
        {
            select_indexed(*this, entry, "/option_", static_cast<int>(*source->value));
            // The text part shows the selected option.
            if (widget_entry* text = find(ui::part_name(entry.name, "text")))
            {
                const ui::widget* shown = ui::find_widget(doc, text->name);
                node* target = text->node.get();
                auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
                if (auto* label = component != nullptr ? component->get_as<ui::label>() : nullptr;
                    label != nullptr && shown != nullptr)
                {
                    label->set_text(shown->text);
                }
            }
        }
        emit(entry, ui_event_type::value_changed);
        return true;
    }

    void ui_document_state::click(widget_entry& entry)
    {
        if ((entry.states & ui::widget_state::disabled) != 0)
        {
            return;
        }
        // A tab view's tab button selects its page; a dropdown's option selects itself and closes it.
        if (entry.kind == ui::widget_kind::button)
        {
            if (const std::optional<std::pair<widget_entry*, int>> owner = indexed_part(*this, entry, "/tab_");
                owner && owner->first->kind == ui::widget_kind::tab_view)
            {
                set_value(*owner->first, static_cast<float>(owner->second));
            }
            if (const std::optional<std::pair<widget_entry*, int>> owner = indexed_part(*this, entry, "/option_");
                owner && owner->first->kind == ui::widget_kind::dropdown)
            {
                set_value(*owner->first, static_cast<float>(owner->second));
                set_open(*owner->first, false);
            }
        }
        if (entry.kind == ui::widget_kind::dropdown)
        {
            set_open(entry, !entry.open);
        }
        if (entry.kind == ui::widget_kind::toggle)
        {
            set_value(entry, value(entry) >= 0.5f ? 0.0f : 1.0f);
        }
        if (entry.kind == ui::widget_kind::button || entry.kind == ui::widget_kind::toggle ||
            entry.kind == ui::widget_kind::dialog)
        {
            emit(entry, ui_event_type::click);
        }
    }

    void ui_document_state::emit(widget_entry& entry, ui_event_type type)
    {
        emit(entry, type, entry.name, value(entry));
    }

    void ui_document_state::emit(widget_entry& entry, ui_event_type type, const std::string& widget, float event_value)
    {
        const ui_event event{type, widget, entry.node, event_value, text(entry)};
        // A two-way binding writes what the player changed back, but not what the bindings themselves applied.
        if (model != nullptr && !applying_bindings && widget == entry.name &&
            (type == ui_event_type::value_changed || type == ui_event_type::text_changed))
        {
            write_back(entry, type, event_value, event.text);
        }
        // A handler may add handlers: it runs over the list as it is now.
        const std::vector<std::pair<ui_event_type, std::function<void(const ui_event&)>>> handlers = entry.handlers;
        for (const auto& [wanted, handler] : handlers)
        {
            if (wanted == type && handler)
            {
                handler(event);
            }
        }
        if (events != nullptr)
        {
            events->emit<ui_widget_event>(ui_widget_event{event});
        }
    }

    ui_document_state::widget_entry* ui_document_state::find(std::string_view name)
    {
        for (widget_entry& entry : widgets)
        {
            if (entry.name == name)
            {
                return &entry;
            }
        }
        return nullptr;
    }

    ui_document_state::widget_entry* ui_document_state::find(const node& target)
    {
        for (widget_entry& entry : widgets)
        {
            if (entry.node.get() == &target)
            {
                return &entry;
            }
        }
        return nullptr;
    }

    bool ui_document_state::add_class(widget_entry& entry, const std::string& name)
    {
        if (std::find(entry.classes.begin(), entry.classes.end(), name) != entry.classes.end())
        {
            return false;
        }
        entry.classes.push_back(name);
        dirty = true;
        return true;
    }

    bool ui_document_state::remove_class(widget_entry& entry, std::string_view name)
    {
        const auto found = std::find(entry.classes.begin(), entry.classes.end(), name);
        if (found == entry.classes.end())
        {
            return false;
        }
        entry.classes.erase(found);
        dirty = true;
        return true;
    }

    void ui_document_state::set_state(widget_entry& entry, ui::state_flags state, bool on)
    {
        const ui::state_flags states = on ? (entry.states | state) : (entry.states & ~state);
        if (states != entry.states)
        {
            entry.states = states;
            dirty = true;
        }
    }

    std::shared_ptr<const ui::mask_alpha> ui_document_state::mask_alpha_of(const std::string& path)
    {
        if (const auto found = mask_alphas.find(path); found != mask_alphas.end())
        {
            return found->second;
        }
        std::shared_ptr<const ui::mask_alpha> decoded;
        try
        {
            // The alpha a hit test reads, from the image as its file holds it.
            const assets::image image{path};
            auto alpha = std::make_shared<ui::mask_alpha>();
            alpha->width = image.get_width();
            alpha->height = image.get_height();
            const std::size_t texels = static_cast<std::size_t>(alpha->width) * alpha->height;
            alpha->alpha.reserve(texels);
            for (std::size_t texel = 0; texel < texels; ++texel)
            {
                alpha->alpha.push_back(image.get_pixels()[texel].a);
            }
            decoded = std::move(alpha);
        }
        catch (const std::exception& error)
        {
            LOG_DBG("mask image '%s' is hit-tested by its rect alone: %s", path.c_str(), error.what());
        }
        mask_alphas.emplace(path, decoded);
        return decoded;
    }

    void ui_document_state::set_theme(std::shared_ptr<const ui::stylesheet> sheet, std::string path)
    {
        theme = std::move(sheet);
        theme_path = std::move(path);
        dirty = true;
    }

    std::vector<ui::computed_style> ui_document_state::compute() const
    {
        std::vector<const ui::stylesheet*> sheets;
        sheets.reserve(stylesheets.size());
        for (const auto& sheet : stylesheets)
        {
            sheets.push_back(sheet.get());
        }
        std::vector<std::vector<std::string>> classes;
        std::vector<ui::state_flags> states;
        classes.reserve(widgets.size());
        states.reserve(widgets.size());
        for (const widget_entry& entry : widgets)
        {
            classes.push_back(entry.classes);
            states.push_back(entry.states);
        }
        ui::document_style_sources sources;
        sources.stylesheets = sheets;
        sources.theme = theme.get();
        sources.classes = classes;
        sources.states = states;
        return ui::style_document(doc, sources);
    }

    ui::layout_context ui_document_state::context_of(const engine_services* services)
    {
        ui::layout_context context;
        if (services == nullptr)
        {
            return context;
        }
        float scale = 1.0f;
        float margin = 0.0f;
        if (services->settings != nullptr)
        {
            scale = services->settings->ui.scale;
            margin = services->settings->ui.safe_area_margin;
        }
        if (services->window != nullptr && services->window->is_open())
        {
            const platform::window_extent pixels = services->window->pixel_size();
            context.drawable = core::math::vec2{static_cast<float>(pixels.width), static_cast<float>(pixels.height)};
            scale *= services->window->display_scale();
            const platform::window_insets safe = services->window->safe_area();
            context.safe_area = ui::box_sides{safe.top, safe.right, safe.bottom, safe.left};
        }
        context.scale = scale;
        context.safe_area_margin = margin;
        return context;
    }

    ui::layout_context ui_document_state::layout_of(const engine_services* services) const
    {
        if (!canvas && anchor)
        {
            ui::layout_context laid;
            laid.scale = context_of(services).scale;
            laid.drawable = core::math::vec2{anchor->box.x * laid.scale, anchor->box.y * laid.scale};
            return laid;
        }
        if (!canvas)
        {
            return context_of(services);
        }
        ui::layout_context laid;
        laid.drawable = canvas->size;
        laid.scale = canvas->scale;
        return laid;
    }

    void ui_document_state::restyle(const engine_services* services, bool force)
    {
        update_bindings(services);
        const ui::layout_context now = layout_of(services);
        const bool scale_changed = now.scale != context.scale;
        bool layout = force || !laid_out || dirty || scale_changed || now.drawable != context.drawable ||
                      now.safe_area != context.safe_area || now.safe_area_margin != context.safe_area_margin;
        // An anchored document moves with its point: each move places it again.
        if (anchor && !same_map(anchor->map, anchor_map))
        {
            layout = true;
        }
        if (anchor)
        {
            apply_anchor_opacity(*this);
        }

        std::vector<ui::computed_style> styles;
        const bool recompute = dirty || force || scale_changed;
        if (recompute || animating)
        {
            dirty = false;
            // The cascade's styles are the targets; a widget shows its target with its transitions' values in flight.
            if (recompute)
            {
                styles = compute();
                for (std::size_t index = 0; index < widgets.size() && index < styles.size(); ++index)
                {
                    widget_entry& entry = widgets[index];
                    if (entry.styled && styles[index] != entry.target)
                    {
                        if (entry.transitions == nullptr && !styles[index].transitions.empty())
                        {
                            entry.transitions = std::make_shared<ui::style_transitions>();
                        }
                        if (entry.transitions != nullptr)
                        {
                            entry.transitions->retarget(entry.style, entry.target, styles[index]);
                            if (ui_reduced_motion())
                            {
                                entry.transitions->finish();
                            }
                        }
                    }
                    entry.target = styles[index];
                    entry.styled = true;
                }
            }
            else
            {
                styles.reserve(widgets.size());
                for (const widget_entry& entry : widgets)
                {
                    styles.push_back(entry.target);
                }
            }
            bool running = false;
            bool moving = false;
            for (std::size_t index = 0; index < widgets.size() && index < styles.size(); ++index)
            {
                const widget_entry& entry = widgets[index];
                if (entry.transitions != nullptr && entry.transitions->active())
                {
                    styles[index] = entry.transitions->sample(styles[index]);
                    running = true;
                    moving = moving || entry.transitions->moves_layout();
                }
            }
            // The animations' values go over the styles, the later play's over the earlier's.
            if (!plays.empty())
            {
                std::unordered_map<std::string_view, std::size_t> by_name;
                by_name.reserve(widgets.size());
                for (std::size_t index = 0; index < widgets.size(); ++index)
                {
                    by_name.emplace(widgets[index].name, index);
                }
                for (const animation_play& held : plays)
                {
                    for (const ui::ui_animation_track& track : held.animation->tracks)
                    {
                        const auto found = by_name.find(track.widget);
                        const std::optional<ui::style_values> value = ui::sample_track(track, held.playhead.time());
                        if (found == by_name.end() || found->second >= styles.size() || !value)
                        {
                            continue;
                        }
                        ui::set_style_property_values(styles[found->second], track.property, *value);
                        running = running || held.playhead.playing();
                        moving = moving || track.property == "width" || track.property == "height" ||
                                 track.property == "padding" || track.property == "translate" ||
                                 track.property == "scale" || track.property == "rotate";
                    }
                }
            }
            if (running || animating)
            {
                // An opacity in flight dims its subtree: the drawn opacity is multiplied down from the shown ones.
                for (std::size_t index = 0; index < widgets.size() && index < styles.size(); ++index)
                {
                    const std::size_t parent = widgets[index].parent;
                    const float above = parent < index ? styles[parent].effective_opacity : 1.0f;
                    styles[index].effective_opacity = styles[index].opacity * above;
                }
            }
            for (std::size_t index = 0; index < widgets.size() && index < styles.size(); ++index)
            {
                widget_entry& entry = widgets[index];
                if (force || scale_changed || styles[index] != entry.style)
                {
                    layout = layout || moving || animating;
                    apply_ui_style(entry, styles[index], default_font, services, now.scale);
                }
            }
            animating = running;
        }
        else
        {
            styles.reserve(widgets.size());
            for (const widget_entry& entry : widgets)
            {
                styles.push_back(entry.style);
            }
        }

        // A label whose text, font or size changed measures differently.
        const auto label_of = [](const widget_entry& entry) -> ui::label*
        {
            node* target = entry.node.get();
            auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
            return component != nullptr ? component->get_as<ui::label>() : nullptr;
        };
        for (const widget_entry& entry : widgets)
        {
            const ui::label* label = label_of(entry);
            layout = layout || (label != nullptr && label->content_revision() != entry.content_revision);
        }
        if (!layout)
        {
            return;
        }

        context = now;
        laid_out = true;
        ui::layout_context measured = now;
        const float scale = now.scale;
        measured.measure = [this, &label_of, scale](std::size_t index,
                                                    std::optional<float> width,
                                                    std::optional<float> height) -> std::optional<core::math::vec2>
        {
            if (index >= widgets.size())
            {
                return std::nullopt;
            }
            const widget_entry& entry = widgets[index];
            if (const ui::label* label = label_of(entry))
            {
                // A label drawn under a scaling transform is measured as the layout sees it, unscaled.
                const float text_scale = entry.text_scale > 0.0f ? entry.text_scale : 1.0f;
                const float wrap = entry.style.text_wrap && width ? *width * scale * text_scale : 0.0f;
                return label->measure(wrap) / (scale * text_scale);
            }
            if (entry.image != nullptr && entry.image->width > 0 && entry.image->height > 0)
            {
                const float aspect = static_cast<float>(entry.image->width) / static_cast<float>(entry.image->height);
                if (width)
                {
                    return core::math::vec2{*width, *width / aspect};
                }
                if (height)
                {
                    return core::math::vec2{*height * aspect, *height};
                }
                return core::math::vec2{static_cast<float>(entry.image->width),
                                        static_cast<float>(entry.image->height)};
            }
            return std::nullopt;
        };
        std::vector<ui::placed_widget> placed = ui::place_document(doc, styles, measured);
        // Each widget's transform, its parents' with it, moves the rect the layout gave it.
        std::vector<ui::affine_2d> transforms;
        ui::apply_widget_transforms(placed, now.drawable, scale, &transforms);
        // An anchored document's box goes onto the screen at its point, every rect, clip and mask with it.
        if (anchor)
        {
            anchor_map = anchor->map;
            transforms.resize(placed.size());
            for (std::size_t index = 0; index < placed.size(); ++index)
            {
                ui::placed_widget& widget = placed[index];
                widget.rect = ui::transform_rect(widget.rect, anchor->map, now.drawable);
                if (widget.clip)
                {
                    widget.clip = ui::transform_rect(*widget.clip, anchor->map, now.drawable);
                }
                if (widget.mask)
                {
                    widget.mask->rect = ui::transform_rect(widget.mask->rect, anchor->map, now.drawable);
                    widget.mask->radius *= anchor->map.a;
                }
                transforms[index] = anchor->map * transforms[index];
            }
        }
        for (std::size_t index = 0; index < widgets.size() && index < placed.size(); ++index)
        {
            widget_entry& entry = widgets[index];
            node* target = entry.node.get();
            auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
            ui::element* element = component != nullptr ? component->get() : nullptr;
            // A label's text grows and shrinks with the transforms that scale its box.
            if (auto* label = element != nullptr ? dynamic_cast<ui::label*>(element) : nullptr;
                label != nullptr && index < transforms.size())
            {
                const ui::affine_2d& map = transforms[index];
                const float text_scale = std::sqrt(std::fabs(map.a * map.d - map.b * map.c));
                if (text_scale != entry.text_scale)
                {
                    entry.text_scale = text_scale;
                    label->set_font_size(entry.style.font_size * scale * text_scale);
                    label->set_point_scale(scale * text_scale);
                }
            }
            if (placed[index].rect != entry.rect || force)
            {
                entry.rect = placed[index].rect;
                if (element != nullptr)
                {
                    place_element(*element, placed[index]);
                }
            }
            if (element != nullptr)
            {
                apply_mask(*this, entry, *element, placed[index].mask, services);
            }
            if (const ui::label* label = label_of(entry))
            {
                entry.content_revision = label->content_revision();
            }
        }
    }

    void apply_ui_style(ui_document_state::widget_entry& entry,
                        const ui::computed_style& style,
                        const std::string& default_font,
                        const engine_services* services,
                        float scale)
    {
        node* target = entry.node.get();
        auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
        ui::element* element = component != nullptr ? component->get() : nullptr;
        if (element != nullptr)
        {
            element->set_visible(style.visible);
            if (auto* panel = dynamic_cast<ui::panel*>(element))
            {
                apply_to_panel(entry, *panel, style, services, scale);
            }
            else if (auto* label = dynamic_cast<ui::label*>(element))
            {
                apply_to_label(entry, *label, style, default_font, services, scale);
            }
        }
        entry.style = style;
        entry.scale = scale;
    }

    std::function<std::string(std::string_view)> ui_prompts(const engine_services* services)
    {
        core::input* input = services != nullptr ? services->input : nullptr;
        if (input == nullptr)
        {
            return {};
        }
        return [input](std::string_view action) { return input->prompt(0, action); };
    }

    std::shared_ptr<const ui::stylesheet> load_ui_stylesheet(const std::string& path, std::string& error)
    {
        std::string text;
        std::string read_error;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &read_error))
        {
            error = "'" + path + "' could not be read: " + read_error;
            return nullptr;
        }
        std::optional<ui::stylesheet> sheet = ui::parse_stylesheet(text, read_error);
        if (!sheet)
        {
            error = "'" + path + "' is not a UI stylesheet: " + read_error;
            return nullptr;
        }
        return std::make_shared<const ui::stylesheet>(std::move(*sheet));
    }

    void ui_document_component::restyle(node& owner)
    {
        const engine_services* services = services_of(owner);
        for (const std::shared_ptr<ui_document_state>& document : documents)
        {
            document->restyle(services);
        }
    }

    ui_document_state* ui_document_component::document_of(const node& target) const
    {
        for (const std::shared_ptr<ui_document_state>& document : documents)
        {
            if (document->find(target) != nullptr)
            {
                return document.get();
            }
        }
        return nullptr;
    }

    namespace
    {
        /** @brief The label a widget's text shows in: a label's own, another kind's @c text part's; or null. */
        ui::label* text_label(ui_document_state& document, ui_document_state::widget_entry& entry)
        {
            node_handle owner = entry.node;
            if (entry.kind != ui::widget_kind::label)
            {
                ui_document_state::widget_entry* part = document.find(entry.name + "/text");
                if (part == nullptr)
                {
                    return nullptr;
                }
                owner = part->node;
            }
            node* target = owner.get();
            auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
            return component != nullptr ? dynamic_cast<ui::label*>(component->get()) : nullptr;
        }

        std::optional<bool> as_flag(const ui_value& value)
        {
            if (const auto* flag = std::get_if<bool>(&value))
            {
                return *flag;
            }
            if (const auto* number = std::get_if<double>(&value))
            {
                return *number != 0.0;
            }
            return std::nullopt;
        }
    } // namespace

    std::string ui_document_state::bound_path(const widget_entry& entry, const ui::widget_binding& binding)
    {
        if (!binding.path.empty() && binding.path.front() == '/')
        {
            return binding.path.substr(1);
        }
        return entry.scope + binding.path;
    }

    void ui_document_state::take_row_templates()
    {
        std::vector<std::string> owners;
        for (const ui::widget* entry : ui::document_widgets(doc))
        {
            if (entry->kind == ui::widget_kind::list_view)
            {
                continue;
            }
            for (const ui::widget_binding& binding : entry->bindings)
            {
                if (binding.property == "items")
                {
                    owners.push_back(entry->name);
                }
            }
        }
        for (const std::string& owner : owners)
        {
            const ui::widget* bound = ui::find_widget(doc, owner);
            // A scroll view's rows are its content's children.
            const std::string container = bound != nullptr && bound->kind == ui::widget_kind::scroll_view
                                              ? ui::part_name(owner, "content")
                                              : owner;
            ui::widget* holder = ui::find_widget(doc, container);
            if (holder == nullptr || holder->children.empty())
            {
                LOG_WRN("UI document '%s': widget '%s' binds its items but has no row template (a first child)",
                        source.empty() ? "<unnamed>" : source.c_str(),
                        owner.c_str());
                continue;
            }
            row_list list;
            list.owner = owner;
            list.container = container;
            list.row_template = std::move(holder->children.front());
            holder->children.erase(holder->children.begin());
            row_lists.push_back(std::move(list));
        }
    }

    void ui_document_state::set_view_model(std::shared_ptr<ui_view_model> view_model)
    {
        model = std::move(view_model);
        model_revision = 0;
        for (widget_entry& entry : widgets)
        {
            entry.binding_reported = 0;
        }
    }

    void ui_document_state::update_bindings(const engine_services* services, bool force)
    {
        if (model == nullptr || (!force && model->revision() == model_revision))
        {
            return;
        }
        model_revision = model->revision();
        applying_bindings = true;
        // The containers' rows first, so the bindings below reach every row the collections hold.
        reconcile_ui_rows(*this, services);
        // A list view takes its item count from its collection, and each of its rows reads the item it shows.
        for (widget_entry& list : widgets)
        {
            if (list.kind != ui::widget_kind::list_view)
            {
                continue;
            }
            for (const ui::widget_binding& binding : list.bindings)
            {
                if (binding.property != "items")
                {
                    continue;
                }
                const std::string path = bound_path(list, binding);
                const std::optional<std::size_t> items = model->count(path);
                if (!items)
                {
                    if ((list.binding_reported & 1u) == 0)
                    {
                        list.binding_reported |= 1u;
                        LOG_WRN("UI document '%s': widget '%s' binds its items to '%s', which holds no collection",
                                source.empty() ? "<unnamed>" : source.c_str(),
                                list.name.c_str(),
                                path.c_str());
                    }
                    continue;
                }
                const ui::widget* view = ui::find_widget(doc, list.name);
                if (view != nullptr && view->items.value_or(0) != static_cast<int>(*items))
                {
                    set_items(list, static_cast<int>(*items));
                }
                for (std::size_t slot = 0; slot < list.rows.size(); ++slot)
                {
                    const std::string row = ui::part_name(list.name, "row_" + std::to_string(slot));
                    const int item = list.rows[slot];
                    for (widget_entry& entry : widgets)
                    {
                        if (entry.name == row ||
                            (entry.name.size() > row.size() && entry.name.compare(0, row.size(), row) == 0 &&
                             entry.name[row.size()] == '/'))
                        {
                            entry.scope = item >= 0 ? path + "." + std::to_string(item + 1) + "." : std::string{};
                            entry.scope_unbound = item < 0;
                        }
                    }
                }
            }
        }
        for (std::size_t index = 0; index < widgets.size(); ++index)
        {
            widget_entry& entry = widgets[index];
            if (entry.scope_unbound)
            {
                continue;
            }
            for (std::size_t slot = 0; slot < entry.bindings.size(); ++slot)
            {
                const ui::widget_binding& binding = entry.bindings[slot];
                if (binding.property == "items")
                {
                    continue;
                }
                const std::string path = bound_path(entry, binding);
                const std::uint64_t bit = slot < 64 ? std::uint64_t{1} << slot : 0;
                const auto report = [&](const char* why)
                {
                    if ((entry.binding_reported & bit) == 0)
                    {
                        entry.binding_reported |= bit;
                        LOG_WRN("UI document '%s': widget '%s' binds %s to '%s', which %s",
                                source.empty() ? "<unnamed>" : source.c_str(),
                                entry.name.c_str(),
                                binding.property.c_str(),
                                path.c_str(),
                                why);
                    }
                };
                const std::optional<ui_value> value = model->get(path);
                if (!value)
                {
                    report("the view model lacks");
                    continue;
                }
                bool applied = true;
                if (binding.property == "text")
                {
                    if (binding.text_key)
                    {
                        const auto* key = std::get_if<std::string>(&*value);
                        node* target = entry.node.get();
                        auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
                        if (key == nullptr || component == nullptr || entry.kind != ui::widget_kind::label)
                        {
                            applied = false;
                        }
                        else if (component->text_key() != *key)
                        {
                            component->set_text_key(*key);
                            if (services != nullptr && services->localization != nullptr)
                            {
                                apply_text_key(*component, *services->localization);
                            }
                        }
                    }
                    else
                    {
                        const std::string shown = format_ui_value(binding.format, *value);
                        if (entry.kind == ui::widget_kind::text_field)
                        {
                            set_text(entry, shown);
                        }
                        else if (ui::label* label = text_label(*this, entry))
                        {
                            node* target = entry.kind == ui::widget_kind::label ? entry.node.get() : nullptr;
                            if (auto* component =
                                    target != nullptr ? target->get_component<ui_element_component>() : nullptr)
                            {
                                component->set_text_key({});
                            }
                            if (label->get_text() != shown)
                            {
                                label->set_text(shown);
                            }
                        }
                        else
                        {
                            applied = false;
                        }
                    }
                }
                else if (binding.property == "value")
                {
                    const auto* number = std::get_if<double>(&*value);
                    const auto* flag = std::get_if<bool>(&*value);
                    if (number != nullptr || flag != nullptr)
                    {
                        set_value(entry, number != nullptr ? static_cast<float>(*number) : (*flag ? 1.0f : 0.0f));
                    }
                    else
                    {
                        applied = false;
                    }
                }
                else if (const std::optional<bool> flag = as_flag(*value))
                {
                    const bool on = *flag != binding.invert;
                    if (binding.property == "visible")
                    {
                        if (ui::widget* source_widget = ui::find_widget(doc, entry.name))
                        {
                            if (set_inline_value(*source_widget, "visibility", on ? "visible" : "hidden"))
                            {
                                dirty = true;
                            }
                        }
                    }
                    else if (binding.property == "disabled")
                    {
                        set_state(entry, ui::widget_state::disabled, on);
                    }
                    else if (binding.property == "class")
                    {
                        if (on)
                        {
                            add_class(entry, binding.class_name);
                        }
                        else
                        {
                            remove_class(entry, binding.class_name);
                        }
                    }
                }
                else
                {
                    applied = false;
                }
                if (!applied)
                {
                    report("holds a value the property does not take");
                }
            }
        }
        applying_bindings = false;
    }

    void
    ui_document_state::write_back(widget_entry& entry, ui_event_type type, float event_value, const std::string& text)
    {
        for (const ui::widget_binding& binding : entry.bindings)
        {
            if (!binding.two_way)
            {
                continue;
            }
            if (entry.scope_unbound)
            {
                return;
            }
            const std::string path = bound_path(entry, binding);
            if (type == ui_event_type::value_changed && binding.property == "value")
            {
                const std::optional<ui_value> current = model->get(path);
                const bool flag = current && std::holds_alternative<bool>(*current);
                model->set(path, flag ? ui_value{event_value >= 0.5f} : ui_value{static_cast<double>(event_value)});
            }
            else if (type == ui_event_type::text_changed && binding.property == "text" && !binding.text_key)
            {
                model->set(path, ui_value{text});
            }
        }
    }

    ui_document_state* find_ui_document(node& target)
    {
        // Every document of the node's scene, rather than the nodes above it: a widget built from a behaviour's hook
        // is linked under its parent only at the next drain.
        runtime::scene* owner = target.scene();
        if (owner == nullptr)
        {
            return nullptr;
        }
        ui_document_state* found = nullptr;
        owner->each<ui_document_component>(
            [&found, &target](node&, ui_document_component& component)
            {
                if (found == nullptr)
                {
                    found = component.document_of(target);
                }
            });
        return found;
    }
} // namespace runtime
