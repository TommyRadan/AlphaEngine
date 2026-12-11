// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/document.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <set>
#include <utility>

#include <nlohmann/json.hpp>

#include <rendering_engine/ui/widgets.hpp>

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
                        "classes",
                        "inline_style",
                        "value",
                        "min",
                        "max",
                        "step",
                        "image",
                        "items",
                        "tooltip",
                        "placeholder",
                        "max_length",
                        "password",
                        "rich",
                        "bind",
                        "children",
                        "accessible_name",
                        "accessible_description"},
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
            const std::optional<widget_kind> kind = kind_from_name(type);
            if (!kind)
            {
                fail(at + ".type",
                     "expected \"group\", \"panel\", \"label\", \"button\", \"toggle\", \"slider\", "
                     "\"progress_bar\", \"image\", \"scroll_view\", \"list_view\", \"tab_view\", \"dropdown\", "
                     "\"dialog\", \"text_field\" or \"shape\"");
            }
            result.kind = *kind;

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
            for (const auto& [key, field] :
                 {std::pair<const char*, std::optional<float> widget::*>{"value", &widget::value},
                  {"min", &widget::min},
                  {"max", &widget::max},
                  {"step", &widget::step}})
            {
                if (value.contains(key))
                {
                    result.*field = read_float(value[key], at + "." + key);
                }
            }
            if (value.contains("image"))
            {
                result.image = read_string(value["image"], at + ".image");
            }
            if (value.contains("tooltip"))
            {
                result.tooltip = read_string(value["tooltip"], at + ".tooltip");
            }
            if (value.contains("placeholder"))
            {
                result.placeholder = read_string(value["placeholder"], at + ".placeholder");
            }
            if (value.contains("accessible_name"))
            {
                result.accessible_name = read_string(value["accessible_name"], at + ".accessible_name");
            }
            if (value.contains("accessible_description"))
            {
                result.accessible_description =
                    read_string(value["accessible_description"], at + ".accessible_description");
            }
            if (value.contains("max_length"))
            {
                if (!value["max_length"].is_number_integer() || value["max_length"].get<int>() < 0)
                {
                    fail(at + ".max_length", "expected a count of characters");
                }
                result.max_length = value["max_length"].get<int>();
            }
            if (value.contains("bind"))
            {
                const json& binds = value["bind"];
                if (!binds.is_object())
                {
                    fail(at + ".bind", "expected an object of bound properties");
                }
                for (const auto& [property, spec] : binds.items())
                {
                    std::string where_bound = at;
                    where_bound += ".bind.";
                    where_bound += property;
                    if (property != "text" && property != "value" && property != "visible" && property != "disabled" &&
                        property != "class" && property != "items")
                    {
                        fail(where_bound,
                             "expected \"text\", \"value\", \"visible\", \"disabled\", \"class\" or \"items\"");
                    }
                    if (property == "items" && result.kind != widget_kind::list_view &&
                        result.kind != widget_kind::group && result.kind != widget_kind::panel &&
                        result.kind != widget_kind::scroll_view)
                    {
                        fail(where_bound, "a list view, group, panel or scroll view binds its items");
                    }
                    widget_binding binding;
                    binding.property = property;
                    if (spec.is_string())
                    {
                        binding.path = spec.get<std::string>();
                    }
                    else if (spec.is_object())
                    {
                        check_keys(spec, {"path", "mode", "format", "text_key", "class", "invert", "key"}, where_bound);
                        if (!spec.contains("path") || !spec["path"].is_string())
                        {
                            fail(where_bound, "a binding names its path");
                        }
                        binding.path = spec["path"].get<std::string>();
                        if (spec.contains("mode"))
                        {
                            const std::string mode = read_string(spec["mode"], where_bound + ".mode");
                            if (mode != "one_way" && mode != "two_way")
                            {
                                fail(where_bound + ".mode", "expected \"one_way\" or \"two_way\"");
                            }
                            binding.two_way = mode == "two_way";
                        }
                        if (spec.contains("format"))
                        {
                            binding.format = read_string(spec["format"], where_bound + ".format");
                        }
                        for (const auto& [key, flag] :
                             {std::pair<const char*, bool widget_binding::*>{"text_key", &widget_binding::text_key},
                              {"invert", &widget_binding::invert}})
                        {
                            if (spec.contains(key))
                            {
                                if (!spec[key].is_boolean())
                                {
                                    fail(where_bound + "." + key, "expected true or false");
                                }
                                binding.*flag = spec[key].get<bool>();
                            }
                        }
                        if (spec.contains("class"))
                        {
                            binding.class_name = read_string(spec["class"], where_bound + ".class");
                        }
                        if (spec.contains("key"))
                        {
                            binding.key = read_string(spec["key"], where_bound + ".key");
                        }
                    }
                    else
                    {
                        fail(where_bound, "expected a path, or an object with one");
                    }
                    if (binding.path.empty())
                    {
                        fail(where_bound, "a binding's path is not empty");
                    }
                    if (property == "class" && binding.class_name.empty())
                    {
                        fail(where_bound, "a class binding names its class");
                    }
                    result.bindings.push_back(std::move(binding));
                }
            }
            if (value.contains("rich"))
            {
                if (!value["rich"].is_boolean())
                {
                    fail(at + ".rich", "expected true or false");
                }
                result.rich = value["rich"].get<bool>();
            }
            if (value.contains("password"))
            {
                if (!value["password"].is_boolean())
                {
                    fail(at + ".password", "expected true or false");
                }
                result.password = value["password"].get<bool>();
            }
            if (value.contains("items"))
            {
                if (!value["items"].is_number_integer() || value["items"].get<int>() < 0)
                {
                    fail(at + ".items", "expected a count of items");
                }
                result.items = value["items"].get<int>();
            }
            if (value.contains("classes"))
            {
                const json& classes = value["classes"];
                if (!classes.is_array())
                {
                    fail(at + ".classes", "expected an array of class names");
                }
                for (const json& entry : classes)
                {
                    const std::string name = read_string(entry, at + ".classes");
                    if (name.empty() || name.find_first_of(" .#:>,{}") != std::string::npos)
                    {
                        fail(at + ".classes", "'" + name + "' is not a class name");
                    }
                    result.classes.push_back(name);
                }
            }
            if (value.contains("inline_style"))
            {
                std::string style_error;
                std::optional<std::vector<declaration>> declarations =
                    parse_declarations(read_string(value["inline_style"], at + ".inline_style"), style_error);
                if (!declarations)
                {
                    fail(at + ".inline_style", style_error);
                }
                result.inline_style = std::move(*declarations);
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
            for (const auto& [key, field] :
                 {std::pair<const char*, std::optional<float> widget::*>{"value", &widget::value},
                  {"min", &widget::min},
                  {"max", &widget::max},
                  {"step", &widget::step}})
            {
                if (entry.*field)
                {
                    out[key] = *(entry.*field);
                }
            }
            if (!entry.image.empty())
            {
                out["image"] = entry.image;
            }
            if (entry.items)
            {
                out["items"] = *entry.items;
            }
            if (!entry.tooltip.empty())
            {
                out["tooltip"] = entry.tooltip;
            }
            if (!entry.placeholder.empty())
            {
                out["placeholder"] = entry.placeholder;
            }
            if (!entry.accessible_name.empty())
            {
                out["accessible_name"] = entry.accessible_name;
            }
            if (!entry.accessible_description.empty())
            {
                out["accessible_description"] = entry.accessible_description;
            }
            if (entry.max_length)
            {
                out["max_length"] = *entry.max_length;
            }
            if (entry.password)
            {
                out["password"] = true;
            }
            if (entry.rich)
            {
                out["rich"] = true;
            }
            if (!entry.bindings.empty())
            {
                ordered_json binds = ordered_json::object();
                for (const widget_binding& binding : entry.bindings)
                {
                    if (!binding.two_way && binding.format.empty() && !binding.text_key && binding.class_name.empty() &&
                        !binding.invert && binding.key.empty())
                    {
                        binds[binding.property] = binding.path;
                        continue;
                    }
                    ordered_json spec = ordered_json::object();
                    spec["path"] = binding.path;
                    if (binding.two_way)
                    {
                        spec["mode"] = "two_way";
                    }
                    if (!binding.format.empty())
                    {
                        spec["format"] = binding.format;
                    }
                    if (binding.text_key)
                    {
                        spec["text_key"] = true;
                    }
                    if (!binding.class_name.empty())
                    {
                        spec["class"] = binding.class_name;
                    }
                    if (binding.invert)
                    {
                        spec["invert"] = true;
                    }
                    if (!binding.key.empty())
                    {
                        spec["key"] = binding.key;
                    }
                    binds[binding.property] = std::move(spec);
                }
                out["bind"] = std::move(binds);
            }
            if (!entry.classes.empty())
            {
                out["classes"] = entry.classes;
            }
            if (!entry.inline_style.empty())
            {
                out["inline_style"] = serialize_declarations(entry.inline_style);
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

        // @p rect with its edges moved in by @p inset: the same anchors and pivot, its resolved min corner moved by
        // the leading insets and its size shrunk by both.
        layout_rect inset_rect(const layout_rect& rect, const box_sides& inset)
        {
            if (inset == box_sides{})
            {
                return rect;
            }
            const math::vec2 lead{inset.left, inset.top};
            const math::vec2 total{inset.left + inset.right, inset.top + inset.bottom};
            layout_rect out = rect;
            out.position = rect.position + lead - rect.pivot * total;
            out.size = rect.size - total;
            return out;
        }

        // Every widget in paint order with the index of its parent in the same list.
        void flatten(const std::vector<widget>& widgets,
                     std::size_t parent,
                     std::vector<const widget*>& out,
                     std::vector<std::size_t>& parents)
        {
            for (const widget& entry : widgets)
            {
                const std::size_t own = out.size();
                out.push_back(&entry);
                parents.push_back(parent);
                flatten(entry.children, own, out, parents);
            }
        }

        // The state of one place_document call.
        struct placement
        {
            std::span<const computed_style> styles;
            const layout_context* context{nullptr};
            std::vector<layout_node> nodes;
            std::vector<std::optional<layout_box>> flow;
            math::vec2 drawable{0.0f, 0.0f};
            computed_style fallback;

            const computed_style& style(std::size_t index) const
            {
                return index < styles.size() ? styles[index] : fallback;
            }
        };

        // A rect filling the drawable: composing a top-level rect into it changes nothing.
        layout_rect drawable_fill()
        {
            return layout_rect::stretched(anchor::top_left, anchor::bottom_right);
        }

        // @p rect sized on each axis its anchors pin by @p style's width and height: points, or a percentage of
        // @p parent_size.
        void apply_size(layout_rect& rect, const computed_style& style, const math::vec2& parent_size)
        {
            const auto size_of = [](const style_length& length, float parent) -> std::optional<float>
            {
                if (length.kind == style_length::unit::points)
                {
                    return length.value;
                }
                if (length.kind == style_length::unit::percent)
                {
                    return parent * length.value / 100.0f;
                }
                return std::nullopt;
            };
            if (rect.anchor_min.x == rect.anchor_max.x)
            {
                rect.size.x = size_of(style.width, parent_size.x).value_or(rect.size.x);
            }
            if (rect.anchor_min.y == rect.anchor_max.y)
            {
                rect.size.y = size_of(style.height, parent_size.y).value_or(rect.size.y);
            }
        }

        void place(placement& state,
                   const std::vector<widget>& widgets,
                   const std::optional<layout_rect>& parent_rect,
                   std::size_t parent_index,
                   const widget_layout& layout,
                   const std::optional<layout_rect>& clip,
                   const std::optional<placed_mask>& mask,
                   std::vector<std::size_t>& path,
                   std::vector<placed_widget>& out)
        {
            const rect drawable = drawable_rect(state.drawable);
            float cursor = layout.padding;
            for (std::size_t index = 0; index < widgets.size(); ++index)
            {
                const widget& entry = widgets[index];
                const std::size_t own_index = out.size();
                const computed_style& style = state.style(own_index);
                path.push_back(index);

                placed_widget placed;
                placed.source = &entry;
                placed.parent = parent_index;
                placed.path = path;
                placed.clip = clip;
                placed.mask = mask;
                placed.style = style;
                if (const std::optional<layout_box>& box = state.flow[own_index]; box && parent_rect)
                {
                    placed.rect =
                        compose(*parent_rect,
                                layout_rect::anchored(anchor::top_left, anchor::top_left, box->position, box->size));
                    placed.in_flow = true;
                }
                else
                {
                    layout_rect local = laid_out(entry, layout, cursor);
                    std::optional<layout_rect> within = parent_rect;
                    if (within && parent_index != placed_widget::npos)
                    {
                        within = inset_rect(*within, state.style(parent_index).padding);
                    }
                    if (style.safe_area)
                    {
                        const float margin = state.context->safe_area_margin;
                        const float scale = state.context->scale;
                        const box_sides& safe = state.context->safe_area;
                        within = inset_rect(within.value_or(drawable_fill()),
                                            box_sides{safe.top / scale + margin,
                                                      safe.right / scale + margin,
                                                      safe.bottom / scale + margin,
                                                      safe.left / scale + margin});
                    }
                    const math::vec2 parent_size = within ? within->resolve(drawable).size() : drawable.size();
                    apply_size(local, style, parent_size);
                    placed.rect = within ? compose(*within, local) : local;

                    // A container placed by its own rect is the root of a layout of its children.
                    if (is_layout_container(style))
                    {
                        const math::vec2 resolved = placed.rect.resolve(drawable).size();
                        const bool pinned_x = placed.rect.anchor_min.x == placed.rect.anchor_max.x;
                        const bool pinned_y = placed.rect.anchor_min.y == placed.rect.anchor_max.y;
                        const bool auto_width = pinned_x && style.width.kind == style_length::unit::automatic;
                        const bool auto_height = pinned_y && style.height.kind == style_length::unit::automatic;
                        const std::vector<std::optional<layout_box>> boxes =
                            layout_container(state.nodes,
                                             own_index,
                                             auto_width ? std::nullopt : std::optional<float>{resolved.x},
                                             auto_height ? std::nullopt : std::optional<float>{resolved.y},
                                             state.context->measure,
                                             state.context->scale);
                        if (boxes[own_index] && auto_width)
                        {
                            placed.rect.size.x = boxes[own_index]->size.x;
                        }
                        if (boxes[own_index] && auto_height)
                        {
                            placed.rect.size.y = boxes[own_index]->size.y;
                        }
                        for (std::size_t box = own_index + 1; box < boxes.size(); ++box)
                        {
                            if (boxes[box])
                            {
                                state.flow[box] = boxes[box];
                            }
                        }
                    }
                }
                const computed_style& own = placed.style;
                placed.color = entry.kind == widget_kind::label
                                   ? own.color
                                   : own.background_color.value_or(assets::color{255, 255, 255, 255});
                placed.font = own.font;
                placed.font_size = own.font_size;

                // A widget that masks cuts itself and its subtree to its rounded shape or its mask image.
                if (own.mask || !own.mask_image.empty())
                {
                    placed.mask = placed_mask{placed.rect, own.mask ? own.border_radius : 0.0f, own.mask_image};
                }
                const std::optional<placed_mask> child_mask = placed.mask;
                const layout_rect own_rect = placed.rect;
                out.push_back(std::move(placed));

                std::optional<layout_rect> child_clip = clip;
                if (entry.clip_children)
                {
                    child_clip = own_rect;
                }
                place(state, entry.children, own_rect, own_index, entry.layout, child_clip, child_mask, path, out);
                path.pop_back();
            }
        }

        // @p rect with its offsets scaled by @p scale: the rect of points as pixels.
        layout_rect scaled(layout_rect rect, float scale)
        {
            rect.position = rect.position * scale;
            rect.size = rect.size * scale;
            return rect;
        }

        std::string format_float(float value)
        {
            std::array<char, 32> text{};
            std::snprintf(text.data(), text.size(), "%.9g", static_cast<double>(value));
            return std::string{text.data()};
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
            check_keys(
                root, {"format", "version", "styles", "stylesheets", "rules", "widgets", "animations"}, "document");
            if (!root.contains("format") || !root["format"].is_string() ||
                root["format"].get<std::string>() != document_format)
            {
                fail("document", "'format' is not \"" + std::string{document_format} + "\"");
            }
            if (!root.contains("version") || !root["version"].is_number_integer() || root["version"].get<int>() < 1 ||
                root["version"].get<int>() > document_version)
            {
                fail("document", "'version' is not 1 to " + std::to_string(document_version));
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
            if (root.contains("stylesheets"))
            {
                const json& sheets = root["stylesheets"];
                if (!sheets.is_array())
                {
                    fail("stylesheets", "expected an array of paths");
                }
                for (const json& entry : sheets)
                {
                    doc.stylesheets.push_back(read_string(entry, "stylesheets"));
                }
            }
            if (root.contains("rules"))
            {
                std::string style_error;
                std::optional<stylesheet> rules = parse_stylesheet(read_string(root["rules"], "rules"), style_error);
                if (!rules)
                {
                    fail("rules", style_error);
                }
                doc.rules = std::move(*rules);
            }
            if (root.contains("animations"))
            {
                std::string animation_error;
                std::optional<std::vector<ui_animation>> animations =
                    parse_ui_animation_list(root["animations"].dump(), "animations", animation_error);
                if (!animations)
                {
                    throw parse_error{animation_error};
                }
                doc.animations = std::move(*animations);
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
        if (!doc.stylesheets.empty())
        {
            root["stylesheets"] = doc.stylesheets;
        }
        if (!doc.rules.empty())
        {
            root["rules"] = serialize_stylesheet(doc.rules);
        }
        ordered_json widgets = ordered_json::array();
        for (const widget& entry : doc.widgets)
        {
            widgets.push_back(write_widget(entry));
        }
        root["widgets"] = std::move(widgets);
        if (!doc.animations.empty())
        {
            root["animations"] = ordered_json::parse(serialize_ui_animation_list(doc.animations));
        }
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
        const std::vector<computed_style> styles = style_document(doc);
        return place_document(doc, styles);
    }

    std::vector<placed_widget> place_document(const document& doc, std::span<const computed_style> styles)
    {
        return place_document(doc, styles, layout_context{});
    }

    std::vector<placed_widget>
    place_document(const document& doc, std::span<const computed_style> styles, const layout_context& context)
    {
        placement state;
        state.styles = styles;
        state.context = &context;
        const float scale = context.scale > 0.0f ? context.scale : 1.0f;
        const math::vec2 pixels =
            context.drawable.x > 0.0f && context.drawable.y > 0.0f ? context.drawable : math::vec2{1280.0f, 720.0f};
        state.drawable = pixels / scale;

        std::vector<const widget*> widgets;
        std::vector<std::size_t> parents;
        flatten(doc.widgets, placed_widget::npos, widgets, parents);
        state.nodes.reserve(widgets.size());
        for (std::size_t index = 0; index < widgets.size(); ++index)
        {
            layout_node node;
            node.parent = parents[index];
            node.style = &state.style(index);
            node.size = widgets[index]->rect.size;
            state.nodes.push_back(node);
        }
        state.flow.resize(widgets.size());

        std::vector<placed_widget> out;
        std::vector<std::size_t> path;
        place(state,
              doc.widgets,
              std::nullopt,
              placed_widget::npos,
              widget_layout{},
              std::nullopt,
              std::nullopt,
              path,
              out);
        if (scale != 1.0f)
        {
            for (placed_widget& placed : out)
            {
                placed.rect = scaled(placed.rect, scale);
                if (placed.clip)
                {
                    placed.clip = scaled(*placed.clip, scale);
                }
                if (placed.mask)
                {
                    placed.mask->rect = scaled(placed.mask->rect, scale);
                    placed.mask->radius *= scale;
                }
            }
        }
        return out;
    }

    std::vector<const widget*> document_widgets(const document& doc)
    {
        std::vector<const widget*> out;
        std::vector<std::size_t> parents;
        flatten(doc.widgets, placed_widget::npos, out, parents);
        return out;
    }

    stylesheet named_style_rules(const document& doc)
    {
        stylesheet out;
        const auto add = [&out](const std::string& name,
                                std::initializer_list<std::string_view> types,
                                std::vector<declaration> declarations)
        {
            if (declarations.empty())
            {
                return;
            }
            style_rule rule;
            for (const std::string_view type : types)
            {
                compound_selector compound;
                compound.type = std::string{type};
                compound.classes.push_back(name);
                rule.selectors.push_back(selector{{compound}});
            }
            rule.declarations = std::move(declarations);
            out.rules.push_back(std::move(rule));
        };
        for (const auto& [name, style] : doc.styles)
        {
            std::vector<declaration> fill;
            std::vector<declaration> text;
            if (style.color)
            {
                fill.push_back({"background-color", color_to_hex(*style.color)});
                text.push_back({"color", color_to_hex(*style.color)});
            }
            if (style.font)
            {
                text.push_back({"font", "\"" + *style.font + "\""});
            }
            if (style.font_size)
            {
                text.push_back({"font-size", format_float(*style.font_size) + "px"});
            }
            add(name, {"group", "panel"}, std::move(fill));
            add(name, {"label"}, std::move(text));
        }
        return out;
    }

    std::vector<std::string> widget_classes(const widget& entry)
    {
        std::vector<std::string> out = entry.classes;
        if (!entry.style.empty() && std::find(out.begin(), out.end(), entry.style) == out.end())
        {
            out.push_back(entry.style);
        }
        return out;
    }

    std::vector<declaration> inline_declarations(const widget& entry)
    {
        std::vector<declaration> out;
        if (entry.color)
        {
            out.push_back(
                {entry.kind == widget_kind::label ? "color" : "background-color", color_to_hex(*entry.color)});
        }
        if (entry.font)
        {
            out.push_back({"font", "\"" + *entry.font + "\""});
        }
        if (entry.font_size)
        {
            out.push_back({"font-size", format_float(*entry.font_size) + "px"});
        }
        out.insert(out.end(), entry.inline_style.begin(), entry.inline_style.end());
        return out;
    }

    std::vector<computed_style> style_document(const document& doc, const document_style_sources& sources)
    {
        std::vector<const widget*> widgets;
        std::vector<std::size_t> parents;
        flatten(doc.widgets, placed_widget::npos, widgets, parents);

        std::vector<std::vector<std::string>> own_classes;
        std::vector<std::vector<declaration>> inlines;
        own_classes.reserve(widgets.size());
        inlines.reserve(widgets.size());
        std::vector<style_node> nodes;
        nodes.reserve(widgets.size());
        for (std::size_t index = 0; index < widgets.size(); ++index)
        {
            const widget& entry = *widgets[index];
            own_classes.push_back(widget_classes(entry));
            inlines.push_back(inline_declarations(entry));
            style_node node;
            node.type = kind_name(entry.kind);
            node.name = entry.name;
            node.classes = index < sources.classes.size() ? std::span<const std::string>{sources.classes[index]}
                                                          : std::span<const std::string>{own_classes.back()};
            node.states = index < sources.states.size() ? sources.states[index] : 0;
            node.inline_declarations = inlines.back();
            node.parent = parents[index];
            nodes.push_back(node);
        }

        const stylesheet named = named_style_rules(doc);
        std::vector<const stylesheet*> cascade;
        cascade.push_back(&default_widget_stylesheet());
        cascade.push_back(&named);
        cascade.insert(cascade.end(), sources.stylesheets.begin(), sources.stylesheets.end());
        cascade.push_back(&doc.rules);
        cascade.push_back(sources.theme);
        return compute_styles(nodes, cascade);
    }

    const widget* find_widget(const document& doc, std::string_view name)
    {
        return find_in(doc.widgets, name);
    }

    widget* find_widget(document& doc, std::string_view name)
    {
        return const_cast<widget*>(find_in(doc.widgets, name));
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
        case widget_kind::button:
            return "button";
        case widget_kind::toggle:
            return "toggle";
        case widget_kind::slider:
            return "slider";
        case widget_kind::progress_bar:
            return "progress_bar";
        case widget_kind::image:
            return "image";
        case widget_kind::scroll_view:
            return "scroll_view";
        case widget_kind::list_view:
            return "list_view";
        case widget_kind::tab_view:
            return "tab_view";
        case widget_kind::dropdown:
            return "dropdown";
        case widget_kind::dialog:
            return "dialog";
        case widget_kind::text_field:
            return "text_field";
        case widget_kind::shape:
            return "shape";
        }
        return "panel";
    }

    std::optional<widget_kind> kind_from_name(std::string_view name)
    {
        for (const widget_kind kind : {widget_kind::group,
                                       widget_kind::panel,
                                       widget_kind::label,
                                       widget_kind::button,
                                       widget_kind::toggle,
                                       widget_kind::slider,
                                       widget_kind::progress_bar,
                                       widget_kind::image,
                                       widget_kind::scroll_view,
                                       widget_kind::list_view,
                                       widget_kind::tab_view,
                                       widget_kind::dropdown,
                                       widget_kind::dialog,
                                       widget_kind::text_field,
                                       widget_kind::shape})
        {
            if (kind_name(kind) == name)
            {
                return kind;
            }
        }
        return std::nullopt;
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
