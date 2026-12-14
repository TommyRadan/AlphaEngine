// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ui"

#include <runtime/ui_reload.hpp>

#include <algorithm>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/ui/stylesheet.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_instance.hpp>

namespace runtime
{
    namespace
    {
        namespace ui = rendering_engine::ui;

        bool ends_with(std::string_view text, std::string_view ending)
        {
            return text.size() >= ending.size() && text.substr(text.size() - ending.size()) == ending;
        }

        // Whether @p a and @p b hold the same widgets, by name and kind, under the same parents, in the same order.
        bool same_shape(const std::vector<ui::widget>& a, const std::vector<ui::widget>& b)
        {
            if (a.size() != b.size())
            {
                return false;
            }
            for (std::size_t index = 0; index < a.size(); ++index)
            {
                if (a[index].name != b[index].name || a[index].kind != b[index].kind ||
                    !same_shape(a[index].children, b[index].children))
                {
                    return false;
                }
            }
            return true;
        }

        // What the player and the game changed in @p live, carried over to @p fresh of the same shape: each widget's
        // value, with the parts it sizes, a list's item count and a text field's text.
        void carry_state(const std::vector<ui::widget>& live, std::vector<ui::widget>& fresh)
        {
            for (std::size_t index = 0; index < live.size(); ++index)
            {
                const ui::widget& before = live[index];
                ui::widget& after = fresh[index];
                if (before.value.has_value() && before.value != after.value)
                {
                    ui::set_widget_value(after, *before.value);
                }
                if (before.kind == ui::widget_kind::list_view && before.items != after.items)
                {
                    ui::set_list_items(after, before.items.value_or(0));
                }
                if (before.kind == ui::widget_kind::text_field)
                {
                    after.text = before.text;
                }
                carry_state(before.children, after.children);
            }
        }

        // Every widget of a tree by name, with its classes as the document gives them.
        void collect(const std::vector<ui::widget>& widgets, std::vector<const ui::widget*>& out)
        {
            for (const ui::widget& entry : widgets)
            {
                out.push_back(&entry);
                collect(entry.children, out);
            }
        }

        const ui::widget* named(const std::vector<const ui::widget*>& widgets, std::string_view name)
        {
            const auto found = std::find_if(
                widgets.begin(), widgets.end(), [name](const ui::widget* each) { return each->name == name; });
            return found != widgets.end() ? *found : nullptr;
        }

        template<typename Visit>
        void each_document(scene& target, const Visit& visit)
        {
            target.each<ui_document_component>(
                [&visit](node&, ui_document_component& component)
                {
                    for (const std::shared_ptr<ui_document_state>& state : component.documents)
                    {
                        if (state != nullptr)
                        {
                            visit(*state);
                        }
                    }
                });
        }

        // The files a live document reads: its own, its stylesheets and its theme.
        void watched_files(const ui_document_state& state, std::vector<std::string>& files)
        {
            const auto add = [&files](const std::string& path)
            {
                if (!path.empty() && std::find(files.begin(), files.end(), path) == files.end())
                {
                    files.push_back(path);
                }
            };
            add(state.source);
            for (const std::string& path : state.doc.stylesheets)
            {
                add(path);
            }
            add(state.theme_path);
        }
    } // namespace

    bool reload_ui_document(ui_document_state& state, const ui::document& read)
    {
        // A live document holds its widgets' parts, as instantiation adds them.
        ui::document fresh = ui::expand_widgets(read);
        if (!same_shape(state.doc.widgets, fresh.widgets) || !state.row_lists.empty())
        {
            return false;
        }
        carry_state(state.doc.widgets, fresh.widgets);
        std::vector<const ui::widget*> before;
        std::vector<const ui::widget*> after;
        collect(state.doc.widgets, before);
        collect(fresh.widgets, after);
        for (ui_document_state::widget_entry& entry : state.widgets)
        {
            const ui::widget* old_widget = named(before, entry.name);
            const ui::widget* new_widget = named(after, entry.name);
            if (old_widget == nullptr || new_widget == nullptr)
            {
                continue;
            }
            // The document's classes now, then the classes code added beyond the document's before.
            const std::vector<std::string> old_classes = ui::widget_classes(*old_widget);
            std::vector<std::string> classes = ui::widget_classes(*new_widget);
            for (const std::string& name : entry.classes)
            {
                if (std::find(old_classes.begin(), old_classes.end(), name) == old_classes.end() &&
                    std::find(classes.begin(), classes.end(), name) == classes.end())
                {
                    classes.push_back(name);
                }
            }
            entry.classes = std::move(classes);
            entry.bindings = new_widget->bindings;
            entry.binding_reported = 0;
        }
        // A stylesheet the new document lists that the old one did not is read now; the rest are kept.
        std::vector<std::shared_ptr<const ui::stylesheet>> sheets;
        sheets.reserve(fresh.stylesheets.size());
        for (const std::string& path : fresh.stylesheets)
        {
            const auto kept = std::find(state.doc.stylesheets.begin(), state.doc.stylesheets.end(), path);
            if (kept != state.doc.stylesheets.end() &&
                static_cast<std::size_t>(kept - state.doc.stylesheets.begin()) < state.stylesheets.size())
            {
                sheets.push_back(state.stylesheets[static_cast<std::size_t>(kept - state.doc.stylesheets.begin())]);
                continue;
            }
            std::string error;
            std::shared_ptr<const ui::stylesheet> sheet = load_ui_stylesheet(path, error);
            if (sheet == nullptr)
            {
                LOG_WRN("ui reload: '%s': stylesheet '%s' did not load: %s",
                        state.source.c_str(),
                        path.c_str(),
                        error.c_str());
            }
            sheets.push_back(std::move(sheet));
        }
        state.doc = std::move(fresh);
        state.stylesheets = std::move(sheets);
        state.dirty = true;
        state.laid_out = false;
        state.model_revision = 0;
        // The parts placed outside the file: a scrolled view's for its offset and a list's rows for the items in view
        // (each bound again), an open dropdown's options, a text field's text and whether it is empty.
        for (ui_document_state::widget_entry& entry : state.widgets)
        {
            if (ui::is_scrollable(entry.kind))
            {
                entry.rows.clear();
                state.scroll_by(entry, 0.0f);
            }
            if (entry.kind == ui::widget_kind::dropdown && entry.open)
            {
                if (ui::widget* source = ui::find_widget(state.doc, entry.name))
                {
                    ui::set_dropdown_open(*source, true);
                }
            }
            if (entry.edit != nullptr)
            {
                state.place_text_field(entry);
            }
        }
        return true;
    }

    namespace
    {
        // Reads @p path, a stylesheet or a document, and applies it to those of @p states that use it.
        ui_reload_report reload_documents(const std::vector<ui_document_state*>& states, const std::string& path)
        {
            ui_reload_report report;
            std::string error;
            if (ends_with(path, ".uistyle"))
            {
                const bool used =
                    std::any_of(states.begin(),
                                states.end(),
                                [&path](const ui_document_state* state)
                                {
                                    return state->theme_path == path || std::find(state->doc.stylesheets.begin(),
                                                                                  state->doc.stylesheets.end(),
                                                                                  path) != state->doc.stylesheets.end();
                                });
                if (!used)
                {
                    return report;
                }
                const std::shared_ptr<const ui::stylesheet> sheet = load_ui_stylesheet(path, error);
                if (sheet == nullptr)
                {
                    LOG_WRN("ui reload: stylesheet '%s' did not load, so nothing was reloaded: %s",
                            path.c_str(),
                            error.c_str());
                    return report;
                }
                for (ui_document_state* state : states)
                {
                    bool took = false;
                    for (std::size_t index = 0; index < state->doc.stylesheets.size(); ++index)
                    {
                        if (state->doc.stylesheets[index] == path && index < state->stylesheets.size())
                        {
                            state->stylesheets[index] = sheet;
                            took = true;
                        }
                    }
                    if (state->theme_path == path)
                    {
                        state->theme = sheet;
                        took = true;
                    }
                    if (took)
                    {
                        state->dirty = true;
                        state->laid_out = false;
                        ++report.stylesheets;
                    }
                }
                return report;
            }
            std::optional<ui::document> fresh;
            bool read = false;
            for (ui_document_state* state : states)
            {
                if (state->source != path)
                {
                    continue;
                }
                if (!read)
                {
                    read = true;
                    fresh = load_ui_document(path, error);
                    if (!fresh.has_value())
                    {
                        LOG_WRN("ui reload: document '%s' did not load, so nothing was reloaded: %s",
                                path.c_str(),
                                error.c_str());
                    }
                }
                if (!fresh.has_value())
                {
                    break;
                }
                if (reload_ui_document(*state, *fresh))
                {
                    ++report.documents;
                }
                else
                {
                    ++report.refused;
                }
            }
            if (report.refused > 0)
            {
                LOG_WRN("ui reload: '%s' changed its widgets, so %zu live instance(s) of it kept the old ones until "
                        "instantiated again",
                        path.c_str(),
                        report.refused);
            }
            return report;
        }
    } // namespace

    ui_reload_report reload_ui_file(scene& target, const std::string& path)
    {
        std::vector<ui_document_state*> states;
        each_document(target, [&states](ui_document_state& state) { states.push_back(&state); });
        return reload_documents(states, path);
    }

    ui_reload_report reload_ui_file(scene_manager& scenes, const std::string& path)
    {
        std::vector<ui_document_state*> states;
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            each_document(scenes.scene_at(index), [&states](ui_document_state& state) { states.push_back(&state); });
        }
        return reload_documents(states, path);
    }

    ui_file_watcher::ui_file_watcher(std::filesystem::path root) : m_root(std::move(root)) {}

    ui_reload_report ui_file_watcher::poll(scene_manager& scenes)
    {
        // The live documents, and of them those an earlier poll saw: a document instantiated since was read from its
        // file as it is now, and the state code gave it since is not to be lost to a reload.
        std::vector<std::shared_ptr<ui_document_state>> live;
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scenes.scene_at(index).each<ui_document_component>(
                [&live](node&, ui_document_component& component)
                {
                    for (const std::shared_ptr<ui_document_state>& state : component.documents)
                    {
                        if (state != nullptr)
                        {
                            live.push_back(state);
                        }
                    }
                });
        }
        std::vector<ui_document_state*> known;
        std::vector<std::string> files;
        for (const std::shared_ptr<ui_document_state>& state : live)
        {
            watched_files(*state, files);
            const bool seen =
                std::any_of(m_seen.begin(),
                            m_seen.end(),
                            [&state](const std::weak_ptr<ui_document_state>& each) { return each.lock() == state; });
            if (seen)
            {
                known.push_back(state.get());
            }
        }
        m_seen.assign(live.begin(), live.end());

        // A file no live document reads any more is forgotten, to be noted afresh when one reads it again.
        std::erase_if(m_times,
                      [&files](const auto& entry)
                      { return std::find(files.begin(), files.end(), entry.first) == files.end(); });

        ui_reload_report total;
        for (const std::string& path : files)
        {
            std::error_code error;
            const std::filesystem::file_time_type time =
                std::filesystem::last_write_time(m_root / core::os::utf8_path(path), error);
            if (error)
            {
                continue;
            }
            const auto [entry, fresh] = m_times.try_emplace(path, time);
            if (fresh || entry->second == time)
            {
                continue;
            }
            entry->second = time;
            const ui_reload_report report = reload_documents(known, path);
            if (report.applied() > 0)
            {
                LOG_INF("ui reload: %s changed: %zu document(s) restyled in place", path.c_str(), report.applied());
            }
            total.documents += report.documents;
            total.stylesheets += report.stylesheets;
            total.refused += report.refused;
        }
        return total;
    }
} // namespace runtime
