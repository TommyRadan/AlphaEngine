// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/document.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <set>
#include <utility>

#include <nlohmann/json.hpp>

namespace rendering_engine::ui
{
    namespace
    {
        using json = nlohmann::json;
        // Written in the order the fields are set, so a saved document reads name and type first.
        using ordered_json = nlohmann::ordered_json;
        namespace math = core::math;

        const std::array<std::pair<std::string_view, math::vec2>, 9> named_anchors = {{
            {"top_left", anchor::top_left},
            {"top", anchor::top},
            {"top_right", anchor::top_right},
            {"left", anchor::left},
            {"center", anchor::center},
            {"right", anchor::right},
            {"bottom_left", anchor::bottom_left},
            {"bottom", anchor::bottom},
            {"bottom_right", anchor::bottom_right},
        }};

        const math::vec2 default_size{100.0f, 100.0f};

        /** @brief A document that does not parse; the message says where and why. */
        struct parse_error
        {
            std::string message;
        };

        [[noreturn]] void fail(const std::string& where, const std::string& what)
        {
            throw parse_error{where + ": " + what};
        }

        math::vec2 read_vec2(const json& value, const std::string& where)
        {
            if (!value.is_array() || value.size() != 2 || !value[0].is_number() || !value[1].is_number())
            {
                fail(where, "expected [x, y]");
            }
            return math::vec2{value[0].get<float>(), value[1].get<float>()};
        }

        math::vec2 read_anchor(const json& value, const std::string& where)
        {
            if (value.is_string())
            {
                const std::string name = value.get<std::string>();
                for (const auto& [anchor_name, point] : named_anchors)
                {
                    if (name == anchor_name)
                    {
                        return point;
                    }
                }
                fail(where, "'" + name + "' is not a named anchor");
            }
            return read_vec2(value, where);
        }

        float read_float(const json& value, const std::string& where)
        {
            if (!value.is_number())
            {
                fail(where, "expected a number");
            }
            return value.get<float>();
        }

        std::string read_string(const json& value, const std::string& where)
        {
            if (!value.is_string())
            {
                fail(where, "expected a string");
            }
            return value.get<std::string>();
        }

        assets::color read_color(const json& value, const std::string& where)
        {
            if (value.is_string())
            {
                if (const std::optional<assets::color> parsed = color_from_hex(value.get<std::string>()))
                {
                    return *parsed;
                }
            }
            fail(where, "expected a colour, \"#rrggbb\" or \"#rrggbbaa\"");
        }

        // Fails on any key of @p object that @p known does not list, so a misspelt key is not silently dropped.
        void check_keys(const json& object, std::initializer_list<std::string_view> known, const std::string& where)
        {
            for (const auto& item : object.items())
            {
                bool found = false;
                for (const std::string_view key : known)
                {
                    found = found || item.key() == key;
                }
                if (!found)
                {
                    fail(where, "unknown key '" + item.key() + "'");
                }
            }
        }

        widget_style read_style(const json& value, const std::string& where)
        {
            if (!value.is_object())
            {
                fail(where, "expected an object");
            }
            check_keys(value, {"color", "font", "font_size"}, where);
            widget_style style;
            if (value.contains("color"))
            {
                style.color = read_color(value["color"], where + ".color");
            }
            if (value.contains("font"))
            {
                style.font = read_string(value["font"], where + ".font");
            }
            if (value.contains("font_size"))
            {
                style.font_size = read_float(value["font_size"], where + ".font_size");
            }
            return style;
        }

        widget_layout read_layout(const json& value, const std::string& where)
        {
            if (!value.is_object())
            {
                fail(where, "expected an object");
            }
            check_keys(value, {"direction", "spacing", "padding"}, where);
            widget_layout layout;
            const std::string direction =
                value.contains("direction") ? read_string(value["direction"], where + ".direction") : "none";
            if (direction == "vertical")
            {
                layout.direction = layout_direction::vertical;
            }
            else if (direction == "horizontal")
            {
                layout.direction = layout_direction::horizontal;
            }
            else if (direction != "none")
            {
                fail(where + ".direction", "expected \"vertical\", \"horizontal\" or \"none\"");
            }
            if (value.contains("spacing"))
            {
                layout.spacing = read_float(value["spacing"], where + ".spacing");
            }
            if (value.contains("padding"))
            {
                layout.padding = read_float(value["padding"], where + ".padding");
            }
            return layout;
        }

        widget read_widget(const json& value, const std::string& where)
        {
            if (!value.is_object())
            {
                fail(where, "expected an object");
            }
            check_keys(value,
                       {"name",
                        "type",
                        "anchor",
                        "anchor_min",
                        "anchor_max",
                        "pivot",
                        "position",
                        "size",
                        "rotation",
                        "style",
                        "color",
                        "text",
                        "text_key",
                        "font",
                        "font_size",
                        "layout",
                        "clip_children",
                        "children"},
                       where);
            widget result;
            if (!value.contains("name"))
            {
                fail(where, "a widget has a name");
            }
            result.name = read_string(value["name"], where + ".name");
            if (result.name.empty())
            {
                fail(where + ".name", "a widget's name is not empty");
            }
            const std::string at = where + " '" + result.name + "'";

            const std::string type = value.contains("type") ? read_string(value["type"], at + ".type") : "";
            if (type == "group")
            {
                result.kind = widget_kind::group;
            }
            else if (type == "panel")
            {
                result.kind = widget_kind::panel;
            }
            else if (type == "label")
            {
                result.kind = widget_kind::label;
            }
            else
            {
                fail(at + ".type", "expected \"group\", \"panel\" or \"label\"");
            }

            if (value.contains("anchor") && (value.contains("anchor_min") || value.contains("anchor_max")))
            {
                fail(at, "'anchor' pins a widget to a point and 'anchor_min' / 'anchor_max' stretch it: give one");
            }
            if (value.contains("anchor"))
            {
                result.rect.anchor_min = read_anchor(value["anchor"], at + ".anchor");
                result.rect.anchor_max = result.rect.anchor_min;
            }
            else if (value.contains("anchor_min") || value.contains("anchor_max"))
            {
                if (!value.contains("anchor_min") || !value.contains("anchor_max"))
                {
                    fail(at, "a stretched widget gives both 'anchor_min' and 'anchor_max'");
                }
                result.rect.anchor_min = read_anchor(value["anchor_min"], at + ".anchor_min");
                result.rect.anchor_max = read_anchor(value["anchor_max"], at + ".anchor_max");
                if (result.kind == widget_kind::label)
                {
                    fail(at, "a label is pinned to one anchor point: text does not stretch");
                }
            }
            if (value.contains("pivot"))
            {
                result.rect.pivot = read_anchor(value["pivot"], at + ".pivot");
            }
            if (value.contains("position"))
            {
                result.rect.position = read_vec2(value["position"], at + ".position");
            }
            if (value.contains("size"))
            {
                result.rect.size = read_vec2(value["size"], at + ".size");
            }
            if (value.contains("rotation"))
            {
                result.rect.rotation = read_float(value["rotation"], at + ".rotation");
            }
            if (value.contains("style"))
            {
                result.style = read_string(value["style"], at + ".style");
            }
            if (value.contains("color"))
            {
                result.color = read_color(value["color"], at + ".color");
            }
            if (value.contains("text"))
            {
                result.text = read_string(value["text"], at + ".text");
            }
            if (value.contains("text_key"))
            {
                result.text_key = read_string(value["text_key"], at + ".text_key");
            }
            if (value.contains("font"))
            {
                result.font = read_string(value["font"], at + ".font");
            }
            if (value.contains("font_size"))
            {
                result.font_size = read_float(value["font_size"], at + ".font_size");
                if (!(*result.font_size > 0.0f))
                {
                    fail(at + ".font_size", "a font size is positive");
                }
            }
            if (value.contains("layout"))
            {
                result.layout = read_layout(value["layout"], at + ".layout");
            }
            if (value.contains("clip_children"))
            {
                if (!value["clip_children"].is_boolean())
                {
                    fail(at + ".clip_children", "expected true or false");
                }
                result.clip_children = value["clip_children"].get<bool>();
            }
            if (value.contains("children"))
            {
                const json& children = value["children"];
                if (!children.is_array())
                {
                    fail(at + ".children", "expected an array");
                }
                for (std::size_t index = 0; index < children.size(); ++index)
                {
                    result.children.push_back(
                        read_widget(children[index], at + ".children[" + std::to_string(index) + "]"));
                }
            }
            return result;
        }

        void check_references(const std::vector<widget>& widgets,
                              const std::map<std::string, widget_style>& styles,
                              std::set<std::string>& names)
        {
            for (const widget& entry : widgets)
            {
                if (!names.insert(entry.name).second)
                {
                    throw parse_error{"two widgets are named '" + entry.name + "'"};
                }
                if (!entry.style.empty() && styles.find(entry.style) == styles.end())
                {
                    throw parse_error{"widget '" + entry.name + "' names style '" + entry.style +
                                      "', which the document does not define"};
                }
                check_references(entry.children, styles, names);
            }
        }

        ordered_json write_anchor(const math::vec2& point)
        {
            for (const auto& [name, named] : named_anchors)
            {
                if (point == named)
                {
                    return std::string{name};
                }
            }
            return ordered_json::array({point.x, point.y});
        }

        ordered_json write_widget(const widget& entry)
        {
            ordered_json out = ordered_json::object();
            out["name"] = entry.name;
            out["type"] = std::string{kind_name(entry.kind)};
            const layout_rect& rect = entry.rect;
            if (rect.anchor_min == rect.anchor_max || entry.kind == widget_kind::label)
            {
                if (rect.anchor_min != anchor::top_left)
                {
                    out["anchor"] = write_anchor(rect.anchor_min);
                }
            }
            else
            {
                out["anchor_min"] = write_anchor(rect.anchor_min);
                out["anchor_max"] = write_anchor(rect.anchor_max);
            }
            if (rect.pivot != anchor::top_left)
            {
                out["pivot"] = write_anchor(rect.pivot);
            }
            if (rect.position != math::vec2{0.0f, 0.0f})
            {
                out["position"] = ordered_json::array({rect.position.x, rect.position.y});
            }
            if (rect.size != default_size)
            {
                out["size"] = ordered_json::array({rect.size.x, rect.size.y});
            }
            if (rect.rotation != 0.0f)
            {
                out["rotation"] = rect.rotation;
            }
            if (!entry.style.empty())
            {
                out["style"] = entry.style;
            }
            if (entry.color)
            {
                out["color"] = color_to_hex(*entry.color);
            }
            if (!entry.text.empty())
            {
                out["text"] = entry.text;
            }
            if (!entry.text_key.empty())
            {
                out["text_key"] = entry.text_key;
            }
            if (entry.font)
            {
                out["font"] = *entry.font;
            }
            if (entry.font_size)
            {
                out["font_size"] = *entry.font_size;
            }
            if (entry.layout != widget_layout{})
            {
                ordered_json layout = ordered_json::object();
                layout["direction"] = entry.layout.direction == layout_direction::vertical     ? "vertical"
                                      : entry.layout.direction == layout_direction::horizontal ? "horizontal"
                                                                                               : "none";
                if (entry.layout.spacing != 0.0f)
                {
                    layout["spacing"] = entry.layout.spacing;
                }
                if (entry.layout.padding != 0.0f)
                {
                    layout["padding"] = entry.layout.padding;
                }
                out["layout"] = std::move(layout);
            }
            if (entry.clip_children)
            {
                out["clip_children"] = true;
            }
            if (!entry.children.empty())
            {
                ordered_json children = ordered_json::array();
                for (const widget& child : entry.children)
                {
                    children.push_back(write_widget(child));
                }
                out["children"] = std::move(children);
            }
            return out;
        }

        // The rect a widget is placed at inside its parent: its own, with the parent's layout applied.
        layout_rect laid_out(const widget& entry, const widget_layout& layout, float& cursor)
        {
            layout_rect rect = entry.rect;
            if (entry.kind == widget_kind::label)
            {
                rect.anchor_max = rect.anchor_min;
            }
            if (layout.direction == layout_direction::none)
            {
                return rect;
            }
            const bool vertical = layout.direction == layout_direction::vertical;
            float& anchor_min = vertical ? rect.anchor_min.y : rect.anchor_min.x;
            float& anchor_max = vertical ? rect.anchor_max.y : rect.anchor_max.x;
            float& pivot = vertical ? rect.pivot.y : rect.pivot.x;
            float& position = vertical ? rect.position.y : rect.position.x;
            const float extent = vertical ? rect.size.y : rect.size.x;
            anchor_min = 0.0f;
            anchor_max = 0.0f;
            pivot = 0.0f;
            position = cursor;
            cursor += extent + layout.spacing;
            return rect;
        }

        void place(const document& doc,
                   const std::vector<widget>& widgets,
                   const std::optional<layout_rect>& parent_rect,
                   std::size_t parent_index,
                   const widget_layout& layout,
                   const std::optional<layout_rect>& clip,
                   std::vector<std::size_t>& path,
                   std::vector<placed_widget>& out)
        {
            float cursor = layout.padding;
            for (std::size_t index = 0; index < widgets.size(); ++index)
            {
                const widget& entry = widgets[index];
                path.push_back(index);

                placed_widget placed;
                placed.source = &entry;
                placed.parent = parent_index;
                placed.path = path;
                const layout_rect local = laid_out(entry, layout, cursor);
                placed.rect = parent_rect ? compose(*parent_rect, local) : local;
                placed.clip = clip;

                const widget_style* style = nullptr;
                if (const auto found = doc.styles.find(entry.style); !entry.style.empty() && found != doc.styles.end())
                {
                    style = &found->second;
                }
                if (entry.color)
                {
                    placed.color = *entry.color;
                }
                else if (style != nullptr && style->color)
                {
                    placed.color = *style->color;
                }
                if (entry.font)
                {
                    placed.font = *entry.font;
                }
                else if (style != nullptr && style->font)
                {
                    placed.font = *style->font;
                }
                if (entry.font_size)
                {
                    placed.font_size = *entry.font_size;
                }
                else if (style != nullptr && style->font_size)
                {
                    placed.font_size = *style->font_size;
                }

                const std::size_t own_index = out.size();
                const layout_rect own_rect = placed.rect;
                out.push_back(std::move(placed));

                std::optional<layout_rect> child_clip = clip;
                if (entry.clip_children)
                {
                    child_clip = own_rect;
                }
                place(doc, entry.children, own_rect, own_index, entry.layout, child_clip, path, out);
                path.pop_back();
            }
        }

        const widget* find_in(const std::vector<widget>& widgets, std::string_view name)
        {
            for (const widget& entry : widgets)
            {
                if (entry.name == name)
                {
                    return &entry;
                }
                if (const widget* found = find_in(entry.children, name))
                {
                    return found;
                }
            }
            return nullptr;
        }

        int hex_digit(char c)
        {
            if (c >= '0' && c <= '9')
            {
                return c - '0';
            }
            if (c >= 'a' && c <= 'f')
            {
                return c - 'a' + 10;
            }
            if (c >= 'A' && c <= 'F')
            {
                return c - 'A' + 10;
            }
            return -1;
        }
    } // namespace

    std::optional<document> parse_document(std::string_view text, std::string& error)
    {
        json root;
        try
        {
            root = json::parse(text.begin(), text.end());
        }
        catch (const std::exception& problem)
        {
            error = std::string{"not JSON: "} + problem.what();
            return std::nullopt;
        }
        try
        {
            if (!root.is_object())
            {
                fail("document", "expected an object");
            }
            check_keys(root, {"format", "version", "styles", "widgets"}, "document");
            if (!root.contains("format") || !root["format"].is_string() ||
                root["format"].get<std::string>() != document_format)
            {
                fail("document", "'format' is not \"" + std::string{document_format} + "\"");
            }
            if (!root.contains("version") || !root["version"].is_number_integer() ||
                root["version"].get<int>() != document_version)
            {
                fail("document", "'version' is not " + std::to_string(document_version));
            }
            document doc;
            if (root.contains("styles"))
            {
                const json& styles = root["styles"];
                if (!styles.is_object())
                {
                    fail("styles", "expected an object");
                }
                for (const auto& item : styles.items())
                {
                    doc.styles[item.key()] = read_style(item.value(), "styles." + item.key());
                }
            }
            if (root.contains("widgets"))
            {
                const json& widgets = root["widgets"];
                if (!widgets.is_array())
                {
                    fail("widgets", "expected an array");
                }
                for (std::size_t index = 0; index < widgets.size(); ++index)
                {
                    doc.widgets.push_back(read_widget(widgets[index], "widgets[" + std::to_string(index) + "]"));
                }
            }
            std::set<std::string> names;
            check_references(doc.widgets, doc.styles, names);
            return doc;
        }
        catch (const parse_error& problem)
        {
            error = problem.message;
            return std::nullopt;
        }
        catch (const std::exception& problem)
        {
            error = problem.what();
            return std::nullopt;
        }
    }

    std::string serialize_document(const document& doc)
    {
        ordered_json root = ordered_json::object();
        root["format"] = std::string{document_format};
        root["version"] = document_version;
        if (!doc.styles.empty())
        {
            ordered_json styles = ordered_json::object();
            for (const auto& [name, style] : doc.styles)
            {
                ordered_json entry = ordered_json::object();
                if (style.color)
                {
                    entry["color"] = color_to_hex(*style.color);
                }
                if (style.font)
                {
                    entry["font"] = *style.font;
                }
                if (style.font_size)
                {
                    entry["font_size"] = *style.font_size;
                }
                styles[name] = std::move(entry);
            }
            root["styles"] = std::move(styles);
        }
        ordered_json widgets = ordered_json::array();
        for (const widget& entry : doc.widgets)
        {
            widgets.push_back(write_widget(entry));
        }
        root["widgets"] = std::move(widgets);
        return root.dump(4) + "\n";
    }

    layout_rect compose(const layout_rect& parent, const layout_rect& child)
    {
        // The parent's rect against a grandparent of size S is min = m1 * S + m0, size = s1 * S + s0; the child's
        // corners, written out against S, are again anchors (fractions of S) plus pixel offsets.
        const math::vec2 m1 = parent.anchor_min;
        const math::vec2 m0 = parent.position - parent.pivot * parent.size;
        const math::vec2 s1 = parent.anchor_max - parent.anchor_min;
        const math::vec2 s0 = parent.size;
        const math::vec2 span = child.anchor_max - child.anchor_min;

        layout_rect result{};
        result.anchor_min = m1 + child.anchor_min * s1;
        result.anchor_max = m1 + child.anchor_max * s1;
        result.pivot = child.pivot;
        result.size = child.size + span * s0;
        result.position = m0 + child.anchor_min * s0 + child.position + child.pivot * span * s0;
        result.rotation = child.rotation;
        return result;
    }

    std::vector<placed_widget> place_document(const document& doc)
    {
        std::vector<placed_widget> out;
        std::vector<std::size_t> path;
        place(doc, doc.widgets, std::nullopt, placed_widget::npos, widget_layout{}, std::nullopt, path, out);
        return out;
    }

    const widget* find_widget(const document& doc, std::string_view name)
    {
        return find_in(doc.widgets, name);
    }

    widget* widget_at(document& doc, const std::vector<std::size_t>& path)
    {
        return const_cast<widget*>(widget_at(static_cast<const document&>(doc), path));
    }

    const widget* widget_at(const document& doc, const std::vector<std::size_t>& path)
    {
        const std::vector<widget>* level = &doc.widgets;
        const widget* found = nullptr;
        for (const std::size_t index : path)
        {
            if (index >= level->size())
            {
                return nullptr;
            }
            found = &(*level)[index];
            level = &found->children;
        }
        return found;
    }

    std::string_view kind_name(widget_kind kind)
    {
        switch (kind)
        {
        case widget_kind::group:
            return "group";
        case widget_kind::panel:
            return "panel";
        case widget_kind::label:
            return "label";
        }
        return "panel";
    }

    std::string color_to_hex(const assets::color& value)
    {
        std::array<char, 10> text{};
        std::snprintf(text.data(), text.size(), "#%02x%02x%02x%02x", value.r, value.g, value.b, value.a);
        return std::string{text.data()};
    }

    std::optional<assets::color> color_from_hex(std::string_view text)
    {
        if ((text.size() != 7 && text.size() != 9) || text[0] != '#')
        {
            return std::nullopt;
        }
        std::array<std::uint8_t, 4> channels{0, 0, 0, 255};
        for (std::size_t channel = 0; channel * 2 + 1 < text.size(); ++channel)
        {
            const int high = hex_digit(text[1 + channel * 2]);
            const int low = hex_digit(text[2 + channel * 2]);
            if (high < 0 || low < 0)
            {
                return std::nullopt;
            }
            channels[channel] = static_cast<std::uint8_t>(high * 16 + low);
        }
        return assets::color{channels[0], channels[1], channels[2], channels[3]};
    }
} // namespace rendering_engine::ui
