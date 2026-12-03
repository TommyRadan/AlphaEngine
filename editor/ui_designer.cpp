// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <editor/ui_designer.hpp>

#include <algorithm>
#include <set>
#include <utility>

#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/ui/layout_rect.hpp>

namespace editor
{
    namespace
    {
        namespace ui = rendering_engine::ui;
        namespace math = core::math;

        // The list holding the widget at @p path (the top level for a one-index path), or nullptr.
        std::vector<ui::widget>* siblings_of(ui::document& doc, const widget_path& path)
        {
            if (path.empty())
            {
                return nullptr;
            }
            if (path.size() == 1)
            {
                return &doc.widgets;
            }
            ui::widget* parent = ui::widget_at(doc, widget_path{path.begin(), path.end() - 1});
            return parent != nullptr ? &parent->children : nullptr;
        }

        void collect_names(const std::vector<ui::widget>& widgets, std::set<std::string>& names)
        {
            for (const ui::widget& entry : widgets)
            {
                names.insert(entry.name);
                collect_names(entry.children, names);
            }
        }

        // Renames @p entry and its subtree to names neither @p names nor each other hold, adding them to @p names.
        void rename_apart(ui::widget& entry, std::set<std::string>& names)
        {
            std::string base = entry.name;
            // A name ending in "_<digits>" counts on from its stem.
            if (const std::size_t underscore = base.rfind('_');
                underscore != std::string::npos && underscore + 1 < base.size() &&
                std::all_of(base.begin() + static_cast<std::ptrdiff_t>(underscore) + 1,
                            base.end(),
                            [](char c) { return c >= '0' && c <= '9'; }))
            {
                base.resize(underscore);
            }
            for (int number = 1; names.count(entry.name) != 0; ++number)
            {
                entry.name = base + "_" + std::to_string(number);
            }
            names.insert(entry.name);
            for (ui::widget& child : entry.children)
            {
                rename_apart(child, names);
            }
        }

        bool write_document(const ui::document& doc, const std::string& path, std::string& error)
        {
            std::string write_error;
            if (!core::default_vfs().write_text_file(
                    core::os::utf8_path(path), ui::serialize_document(doc), &write_error))
            {
                error = "'" + path + "' could not be written: " + write_error;
                return false;
            }
            return true;
        }

    } // namespace

    void ui_designer::reset()
    {
        *this = ui_designer{};
    }

    bool ui_designer::open(const std::string& path, std::string& error)
    {
        std::string text;
        std::string read_error;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &read_error))
        {
            error = "'" + path + "' could not be read: " + read_error;
            return false;
        }
        std::optional<ui::document> doc = ui::parse_document(text, read_error);
        if (!doc)
        {
            error = "'" + path + "' is not a UI document: " + read_error;
            return false;
        }
        reset();
        m_doc = std::move(*doc);
        m_path = path;
        return true;
    }

    bool ui_designer::save(std::string& error)
    {
        if (m_path.empty())
        {
            error = "the document has no file yet: save it as one";
            return false;
        }
        return save_as(m_path, error);
    }

    bool ui_designer::save_as(const std::string& path, std::string& error)
    {
        if (path.empty())
        {
            error = "no file to save to";
            return false;
        }
        if (!write_document(m_doc, path, error))
        {
            return false;
        }
        m_path = path;
        m_saved_state = m_state;
        return true;
    }

    ui::document& ui_designer::modify()
    {
        if (!m_open_change)
        {
            m_undo.push_back(m_doc);
            m_undo_states.push_back(m_state);
            m_redo.clear();
            m_redo_states.clear();
            m_state = m_next_state++;
            m_open_change = true;
        }
        return m_doc;
    }

    void ui_designer::undo()
    {
        if (m_undo.empty())
        {
            return;
        }
        m_redo.push_back(std::move(m_doc));
        m_redo_states.push_back(m_state);
        m_doc = std::move(m_undo.back());
        m_state = m_undo_states.back();
        m_undo.pop_back();
        m_undo_states.pop_back();
        m_open_change = false;
        select(m_selection);
    }

    void ui_designer::redo()
    {
        if (m_redo.empty())
        {
            return;
        }
        m_undo.push_back(std::move(m_doc));
        m_undo_states.push_back(m_state);
        m_doc = std::move(m_redo.back());
        m_state = m_redo_states.back();
        m_redo.pop_back();
        m_redo_states.pop_back();
        m_open_change = false;
        select(m_selection);
    }

    void ui_designer::select(const widget_path& path)
    {
        m_selection = ui::widget_at(m_doc, path) != nullptr ? path : widget_path{};
    }

    const ui::widget* ui_designer::selected() const
    {
        return m_selection.empty() ? nullptr : ui::widget_at(m_doc, m_selection);
    }

    void ui_designer::add_widget(ui::widget_kind kind)
    {
        ui::widget entry;
        entry.kind = kind;
        entry.name = unique_name(ui::kind_name(kind));
        if (kind == ui::widget_kind::label)
        {
            entry.text = "Label";
            entry.rect.size = math::vec2{100.0f, 24.0f};
        }

        const widget_path parent = m_selection;
        ui::document& doc = modify();
        std::vector<ui::widget>* list = &doc.widgets;
        if (ui::widget* holder = ui::widget_at(doc, parent); holder != nullptr && !parent.empty())
        {
            list = &holder->children;
        }
        list->push_back(std::move(entry));
        widget_path path = parent;
        path.push_back(list->size() - 1);
        settle();
        select(path);
    }

    void ui_designer::remove_selected()
    {
        if (selected() == nullptr)
        {
            return;
        }
        const widget_path path = m_selection;
        std::vector<ui::widget>* list = siblings_of(modify(), path);
        list->erase(list->begin() + static_cast<std::ptrdiff_t>(path.back()));
        settle();
        m_selection.clear();
    }

    void ui_designer::duplicate_selected()
    {
        const ui::widget* source = selected();
        if (source == nullptr)
        {
            return;
        }
        ui::widget copy = *source;
        std::set<std::string> names;
        collect_names(m_doc.widgets, names);
        rename_apart(copy, names);

        widget_path path = m_selection;
        std::vector<ui::widget>* list = siblings_of(modify(), path);
        list->insert(list->begin() + static_cast<std::ptrdiff_t>(path.back()) + 1, std::move(copy));
        settle();
        ++path.back();
        select(path);
    }

    bool ui_designer::move_selected(int delta)
    {
        if (selected() == nullptr || delta == 0)
        {
            return false;
        }
        const std::size_t count = siblings_of(m_doc, m_selection)->size();
        const auto from = static_cast<std::ptrdiff_t>(m_selection.back());
        const std::ptrdiff_t to = std::clamp<std::ptrdiff_t>(from + delta, 0, static_cast<std::ptrdiff_t>(count) - 1);
        if (to == from)
        {
            return false;
        }
        std::vector<ui::widget>* list = siblings_of(modify(), m_selection);
        ui::widget moved = std::move((*list)[static_cast<std::size_t>(from)]);
        list->erase(list->begin() + from);
        list->insert(list->begin() + to, std::move(moved));
        settle();
        m_selection.back() = static_cast<std::size_t>(to);
        return true;
    }

    bool ui_designer::move_widget(const widget_path& from, const widget_path& parent, std::size_t index)
    {
        if (ui::widget_at(m_doc, from) == nullptr || (!parent.empty() && ui::widget_at(m_doc, parent) == nullptr))
        {
            return false;
        }
        // The parent may not be the moved widget or lie below it.
        if (parent.size() >= from.size() && std::equal(from.begin(), from.end(), parent.begin()))
        {
            return false;
        }

        // Taking the widget out moves a later sibling of it one place up: the parent, when it is one or lies
        // below one, and the index, when the parent's children are the widget's siblings.
        const widget_path old_parent{from.begin(), from.end() - 1};
        widget_path target = parent;
        if (target.size() >= from.size() && std::equal(old_parent.begin(), old_parent.end(), target.begin()) &&
            target[old_parent.size()] > from.back())
        {
            --target[old_parent.size()];
        }
        if (parent == old_parent && index > from.back())
        {
            --index;
        }

        ui::document& doc = modify();
        std::vector<ui::widget>* source_list = siblings_of(doc, from);
        ui::widget moved = std::move((*source_list)[from.back()]);
        source_list->erase(source_list->begin() + static_cast<std::ptrdiff_t>(from.back()));
        std::vector<ui::widget>* target_list = target.empty() ? &doc.widgets : &ui::widget_at(doc, target)->children;
        index = std::min(index, target_list->size());
        target_list->insert(target_list->begin() + static_cast<std::ptrdiff_t>(index), std::move(moved));
        settle();
        target.push_back(index);
        select(target);
        return true;
    }

    bool ui_designer::rename_selected(const std::string& name, std::string& error)
    {
        const ui::widget* current = selected();
        if (current == nullptr)
        {
            error = "no widget is selected";
            return false;
        }
        if (name.empty())
        {
            error = "a widget's name is not empty";
            return false;
        }
        if (name == current->name)
        {
            return true;
        }
        if (ui::find_widget(m_doc, name) != nullptr)
        {
            error = "another widget is named '" + name + "'";
            return false;
        }
        ui::widget_at(modify(), m_selection)->name = name;
        settle();
        return true;
    }

    std::string ui_designer::unique_name(std::string_view base) const
    {
        for (int number = 1;; ++number)
        {
            std::string name = std::string{base} + "_" + std::to_string(number);
            if (ui::find_widget(m_doc, name) == nullptr)
            {
                return name;
            }
        }
    }

    std::optional<widget_path> ui_designer::hit_test(const math::vec2& drawable_size, const math::vec2& point) const
    {
        const ui::rect drawable = ui::drawable_rect(drawable_size);
        const std::vector<ui::placed_widget> placed = ui::place_document(m_doc);
        for (auto entry = placed.rbegin(); entry != placed.rend(); ++entry)
        {
            if (entry->clip && !entry->clip->resolve(drawable).contains(point))
            {
                continue;
            }
            if (entry->rect.contains(drawable, point))
            {
                return entry->path;
            }
        }
        return std::nullopt;
    }
} // namespace editor
