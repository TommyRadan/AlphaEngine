// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/widgets.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace rendering_engine::ui
{
    namespace
    {
        // The built-in look of the widget kinds; every rule names a widget kind or a part's class, so a document of
        // groups, panels and labels alone is styled as it would be without it.
        constexpr std::string_view default_sheet_text = R"(
button { display: flex; justify-content: center; align-items: center; padding: 4px 12px;
         background-color: #3c4250; border-radius: 4px; }
button:hover { background-color: #4a5263; }
button:pressed { background-color: #2a2f39; }
button:disabled, toggle:disabled, slider:disabled { opacity: 0.5; }
toggle { display: flex; align-items: center; column-gap: 8px; background-color: transparent; }
toggle .box { display: flex; justify-content: center; align-items: center; width: 20px; height: 20px; flex-shrink: 0;
              background-color: #2a2f39; border-width: 1px; border-color: #8a93a6; border-radius: 3px; }
toggle:hover .box { border-color: #c0c7d4; }
toggle .check { width: 12px; height: 12px; background-color: #e8ecf4; border-radius: 2px; visibility: hidden; }
toggle:selected .check { visibility: visible; }
toggle.switch .box { width: 36px; justify-content: flex-start; padding: 3px; border-radius: 10px; }
toggle.switch .check { visibility: visible; width: 14px; height: 14px; border-radius: 7px; }
toggle.switch:selected .box { justify-content: flex-end; background-color: #3080ff; }
slider { display: flex; align-items: center; background-color: transparent; }
slider .track { display: flex; flex-grow: 1; height: 6px; background-color: #2a2f39; border-radius: 3px; }
slider .fill { position: absolute; left: 0; top: 0; bottom: 0; background-color: #3080ff; border-radius: 3px; }
slider .thumb { position: absolute; top: -5px; width: 16px; height: 16px; margin: 0 0 0 -8px;
                background-color: #e8ecf4; border-radius: 8px; }
slider:hover .thumb, slider:pressed .thumb { background-color: #ffffff; }
progress_bar { display: flex; background-color: #2a2f39; border-radius: 3px; }
progress_bar .fill { position: absolute; left: 0; top: 0; bottom: 0; background-color: #3080ff; border-radius: 3px; }
image { background-color: transparent; }
shape { shape: rect; background-color: transparent; }
scroll_view, list_view { display: flex; background-color: #14161c; border-radius: 4px; }
scroll_view .viewport, list_view .viewport { display: flex; flex-grow: 1; }
scroll_view .content { position: absolute; left: 0; top: 0; right: 0; height: auto; display: flex;
                       flex-direction: column; }
list_view .content { position: absolute; left: 0; top: 0; right: 0; display: flex; }
list_view .list_row { position: absolute; left: 0; right: 0; }
scroll_view .scrollbar, list_view .scrollbar { position: absolute; top: 2px; right: 2px; bottom: 2px; width: 6px;
                                               display: flex; background-color: #ffffff14; border-radius: 3px; }
scroll_view .scroll_thumb, list_view .scroll_thumb { position: absolute; left: 0; right: 0;
                                                     background-color: #ffffff60; border-radius: 3px; }
tab_view { display: flex; flex-direction: column; background-color: transparent; }
tab_view .tabs { display: flex; column-gap: 2px; height: auto; }
tab_view .tab { border-radius: 0; background-color: #2a2f39; }
tab_view .tab:selected { background-color: #3c4250; }
tab_view .pages { display: flex; flex-grow: 1; }
dropdown { display: flex; align-items: center; padding: 4px 10px; background-color: #3c4250; border-radius: 4px; }
dropdown:hover { background-color: #4a5263; }
dropdown:disabled { opacity: 0.5; }
dropdown .options { position: absolute; left: 0; right: 0; top: 100%; margin: 2px 0 0 0; display: flex;
                    flex-direction: column; padding: 2px; background-color: #2a2f39; border-radius: 4px;
                    border-width: 1px; border-color: #ffffff20; }
dropdown .option { justify-content: flex-start; padding: 4px 8px; background-color: transparent; border-radius: 3px; }
dropdown .option:hover { background-color: #3c4250; }
dropdown .option:selected { background-color: #3080ff; }
dialog { display: flex; justify-content: center; align-items: center; background-color: #00000099; }
dialog .box { display: flex; flex-direction: column; row-gap: 12px; padding: 20px; background-color: #2a2f39;
              border-radius: 8px; }
.tooltip { display: flex; position: absolute; left: 0; top: 100%; margin: 4px 0 0 0; padding: 4px 8px; width: auto;
           height: auto; background-color: #101216f0; border-radius: 4px; }
.tooltip_text { color: #e8ecf4; font-size: 14px; }
text_field { display: flex; align-items: center; padding: 4px 8px; background-color: #14161c; border-width: 1px;
             border-color: #4a5263; border-radius: 4px; }
text_field:hover { border-color: #8a93a6; }
text_field:focus { border-color: #3080ff; }
text_field:disabled { opacity: 0.5; }
text_field .text { flex-shrink: 0; }
text_field.empty .text { color: #8a93a6; }
text_field .selection { position: absolute; top: 4px; bottom: 4px; background-color: #3080ff80; visibility: hidden; }
text_field .caret { position: absolute; top: 5px; bottom: 5px; width: 1.5px; background-color: #e8ecf4;
                    visibility: hidden; }
text_field .composition { position: absolute; bottom: 4px; height: 1px; background-color: #e8ecf4;
                          visibility: hidden; }
)";

        widget make_part(const widget& owner, std::string_view part, widget_kind kind)
        {
            widget out;
            out.name = part_name(owner.name, part);
            out.kind = kind;
            out.classes.emplace_back(part);
            out.rect = layout_rect::anchored(anchor::top_left, anchor::top_left, {0.0f, 0.0f}, {0.0f, 0.0f});
            return out;
        }

        widget make_text_part(const widget& owner)
        {
            widget out = make_part(owner, "text", widget_kind::label);
            out.text = owner.text;
            out.text_key = owner.text_key;
            return out;
        }

        // The codepoints of the UTF-8 @p text: its bytes that do not continue a sequence.
        std::size_t utf8_length(std::string_view text)
        {
            return static_cast<std::size_t>(std::count_if(
                text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xc0) != 0x80; }));
        }

        widget* find_part(widget& owner, const std::string& name)
        {
            for (widget& child : owner.children)
            {
                if (child.name == name)
                {
                    return &child;
                }
                if (widget* found = find_part(child, name))
                {
                    return found;
                }
            }
            return nullptr;
        }

        std::string points(float value)
        {
            std::array<char, 32> text{};
            std::snprintf(text.data(), text.size(), "%.6gpx", static_cast<double>(value));
            return std::string{text.data()};
        }

        // @p entry renamed @p name, with that put before every descendant's own name, under a slash: a child's name
        // as its document gives it, and a part's ("buy/text" of "buy") after the name of the widget it is a part of,
        // so a list row's button "buy" and its text part become "<row>/buy" and "<row>/buy/text".
        void rename_under(widget& entry, const std::string& name)
        {
            const std::string& old = entry.name;
            for (widget& child : entry.children)
            {
                const bool part =
                    child.name.size() > old.size() && child.name.starts_with(old) && child.name[old.size()] == '/';
                rename_under(child, part ? name + child.name.substr(old.size()) : name + "/" + child.name);
            }
            entry.name = name;
        }

        std::string percent(float fraction)
        {
            std::array<char, 32> text{};
            std::snprintf(text.data(), text.size(), "%.6g%%", static_cast<double>(fraction * 100.0f));
            return std::string{text.data()};
        }

        // Sets @p property of @p entry's inline style to @p value, replacing an earlier one; whether it changed.
        bool set_inline(widget& entry, const std::string& property, const std::string& value)
        {
            for (declaration& item : entry.inline_style)
            {
                if (item.property == property)
                {
                    const bool changed = item.value != value;
                    item.value = value;
                    return changed;
                }
            }
            entry.inline_style.push_back(declaration{property, value});
            return true;
        }

        // Places the parts @p entry's value sizes and moves.
        void place_value_parts(widget& entry)
        {
            const value_range range = range_of(entry);
            const std::string share = percent(value_fraction(widget_value(entry), range.min, range.max));
            if (entry.kind == widget_kind::slider)
            {
                if (widget* fill = find_part(entry, part_name(entry.name, "fill")))
                {
                    set_inline(*fill, "width", share);
                }
                if (widget* thumb = find_part(entry, part_name(entry.name, "thumb")))
                {
                    set_inline(*thumb, "left", share);
                }
            }
            else if (entry.kind == widget_kind::progress_bar)
            {
                if (widget* fill = find_part(entry, part_name(entry.name, "fill")))
                {
                    set_inline(*fill, "width", share);
                }
            }
            else if (entry.kind == widget_kind::shape)
            {
                set_inline(entry, "shape-value", share);
            }
            else if (entry.kind == widget_kind::dropdown)
            {
                if (widget* text = find_part(entry, part_name(entry.name, "text")))
                {
                    const int selected = static_cast<int>(widget_value(entry));
                    const widget* option =
                        find_part(entry, part_name(entry.name, "option_" + std::to_string(selected)));
                    text->text = option != nullptr ? option->text : std::string{};
                }
            }
            else if (entry.kind == widget_kind::dialog)
            {
                set_inline(entry, "visibility", widget_value(entry) >= 0.5f ? "visible" : "hidden");
            }
            else if (entry.kind == widget_kind::tab_view)
            {
                const int selected = static_cast<int>(widget_value(entry));
                if (widget* pages = find_part(entry, part_name(entry.name, "pages")))
                {
                    for (std::size_t page = 0; page < pages->children.size(); ++page)
                    {
                        set_inline(pages->children[page],
                                   "visibility",
                                   static_cast<int>(page) == selected ? "visible" : "hidden");
                    }
                }
            }
        }

        void expand(std::vector<widget>& widgets)
        {
            for (widget& entry : widgets)
            {
                expand(entry.children);
                std::vector<widget> parts;
                switch (entry.kind)
                {
                case widget_kind::button:
                    if (!entry.text.empty() || !entry.text_key.empty())
                    {
                        parts.push_back(make_text_part(entry));
                    }
                    break;
                case widget_kind::toggle:
                {
                    widget box = make_part(entry, "box", widget_kind::panel);
                    box.children.push_back(make_part(entry, "check", widget_kind::panel));
                    parts.push_back(std::move(box));
                    if (!entry.text.empty() || !entry.text_key.empty())
                    {
                        parts.push_back(make_text_part(entry));
                    }
                    break;
                }
                case widget_kind::slider:
                {
                    widget track = make_part(entry, "track", widget_kind::panel);
                    track.children.push_back(make_part(entry, "fill", widget_kind::panel));
                    track.children.push_back(make_part(entry, "thumb", widget_kind::panel));
                    parts.push_back(std::move(track));
                    break;
                }
                case widget_kind::progress_bar:
                    parts.push_back(make_part(entry, "fill", widget_kind::panel));
                    break;
                case widget_kind::scroll_view:
                {
                    widget viewport = make_part(entry, "viewport", widget_kind::group);
                    viewport.clip_children = true;
                    widget content = make_part(entry, "content", widget_kind::group);
                    content.children = std::move(entry.children);
                    entry.children.clear();
                    viewport.children.push_back(std::move(content));
                    widget bar = make_part(entry, "scrollbar", widget_kind::panel);
                    bar.children.push_back(make_part(entry, "scroll_thumb", widget_kind::panel));
                    parts.push_back(std::move(viewport));
                    parts.push_back(std::move(bar));
                    break;
                }
                case widget_kind::list_view:
                {
                    const int slots = row_slots(entry);
                    const float height = row_height(entry);
                    widget viewport = make_part(entry, "viewport", widget_kind::group);
                    viewport.clip_children = true;
                    widget content = make_part(entry, "content", widget_kind::group);
                    content.inline_style.push_back(
                        declaration{"height", points(height * static_cast<float>(entry.items.value_or(0)))});
                    if (!entry.children.empty())
                    {
                        const widget row_template = entry.children.front();
                        entry.children.erase(entry.children.begin());
                        for (int slot = 0; slot < slots; ++slot)
                        {
                            widget row = row_template;
                            rename_under(row, part_name(entry.name, "row_" + std::to_string(slot)));
                            row.classes.emplace_back("list_row");
                            row.inline_style.push_back(declaration{"height", points(height)});
                            content.children.push_back(std::move(row));
                        }
                    }
                    viewport.children.push_back(std::move(content));
                    widget bar = make_part(entry, "scrollbar", widget_kind::panel);
                    bar.children.push_back(make_part(entry, "scroll_thumb", widget_kind::panel));
                    parts.push_back(std::move(viewport));
                    parts.push_back(std::move(bar));
                    break;
                }
                case widget_kind::tab_view:
                {
                    widget tabs = make_part(entry, "tabs", widget_kind::group);
                    widget pages = make_part(entry, "pages", widget_kind::group);
                    for (std::size_t page = 0; page < entry.children.size(); ++page)
                    {
                        widget& source = entry.children[page];
                        widget tab = make_part(entry, "tab_" + std::to_string(page), widget_kind::button);
                        tab.classes = {"tab"};
                        tab.text = source.text.empty() ? source.name : source.text;
                        tabs.children.push_back(std::move(tab));
                        for (const char* edge : {"left", "top", "right", "bottom"})
                        {
                            source.inline_style.push_back(declaration{edge, "0"});
                        }
                        source.inline_style.push_back(declaration{"position", "absolute"});
                    }
                    pages.children = std::move(entry.children);
                    entry.children.clear();
                    // The tab buttons are buttons: expanded for their text parts as any button is.
                    expand(tabs.children);
                    parts.push_back(std::move(tabs));
                    parts.push_back(std::move(pages));
                    break;
                }
                case widget_kind::dropdown:
                {
                    widget options = make_part(entry, "options", widget_kind::panel);
                    for (std::size_t index = 0; index < entry.children.size(); ++index)
                    {
                        const widget& source = entry.children[index];
                        widget option = make_part(entry, "option_" + std::to_string(index), widget_kind::button);
                        option.classes = {"option"};
                        option.text = source.text.empty() ? source.name : source.text;
                        options.children.push_back(std::move(option));
                    }
                    entry.children.clear();
                    expand(options.children);
                    options.inline_style.push_back(declaration{"visibility", "hidden"});
                    widget text = make_part(entry, "text", widget_kind::label);
                    parts.push_back(std::move(text));
                    parts.push_back(std::move(options));
                    break;
                }
                case widget_kind::dialog:
                {
                    widget box = make_part(entry, "box", widget_kind::panel);
                    box.children = std::move(entry.children);
                    entry.children.clear();
                    parts.push_back(std::move(box));
                    break;
                }
                case widget_kind::text_field:
                {
                    // Behind the text the selection, over it the composition's underline and the caret; the field
                    // clips them and the text, which scrolls inside it.
                    widget selection = make_part(entry, "selection", widget_kind::panel);
                    widget text = make_part(entry, "text", widget_kind::label);
                    text.text = entry.text.empty() ? entry.placeholder : entry.text;
                    if (entry.password && !entry.text.empty())
                    {
                        text.text.assign(utf8_length(entry.text), '*');
                    }
                    widget composition = make_part(entry, "composition", widget_kind::panel);
                    widget caret = make_part(entry, "caret", widget_kind::panel);
                    entry.children.clear();
                    entry.clip_children = true;
                    if (entry.text.empty())
                    {
                        entry.classes.emplace_back("empty");
                    }
                    parts.push_back(std::move(selection));
                    parts.push_back(std::move(text));
                    parts.push_back(std::move(composition));
                    parts.push_back(std::move(caret));
                    break;
                }
                case widget_kind::image:
                    if (!entry.image.empty())
                    {
                        entry.inline_style.insert(entry.inline_style.begin(),
                                                  declaration{"background-image", "url(\"" + entry.image + "\")"});
                    }
                    break;
                default:
                    break;
                }
                if (!parts.empty())
                {
                    entry.children.insert(entry.children.begin(),
                                          std::make_move_iterator(parts.begin()),
                                          std::make_move_iterator(parts.end()));
                }
                if (!entry.tooltip.empty())
                {
                    // Below the widget: pinned under its bottom-left corner when it is placed by its own rect, at
                    // the top of its box's bottom edge when its layout places it.
                    widget tooltip = make_part(entry, "tooltip", widget_kind::panel);
                    tooltip.rect =
                        layout_rect::anchored(anchor::bottom_left, anchor::top_left, {0.0f, 4.0f}, {0.0f, 0.0f});
                    tooltip.inline_style.push_back(declaration{"visibility", "hidden"});
                    widget text = make_part(entry, "tooltip_text", widget_kind::label);
                    text.text = entry.tooltip;
                    tooltip.children.push_back(std::move(text));
                    entry.children.push_back(std::move(tooltip));
                }
                if (entry.kind == widget_kind::slider || entry.kind == widget_kind::progress_bar ||
                    (entry.kind == widget_kind::shape && entry.value) || entry.kind == widget_kind::toggle ||
                    entry.kind == widget_kind::tab_view || entry.kind == widget_kind::dropdown ||
                    entry.kind == widget_kind::dialog)
                {
                    entry.value = widget_value(entry);
                    place_value_parts(entry);
                }
                if (is_scrollable(entry.kind))
                {
                    const float viewport = entry.rect.size.y;
                    const float content = entry.kind == widget_kind::list_view
                                              ? row_height(entry) * static_cast<float>(entry.items.value_or(0))
                                              : viewport;
                    place_scroll(entry, 0.0f, content, viewport);
                    if (entry.kind == widget_kind::list_view)
                    {
                        const int slots = row_slots(entry);
                        for (int slot = 0; slot < slots; ++slot)
                        {
                            place_row(entry, slot, slot < entry.items.value_or(0) ? slot : -1);
                        }
                    }
                }
            }
        }
    } // namespace

    bool is_modal(widget_kind kind)
    {
        return kind == widget_kind::dialog;
    }

    int option_count(const widget& dropdown)
    {
        for (const widget& child : dropdown.children)
        {
            if (child.name == part_name(dropdown.name, "options"))
            {
                return static_cast<int>(child.children.size());
            }
        }
        return static_cast<int>(dropdown.children.size());
    }

    void set_dropdown_open(widget& dropdown, bool open)
    {
        if (widget* options = find_part(dropdown, part_name(dropdown.name, "options")))
        {
            set_inline(*options, "visibility", open ? "visible" : "hidden");
        }
    }

    void set_tooltip_shown(widget& entry, bool shown)
    {
        if (widget* tooltip = find_part(entry, part_name(entry.name, "tooltip")))
        {
            set_inline(*tooltip, "visibility", shown ? "visible" : "hidden");
        }
    }

    bool is_scrollable(widget_kind kind)
    {
        return kind == widget_kind::scroll_view || kind == widget_kind::list_view;
    }

    float clamp_scroll(float offset, float content, float viewport)
    {
        return std::clamp(offset, 0.0f, std::max(content - viewport, 0.0f));
    }

    bool step_scroll(scroll_motion& motion, float seconds, float content, float viewport, float friction)
    {
        const float before = motion.offset;
        motion.offset = clamp_scroll(motion.offset + motion.velocity * seconds, content, viewport);
        // At an end, or slow enough to see no more, the motion stops.
        const bool held = motion.offset != before + motion.velocity * seconds;
        motion.velocity *= std::exp(-friction * seconds);
        if (held || std::abs(motion.velocity) < 1.0f)
        {
            motion.velocity = 0.0f;
        }
        return motion.offset != before;
    }

    row_window visible_rows(float offset, float row_height, int items, int slots)
    {
        if (row_height <= 0.0f || items <= 0 || slots <= 0)
        {
            return row_window{};
        }
        const int first = std::clamp(static_cast<int>(std::floor(offset / row_height)), 0, items - 1);
        // Near the end the window keeps its slots full by starting earlier.
        const int start = std::max(std::min(first, items - slots), 0);
        return row_window{start, std::min(slots, items - start)};
    }

    float row_height(const widget& list)
    {
        const std::string first_row = part_name(list.name, "row_0");
        for (const widget& child : list.children)
        {
            for (const widget& part : child.children)
            {
                for (const widget& row : part.children)
                {
                    if (row.name == first_row)
                    {
                        return row.rect.size.y;
                    }
                }
            }
        }
        return list.children.empty() ? 0.0f : list.children.front().rect.size.y;
    }

    int row_slots(const widget& list)
    {
        const float height = row_height(list);
        if (!(height > 0.0f))
        {
            return 0;
        }
        return static_cast<int>(std::ceil(list.rect.size.y / height)) + 1;
    }

    int page_count(const widget& tabs)
    {
        for (const widget& child : tabs.children)
        {
            if (child.name == part_name(tabs.name, "pages"))
            {
                return static_cast<int>(child.children.size());
            }
        }
        return static_cast<int>(tabs.children.size());
    }

    bool place_scroll(widget& view, float offset, float content, float viewport)
    {
        bool moved = false;
        if (widget* part = find_part(view, part_name(view.name, "content")))
        {
            moved = set_inline(*part, "top", points(-offset)) || moved;
        }
        const bool overflows = content > viewport && content > 0.0f;
        if (widget* bar = find_part(view, part_name(view.name, "scrollbar")))
        {
            moved = set_inline(*bar, "visibility", overflows ? "visible" : "hidden") || moved;
        }
        if (widget* thumb = find_part(view, part_name(view.name, "scroll_thumb")))
        {
            const float share = overflows ? viewport / content : 1.0f;
            const float top = overflows ? offset / content : 0.0f;
            moved = set_inline(*thumb, "height", percent(share)) || moved;
            moved = set_inline(*thumb, "top", percent(top)) || moved;
        }
        return moved;
    }

    void set_list_items(widget& list, int items)
    {
        list.items = std::max(items, 0);
        if (widget* content = find_part(list, part_name(list.name, "content")))
        {
            set_inline(*content, "height", points(row_height(list) * static_cast<float>(*list.items)));
        }
    }

    void place_row(widget& list, int slot, int item)
    {
        widget* row = find_part(list, part_name(list.name, "row_" + std::to_string(slot)));
        if (row == nullptr)
        {
            return;
        }
        set_inline(*row, "top", points(row_height(list) * static_cast<float>(std::max(item, 0))));
        set_inline(*row, "visibility", item >= 0 ? "visible" : "hidden");
    }

    bool is_interactive(widget_kind kind)
    {
        return kind == widget_kind::button || kind == widget_kind::toggle || kind == widget_kind::slider ||
               kind == widget_kind::dropdown || kind == widget_kind::text_field;
    }

    std::string part_name(std::string_view widget, std::string_view part)
    {
        std::string out{widget};
        out += '/';
        out += part;
        return out;
    }

    float snap_value(float value, float min, float max, float step)
    {
        const float low = std::min(min, max);
        const float high = std::max(min, max);
        if (std::isnan(value))
        {
            value = low;
        }
        float out = std::clamp(value, low, high);
        if (step > 0.0f)
        {
            out = low + std::round((out - low) / step) * step;
            // A last step past the top is held to it.
            out = std::min(out, high);
        }
        return out;
    }

    float value_fraction(float value, float min, float max)
    {
        if (max == min)
        {
            return 0.0f;
        }
        return std::clamp((value - min) / (max - min), 0.0f, 1.0f);
    }

    value_range range_of(const widget& entry)
    {
        if (entry.kind != widget_kind::slider)
        {
            return value_range{};
        }
        return value_range{entry.min.value_or(0.0f), entry.max.value_or(1.0f), entry.step.value_or(0.0f)};
    }

    float widget_value(const widget& entry)
    {
        const value_range range = range_of(entry);
        const float value = entry.value.value_or(range.min);
        switch (entry.kind)
        {
        case widget_kind::toggle:
            return value >= 0.5f ? 1.0f : 0.0f;
        case widget_kind::slider:
            return snap_value(value, range.min, range.max, range.step);
        case widget_kind::progress_bar:
        case widget_kind::shape:
            return std::clamp(value, 0.0f, 1.0f);
        case widget_kind::tab_view:
            return std::clamp(std::round(value), 0.0f, static_cast<float>(std::max(page_count(entry) - 1, 0)));
        case widget_kind::dropdown:
            return std::clamp(std::round(value), 0.0f, static_cast<float>(std::max(option_count(entry) - 1, 0)));
        case widget_kind::dialog:
            return value >= 0.5f ? 1.0f : 0.0f;
        default:
            return value;
        }
    }

    document expand_widgets(const document& doc)
    {
        document out = doc;
        expand(out.widgets);
        return out;
    }

    bool set_widget_value(widget& entry, float value)
    {
        const float before = widget_value(entry);
        entry.value = value;
        entry.value = widget_value(entry);
        place_value_parts(entry);
        return *entry.value != before;
    }

    const stylesheet& default_widget_stylesheet()
    {
        static const stylesheet sheet = []
        {
            std::string error;
            std::optional<stylesheet> parsed = parse_stylesheet(default_sheet_text, error);
            return parsed ? std::move(*parsed) : stylesheet{};
        }();
        return sheet;
    }
} // namespace rendering_engine::ui
