// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/widgets.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

namespace rendering_engine::ui
{
    namespace
    {
        // The built-in look of the widget kinds; every rule names a widget kind, so a document of groups, panels and
        // labels alone is styled as it would be without it.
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

        std::string percent(float fraction)
        {
            std::array<char, 32> text{};
            std::snprintf(text.data(), text.size(), "%.6g%%", static_cast<double>(fraction * 100.0f));
            return std::string{text.data()};
        }

        // Sets @p property of @p entry's inline style to @p value, replacing an earlier one.
        void set_inline(widget& entry, const std::string& property, const std::string& value)
        {
            for (declaration& item : entry.inline_style)
            {
                if (item.property == property)
                {
                    item.value = value;
                    return;
                }
            }
            entry.inline_style.push_back(declaration{property, value});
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
                if (entry.kind == widget_kind::slider || entry.kind == widget_kind::progress_bar ||
                    entry.kind == widget_kind::toggle)
                {
                    entry.value = widget_value(entry);
                    place_value_parts(entry);
                }
            }
        }
    } // namespace

    bool is_interactive(widget_kind kind)
    {
        return kind == widget_kind::button || kind == widget_kind::toggle || kind == widget_kind::slider;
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
            return std::clamp(value, 0.0f, 1.0f);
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
