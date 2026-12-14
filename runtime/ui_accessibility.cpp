// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/ui_accessibility.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/label.hpp>
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/stylesheet.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/localization.hpp>
#include <runtime/node.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_screens.hpp>

namespace runtime
{
    namespace
    {
        namespace ui = rendering_engine::ui;

        constexpr std::size_t npos = accessibility_node::npos;

        // FNV-1a over bytes, which the ids and the revision are made of.
        constexpr std::uint64_t k_fnv_offset = 14695981039346656037ull;
        constexpr std::uint64_t k_fnv_prime = 1099511628211ull;

        std::uint64_t mix_bytes(std::uint64_t hash, const void* data, std::size_t size)
        {
            const auto* bytes = static_cast<const unsigned char*>(data);
            for (std::size_t index = 0; index < size; ++index)
            {
                hash = (hash ^ bytes[index]) * k_fnv_prime;
            }
            return hash;
        }

        std::uint64_t mix(std::uint64_t hash, std::string_view text)
        {
            // The length first, so two strings never run together into the same bytes.
            const std::uint64_t size = text.size();
            hash = mix_bytes(hash, &size, sizeof(size));
            return mix_bytes(hash, text.data(), text.size());
        }

        template<typename T>
        std::uint64_t mix_value(std::uint64_t hash, const T& value)
        {
            return mix_bytes(hash, &value, sizeof(value));
        }

        std::uint64_t mix_float(std::uint64_t hash, float value)
        {
            // Every zero and every NaN hash alike.
            if (value == 0.0f || std::isnan(value))
            {
                value = 0.0f;
            }
            return mix_value(hash, value);
        }

        // The parts each kind of widget is expanded into (rendering_engine/ui/widgets.cpp) that hold the
        // widget's children, which pass them through, and those it draws itself with, which are no nodes.
        constexpr std::array<std::string_view, 6> k_holding_parts{
            "viewport", "content", "pages", "tabs", "options", "box"};

        std::span<const std::string_view> parts_of(ui::widget_kind kind)
        {
            using enum ui::widget_kind;
            static constexpr std::array<std::string_view, 1> button_parts{"text"};
            static constexpr std::array<std::string_view, 3> toggle_parts{"box", "check", "text"};
            static constexpr std::array<std::string_view, 3> slider_parts{"track", "fill", "thumb"};
            static constexpr std::array<std::string_view, 1> progress_parts{"fill"};
            static constexpr std::array<std::string_view, 4> scroll_parts{
                "viewport", "content", "scrollbar", "scroll_thumb"};
            static constexpr std::array<std::string_view, 2> tab_parts{"tabs", "pages"};
            static constexpr std::array<std::string_view, 2> dropdown_parts{"text", "options"};
            static constexpr std::array<std::string_view, 1> dialog_parts{"box"};
            static constexpr std::array<std::string_view, 4> field_parts{"selection", "text", "composition", "caret"};
            switch (kind)
            {
            case button:
                return button_parts;
            case toggle:
                return toggle_parts;
            case slider:
                return slider_parts;
            case progress_bar:
                return progress_parts;
            case scroll_view:
            case list_view:
                return scroll_parts;
            case tab_view:
                return tab_parts;
            case dropdown:
                return dropdown_parts;
            case dialog:
                return dialog_parts;
            case text_field:
                return field_parts;
            default:
                return {};
            }
        }

        bool listed(std::span<const std::string_view> names, std::string_view name)
        {
            return std::find(names.begin(), names.end(), name) != names.end();
        }

        // The number after @p prefix in @p part ("tab_2" after "tab_"), or -1, for at most nine digits.
        int numbered(std::string_view part, std::string_view prefix)
        {
            if (!part.starts_with(prefix) || part.size() == prefix.size() || part.size() > prefix.size() + 9)
            {
                return -1;
            }
            int number = 0;
            for (const char digit : part.substr(prefix.size()))
            {
                if (digit < '0' || digit > '9')
                {
                    return -1;
                }
                number = number * 10 + (digit - '0');
            }
            return number;
        }

        // What a widget is to the owner whose children are being visited.
        enum class part_kind
        {
            none,    // a widget of its own (a list row's button, a scroll view's child)
            drawn,   // drawn by its owner, no node
            holding, // holds its owner's children, which it passes through
            tab,
            option,
            row
        };

        // What the widget named @p name is to @p owner, from the parts @p owner's kind is expanded into.
        part_kind classify(const ui::widget* owner, std::string_view name, int& number)
        {
            number = -1;
            if (owner == nullptr)
            {
                return part_kind::none;
            }
            const std::string_view prefix = owner->name;
            if (name.size() <= prefix.size() + 1 || !name.starts_with(prefix) || name[prefix.size()] != '/')
            {
                return part_kind::none;
            }
            const std::string_view part = name.substr(prefix.size() + 1);
            if (part.find('/') != std::string_view::npos)
            {
                return part_kind::none;
            }
            // The tooltip's own text is its child, drawn with it.
            if (!owner->tooltip.empty() && part == "tooltip")
            {
                return part_kind::drawn;
            }
            if (listed(parts_of(owner->kind), part))
            {
                return listed(k_holding_parts, part) && !(owner->kind == ui::widget_kind::toggle && part == "box")
                           ? part_kind::holding
                           : part_kind::drawn;
            }
            const std::pair<ui::widget_kind, std::pair<std::string_view, part_kind>> numbered_parts[]{
                {ui::widget_kind::tab_view, {"tab_", part_kind::tab}},
                {ui::widget_kind::dropdown, {"option_", part_kind::option}},
                {ui::widget_kind::list_view, {"row_", part_kind::row}}};
            for (const auto& [kind, rule] : numbered_parts)
            {
                if (owner->kind == kind)
                {
                    number = numbered(part, rule.first);
                    return number >= 0 ? rule.second : part_kind::none;
                }
            }
            return part_kind::none;
        }

        // A rich label's text without its markup's tags.
        std::string plain(std::string_view text)
        {
            std::string out;
            bool tag = false;
            for (const char c : text)
            {
                if (c == '[')
                {
                    tag = true;
                }
                else if (c == ']' && tag)
                {
                    tag = false;
                }
                else if (!tag)
                {
                    out.push_back(c);
                }
            }
            return out;
        }

        std::string number_text(float value)
        {
            std::array<char, 32> buffer{};
            std::snprintf(buffer.data(), buffer.size(), "%g", static_cast<double>(value));
            return buffer.data();
        }

        // Builds one document's tree.
        class builder
        {
        public:
            builder(const ui_document_state& document, std::uint64_t key, const accessibility_text& text)
                : m_document(document), m_key(key), m_text(text), m_area(ui::drawable_rect(document.context.drawable))
            {
                for (std::size_t index = 0; index < document.widgets.size(); ++index)
                {
                    m_entries.emplace(document.widgets[index].name, index);
                }
            }

            accessibility_tree build()
            {
                for (const ui::widget& top : m_document.doc.widgets)
                {
                    visit(top, nullptr, npos);
                }
                for (std::size_t index = 0; index < m_tree.nodes.size(); ++index)
                {
                    const accessibility_node& node = m_tree.nodes[index];
                    if (node.focusable)
                    {
                        m_tree.focus_order.push_back(index);
                    }
                    if (node.focused && m_tree.focused == npos)
                    {
                        m_tree.focused = index;
                    }
                }
                m_tree.revision = revision_of(m_tree);
                return std::move(m_tree);
            }

        private:
            const ui_document_state::widget_entry* entry_of(const std::string& name) const
            {
                const auto found = m_entries.find(name);
                return found != m_entries.end() ? &m_document.widgets[found->second] : nullptr;
            }

            // The element @p source draws its text with: a label's own, or its text part's; null for none.
            const ui_element_component* text_element_of(const ui::widget& source) const
            {
                const ui_document_state::widget_entry* holder = source.kind == ui::widget_kind::label
                                                                    ? entry_of(source.name)
                                                                    : entry_of(ui::part_name(source.name, "text"));
                node* target = holder != nullptr ? holder->node.get() : nullptr;
                return target != nullptr ? target->get_component<ui_element_component>() : nullptr;
            }

            std::string text_of_key(const std::string& key, const std::string& fallback) const
            {
                return m_text ? m_text(key) : fallback;
            }

            // The text @p source shows: its label's, which a script or a binding may have set since the document
            // was read (in the locale shown while it follows a text key), else the document's.
            std::string shown_text(const ui::widget& source) const
            {
                // A rich label's markup is drawn, not said, whether its text is its own or a key's.
                const ui_element_component* element = text_element_of(source);
                if (const ui::label* label = element != nullptr ? element->get_as<ui::label>() : nullptr)
                {
                    const std::string text = !element->text_key().empty()
                                                 ? text_of_key(element->text_key(), label->get_text())
                                                 : label->get_text();
                    return label->is_rich() ? plain(text) : text;
                }
                const std::string text =
                    !source.text_key.empty() ? text_of_key(source.text_key, source.text) : source.text;
                return source.rich ? plain(text) : text;
            }

            // The name a reader gives @p source: its accessible name, else the text it shows. A text field is
            // never named by its text, which is what was typed in it (a password too), but by its text key's
            // text or its placeholder; a dropdown by its own text, not the option its text part shows.
            std::string name_of(const ui::widget& source) const
            {
                if (!source.accessible_name.empty())
                {
                    return source.accessible_name;
                }
                if (source.kind == ui::widget_kind::text_field)
                {
                    return !source.text_key.empty() ? text_of_key(source.text_key, source.placeholder)
                                                    : source.placeholder;
                }
                if (source.kind == ui::widget_kind::dropdown)
                {
                    return !source.text_key.empty() ? text_of_key(source.text_key, source.text) : source.text;
                }
                return shown_text(source);
            }

            static std::string description_of(const ui::widget& source, std::string_view name)
            {
                if (!source.accessible_description.empty())
                {
                    return source.accessible_description;
                }
                if (!source.tooltip.empty())
                {
                    return source.tooltip;
                }
                // A text field's placeholder, unless it is already the name.
                return source.kind == ui::widget_kind::text_field && source.placeholder != name ? source.placeholder
                                                                                                : std::string{};
            }

            // The value of @p owner, the widget whose parts are being visited; 0 for none.
            float owner_value(const ui::widget& owner) const
            {
                const ui_document_state::widget_entry* entry = entry_of(owner.name);
                return entry != nullptr ? m_document.value(*entry) : 0.0f;
            }

            // Visits @p source, a child of @p owner (the widget whose parts and children are being visited, null at
            // the top), under the node @p parent.
            void visit(const ui::widget& source, const ui::widget* owner, std::size_t parent)
            {
                const ui_document_state::widget_entry* entry = entry_of(source.name);
                if (entry != nullptr)
                {
                    const node* target = entry->node.get();
                    if (!entry->style.visible || (target != nullptr && !target->is_effective_active()))
                    {
                        return;
                    }
                }
                int number = -1;
                const part_kind part = classify(owner, source.name, number);
                switch (part)
                {
                case part_kind::drawn:
                    return;
                case part_kind::holding:
                    children(source, owner, parent);
                    return;
                case part_kind::tab:
                case part_kind::option:
                {
                    accessibility_node& made =
                        add(source,
                            entry,
                            part == part_kind::tab ? accessibility_role::tab : accessibility_role::option,
                            parent);
                    made.selected = number == static_cast<int>(std::lround(owner_value(*owner)));
                    children(source, &source, m_tree.nodes.size() - 1);
                    return;
                }
                case part_kind::row:
                    add(source, entry, accessibility_role::list_item, parent);
                    children(source, &source, m_tree.nodes.size() - 1);
                    return;
                case part_kind::none:
                    break;
                }
                const std::optional<accessibility_role> role = role_of(source);
                if (!role)
                {
                    children(source, &source, parent);
                    return;
                }
                accessibility_node& made = add(source, entry, *role, parent);
                if (made.role == accessibility_role::text && made.name.empty())
                {
                    // A text with nothing to say is no node, but what it holds (a named image) goes under its parent.
                    m_tree.nodes.pop_back();
                    detach(parent);
                    children(source, &source, parent);
                    return;
                }
                if (entry != nullptr)
                {
                    describe_value(source, *entry, made);
                }
                children(source, &source, m_tree.nodes.size() - 1);
            }

            void children(const ui::widget& source, const ui::widget* owner, std::size_t parent)
            {
                for (const ui::widget& child : source.children)
                {
                    visit(child, owner, parent);
                }
            }

            static std::optional<accessibility_role> role_of(const ui::widget& source)
            {
                using kind = ui::widget_kind;
                switch (source.kind)
                {
                case kind::label:
                    return accessibility_role::text;
                case kind::button:
                    return accessibility_role::button;
                case kind::toggle:
                    return accessibility_role::checkbox;
                case kind::slider:
                    return accessibility_role::slider;
                case kind::progress_bar:
                    return accessibility_role::progress_bar;
                case kind::text_field:
                    return accessibility_role::text_field;
                case kind::list_view:
                    return accessibility_role::list;
                case kind::tab_view:
                    return accessibility_role::tab_list;
                case kind::dropdown:
                    return accessibility_role::combo_box;
                case kind::dialog:
                    return accessibility_role::dialog;
                case kind::image:
                    return source.accessible_name.empty()
                               ? std::nullopt
                               : std::optional<accessibility_role>{accessibility_role::image};
                case kind::group:
                case kind::panel:
                case kind::scroll_view:
                case kind::shape:
                    return source.accessible_name.empty()
                               ? std::nullopt
                               : std::optional<accessibility_role>{accessibility_role::group};
                }
                return std::nullopt;
            }

            accessibility_node& add(const ui::widget& source,
                                    const ui_document_state::widget_entry* entry,
                                    accessibility_role role,
                                    std::size_t parent)
            {
                accessibility_node made;
                made.id = mix(m_key, source.name);
                made.role = role;
                made.widget = source.name;
                made.name = name_of(source);
                made.description = description_of(source, made.name);
                made.parent = parent;
                if (entry != nullptr)
                {
                    made.disabled = (entry->states & ui::widget_state::disabled) != 0;
                    made.focused = (entry->states & ui::widget_state::focus) != 0;
                    made.selected = (entry->states & ui::widget_state::selected) != 0;
                    made.focusable = ui::is_interactive(source.kind) && !made.disabled;
                    // To the pixel: a widget easing by fractions of one tells a reader nothing new.
                    const ui::rect bounds = entry->rect.resolve(m_area);
                    made.bounds_min = {std::round(bounds.min.x), std::round(bounds.min.y)};
                    made.bounds_max = {std::round(bounds.max.x), std::round(bounds.max.y)};
                }
                const std::size_t index = m_tree.nodes.size();
                m_tree.nodes.push_back(std::move(made));
                if (parent == npos)
                {
                    m_tree.roots.push_back(index);
                }
                else
                {
                    m_tree.nodes[parent].children.push_back(index);
                }
                return m_tree.nodes.back();
            }

            // Takes back the last child @ref add gave @p parent, for a node it removed again.
            void detach(std::size_t parent)
            {
                if (parent == npos)
                {
                    m_tree.roots.pop_back();
                }
                else
                {
                    m_tree.nodes[parent].children.pop_back();
                }
            }

            void describe_value(const ui::widget& source,
                                const ui_document_state::widget_entry& entry,
                                accessibility_node& made) const
            {
                switch (source.kind)
                {
                case ui::widget_kind::slider:
                case ui::widget_kind::progress_bar:
                {
                    const ui::value_range range = ui::range_of(source);
                    made.has_range = true;
                    made.number = m_document.value(entry);
                    made.min = range.min;
                    made.max = range.max;
                    made.step = range.step;
                    made.value = number_text(made.number);
                    break;
                }
                case ui::widget_kind::toggle:
                    made.checked = m_document.value(entry) >= 0.5f;
                    break;
                case ui::widget_kind::dropdown:
                {
                    made.expanded = entry.open;
                    // The dropdown is selected while it is open; a reader hears it as expanded.
                    made.selected = false;
                    const int chosen = static_cast<int>(std::lround(m_document.value(entry)));
                    if (const ui::widget* option = ui::find_widget(
                            m_document.doc, ui::part_name(source.name, "option_" + std::to_string(chosen))))
                    {
                        made.value = name_of(*option);
                    }
                    break;
                }
                case ui::widget_kind::text_field:
                    if (!source.password)
                    {
                        made.value = m_document.text(entry);
                    }
                    break;
                default:
                    break;
                }
            }

            static std::uint64_t revision_of(const accessibility_tree& tree)
            {
                std::uint64_t hash = k_fnv_offset;
                for (const accessibility_node& node : tree.nodes)
                {
                    hash = mix_value(hash, node.id);
                    hash = mix_value(hash, node.role);
                    hash = mix(hash, node.name);
                    hash = mix(hash, node.description);
                    hash = mix(hash, node.value);
                    hash = mix_float(hash, node.number);
                    hash = mix_float(hash, node.min);
                    hash = mix_float(hash, node.max);
                    hash = mix_float(hash, node.step);
                    const std::array<bool, 7> flags{node.has_range,
                                                    node.disabled,
                                                    node.focused,
                                                    node.selected,
                                                    node.checked,
                                                    node.expanded,
                                                    node.focusable};
                    for (const bool flag : flags)
                    {
                        hash = mix_value(hash, static_cast<unsigned char>(flag ? 1 : 0));
                    }
                    hash = mix_value(hash, node.parent);
                    hash = mix_float(hash, node.bounds_min.x);
                    hash = mix_float(hash, node.bounds_min.y);
                    hash = mix_float(hash, node.bounds_max.x);
                    hash = mix_float(hash, node.bounds_max.y);
                }
                return mix_value(hash, tree.focused);
            }

            const ui_document_state& m_document;
            std::uint64_t m_key;
            const accessibility_text& m_text;
            ui::rect m_area;
            std::map<std::string, std::size_t, std::less<>> m_entries;
            accessibility_tree m_tree;
        };
    } // namespace

    std::string_view accessibility_role_name(accessibility_role role)
    {
        switch (role)
        {
        case accessibility_role::group:
            return "group";
        case accessibility_role::text:
            return "text";
        case accessibility_role::image:
            return "image";
        case accessibility_role::button:
            return "button";
        case accessibility_role::checkbox:
            return "checkbox";
        case accessibility_role::slider:
            return "slider";
        case accessibility_role::progress_bar:
            return "progress_bar";
        case accessibility_role::text_field:
            return "text_field";
        case accessibility_role::list:
            return "list";
        case accessibility_role::list_item:
            return "list_item";
        case accessibility_role::tab_list:
            return "tab_list";
        case accessibility_role::tab:
            return "tab";
        case accessibility_role::combo_box:
            return "combo_box";
        case accessibility_role::option:
            return "option";
        case accessibility_role::dialog:
            return "dialog";
        }
        return "group";
    }

    const accessibility_node* accessibility_tree::find(std::uint64_t id) const
    {
        const auto found =
            std::find_if(nodes.begin(), nodes.end(), [id](const accessibility_node& node) { return node.id == id; });
        return found != nodes.end() ? &*found : nullptr;
    }

    const accessibility_node* accessibility_tree::find_widget(std::string_view widget) const
    {
        const auto found = std::find_if(
            nodes.begin(), nodes.end(), [widget](const accessibility_node& node) { return node.widget == widget; });
        return found != nodes.end() ? &*found : nullptr;
    }

    accessibility_tree build_accessibility_tree(const ui_document_state& document,
                                                std::uint64_t document_key,
                                                const accessibility_text& text)
    {
        return builder{document, document_key, text}.build();
    }

    void append_accessibility_tree(accessibility_tree& into, const accessibility_tree& tree)
    {
        // A document that shows nothing to tell adds nothing, its revision included.
        if (tree.nodes.empty())
        {
            return;
        }
        const std::size_t offset = into.nodes.size();
        const auto moved = [offset](std::size_t index) { return index == npos ? npos : index + offset; };
        for (accessibility_node node : tree.nodes)
        {
            node.parent = moved(node.parent);
            for (std::size_t& child : node.children)
            {
                child = moved(child);
            }
            into.nodes.push_back(std::move(node));
        }
        for (const std::size_t root : tree.roots)
        {
            into.roots.push_back(moved(root));
        }
        for (const std::size_t focusable : tree.focus_order)
        {
            into.focus_order.push_back(moved(focusable));
        }
        if (into.focused == npos)
        {
            into.focused = moved(tree.focused);
        }
        into.revision = mix_value(into.revision == 0 ? k_fnv_offset : into.revision, tree.revision);
    }

    accessibility_tree collect_accessibility_tree(scene_manager& scenes,
                                                  const ui_screens* screens,
                                                  const localization* strings,
                                                  std::vector<accessibility_target>* targets)
    {
        accessibility_text text;
        if (strings != nullptr)
        {
            text = [strings](std::string_view key) { return strings->text(key); };
        }
        accessibility_tree out;
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scenes.scene_at(index).each<ui_document_component>(
                [&](node& holder, ui_document_component& component)
                {
                    const node_handle handle = holder.handle();
                    for (std::size_t slot = 0; slot < component.documents.size(); ++slot)
                    {
                        ui_document_state& document = *component.documents[slot];
                        // A hidden anchored document (a nameplate behind the camera) shows nothing to tell, as it
                        // takes no pointer or focus.
                        if (document.closed || (document.anchor && !document.anchor->shown) ||
                            (screens != nullptr && !screens->accepts(document)))
                        {
                            continue;
                        }
                        // The document is its holder node, as long as that lives, and its place there.
                        std::uint64_t key = mix_value(k_fnv_offset, handle.slot);
                        key = mix_value(key, handle.generation);
                        key = mix_value(key, slot);
                        const accessibility_tree tree = build_accessibility_tree(document, key, text);
                        if (targets != nullptr)
                        {
                            for (const accessibility_node& node : tree.nodes)
                            {
                                targets->push_back({&document, node.widget});
                            }
                        }
                        append_accessibility_tree(out, tree);
                    }
                });
        }
        return out;
    }
} // namespace runtime
