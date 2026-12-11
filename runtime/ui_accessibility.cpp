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
#include <rendering_engine/ui/layout_rect.hpp>
#include <rendering_engine/ui/stylesheet.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_document_component.hpp>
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

        // The parts a widget draws itself with, which are no nodes and hold none.
        constexpr std::array<std::string_view, 12> k_drawn_parts{"text",
                                                                 "check",
                                                                 "track",
                                                                 "fill",
                                                                 "thumb",
                                                                 "scrollbar",
                                                                 "scroll_thumb",
                                                                 "selection",
                                                                 "composition",
                                                                 "caret",
                                                                 "tooltip",
                                                                 "tooltip_text"};

        // The parts that hold children of the widget, which pass them through.
        constexpr std::array<std::string_view, 6> k_holding_parts{
            "viewport", "content", "pages", "tabs", "options", "box"};

        // The part of @p owner that a widget named @p name is ("thumb" of "volume/thumb"), or empty.
        std::string_view part_of(std::string_view name, std::string_view owner)
        {
            if (owner.empty() || name.size() <= owner.size() + 1 || !name.starts_with(owner) ||
                name[owner.size()] != '/')
            {
                return {};
            }
            const std::string_view part = name.substr(owner.size() + 1);
            return part.find('/') == std::string_view::npos ? part : std::string_view{};
        }

        bool listed(std::span<const std::string_view> names, std::string_view name)
        {
            return std::find(names.begin(), names.end(), name) != names.end();
        }

        // The number after @p prefix in @p part ("tab_2" after "tab_"), or -1.
        int numbered(std::string_view part, std::string_view prefix)
        {
            if (!part.starts_with(prefix) || part.size() == prefix.size())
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
                    visit(top, {}, npos);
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

            // The name a reader gives @p source: its accessible name, its text key's text, else its text.
            std::string name_of(const ui::widget& source) const
            {
                if (!source.accessible_name.empty())
                {
                    return source.accessible_name;
                }
                if (!source.text_key.empty() && m_text)
                {
                    return m_text(source.text_key);
                }
                return source.rich ? plain(source.text) : source.text;
            }

            static std::string description_of(const ui::widget& source)
            {
                if (!source.accessible_description.empty())
                {
                    return source.accessible_description;
                }
                if (!source.tooltip.empty())
                {
                    return source.tooltip;
                }
                return source.kind == ui::widget_kind::text_field ? source.placeholder : std::string{};
            }

            // The value of @p owner, the widget whose parts are being visited; 0 for none.
            float owner_value(std::string_view owner) const
            {
                const ui_document_state::widget_entry* entry = entry_of(std::string{owner});
                return entry != nullptr ? m_document.value(*entry) : 0.0f;
            }

            void visit(const ui::widget& source, std::string_view owner, std::size_t parent)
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
                const std::string_view part = part_of(source.name, owner);
                if (!part.empty())
                {
                    if (listed(k_drawn_parts, part))
                    {
                        return;
                    }
                    const int tab = numbered(part, "tab_");
                    const int option = numbered(part, "option_");
                    if (tab >= 0 || option >= 0)
                    {
                        const int selected = static_cast<int>(std::lround(owner_value(owner)));
                        accessibility_node& made =
                            add(source, entry, tab >= 0 ? accessibility_role::tab : accessibility_role::option, parent);
                        made.selected = (tab >= 0 ? tab : option) == selected;
                        children(source, std::string_view{source.name}, m_tree.nodes.size() - 1);
                        return;
                    }
                    if (numbered(part, "row_") >= 0)
                    {
                        add(source, entry, accessibility_role::list_item, parent);
                        children(source, std::string_view{source.name}, m_tree.nodes.size() - 1);
                        return;
                    }
                    // A part that holds the widget's children (and any part this tree does not know) passes them.
                    children(source, owner, parent);
                    return;
                }
                const std::optional<accessibility_role> role = role_of(source);
                if (!role)
                {
                    children(source, std::string_view{source.name}, parent);
                    return;
                }
                accessibility_node& made = add(source, entry, *role, parent);
                if (made.role == accessibility_role::text && made.name.empty())
                {
                    m_tree.nodes.pop_back();
                    detach(parent);
                    return;
                }
                if (entry != nullptr)
                {
                    describe_value(source, *entry, made);
                }
                children(source, std::string_view{source.name}, m_tree.nodes.size() - 1);
            }

            void children(const ui::widget& source, std::string_view owner, std::size_t parent)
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
                made.description = description_of(source);
                made.parent = parent;
                if (entry != nullptr)
                {
                    made.disabled = (entry->states & ui::widget_state::disabled) != 0;
                    made.focused = (entry->states & ui::widget_state::focus) != 0;
                    made.selected = (entry->states & ui::widget_state::selected) != 0;
                    made.focusable = ui::is_interactive(source.kind) && !made.disabled;
                    const ui::rect bounds = entry->rect.resolve(m_area);
                    made.bounds_min = bounds.min;
                    made.bounds_max = bounds.max;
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
                        made.value = option->text;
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

    accessibility_tree
    collect_accessibility_tree(scene_manager& scenes, const ui_screens* screens, const localization* strings)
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
                        const ui_document_state& document = *component.documents[slot];
                        if (document.closed || (screens != nullptr && !screens->accepts(document)))
                        {
                            continue;
                        }
                        // The document is its holder node, as long as that lives, and its place there.
                        std::uint64_t key = mix_value(k_fnv_offset, handle.slot);
                        key = mix_value(key, handle.generation);
                        key = mix_value(key, slot);
                        append_accessibility_tree(out, build_accessibility_tree(document, key, text));
                    }
                });
        }
        return out;
    }
} // namespace runtime
