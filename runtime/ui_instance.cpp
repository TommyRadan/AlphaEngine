// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ui"

#include <runtime/ui_instance.hpp>

#include <algorithm>
#include <exception>
#include <memory>
#include <string_view>
#include <unordered_map>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/ui/label.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/text_edit.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/localization.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

namespace runtime
{
    namespace
    {
        namespace ui = rendering_engine::ui;

        // Whether @p services can build a widget's element: a device to upload to, the renderer's ui materials,
        // which it has from its init on, and the asset cache fonts load through.
        bool can_draw(const engine_services* services)
        {
            return services != nullptr && services->gpu != nullptr && services->renderer != nullptr &&
                   services->renderer->materials().is_initialized() && services->assets != nullptr;
        }

        std::unique_ptr<ui::element> make_panel(const engine_services& services, const ui::placed_widget& placed)
        {
            auto panel = std::make_unique<ui::panel>(
                *services.gpu, &services.renderer->get_ui_material(), placed.source->rect.size);
            panel->set_rect(placed.rect);
            panel->set_color(placed.color);
            return panel;
        }

        std::unique_ptr<ui::element> make_label(const engine_services& services,
                                                const ui::placed_widget& placed,
                                                const ui_instantiate_options& options,
                                                ui_document_state::widget_entry& entry)
        {
            const std::string& font = placed.font.empty() ? options.font : placed.font;
            if (font.empty())
            {
                LOG_DBG("label '%s' has no font, so it is built without text", placed.source->name.c_str());
                return nullptr;
            }
            std::shared_ptr<rendering_engine::font_asset> face;
            try
            {
                face = services.assets->load_font(core::os::utf8_path(font));
            }
            catch (const std::exception& error)
            {
                LOG_WRN(
                    "label '%s': font '%s' did not load: %s", placed.source->name.c_str(), font.c_str(), error.what());
                return nullptr;
            }
            if (face == nullptr)
            {
                LOG_WRN("label '%s': font '%s' did not load", placed.source->name.c_str(), font.c_str());
                return nullptr;
            }
            // A label with a text key is laid out once, with the key's text in
            // the current locale rather than the designer's text.
            const std::string& key = placed.source->text_key;
            const std::string text = !key.empty() && services.localization != nullptr ? services.localization->text(key)
                                                                                      : placed.source->text;
            entry.font = face;
            entry.font_path = font;
            auto label = std::make_unique<ui::label>(
                std::move(face), &services.renderer->get_ui_text_material(), placed.font_size, text);
            label->set_rich(placed.source->rich);
            label->set_prompt_resolver(ui_prompts(&services));
            label->set_anchor(placed.rect.anchor_min);
            label->set_pivot(placed.rect.pivot);
            label->set_position(placed.rect.position);
            label->set_rotation(placed.rect.rotation);
            label->set_color(placed.color);
            return label;
        }
    } // namespace

    node* ui_instance::find(std::string_view name) const
    {
        // A row a collection made since the instance was built is the live document's alone.
        if (document != nullptr)
        {
            if (const ui_document_state::widget_entry* entry = document->find(name))
            {
                return entry->node.get();
            }
        }
        for (const auto& [widget_name, handle] : widgets)
        {
            if (widget_name == name)
            {
                return handle.get();
            }
        }
        return nullptr;
    }

    rendering_engine::ui::element* ui_instance::element(std::string_view name) const
    {
        node* target = find(name);
        if (target == nullptr)
        {
            return nullptr;
        }
        const auto* component = target->get_component<ui_element_component>();
        return component != nullptr ? component->get() : nullptr;
    }

    std::optional<ui::document> load_ui_document(const std::string& path, std::string& error)
    {
        std::string text;
        std::string read_error;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &read_error))
        {
            error = "'" + path + "' could not be read: " + read_error;
            return std::nullopt;
        }
        std::optional<ui::document> doc = ui::parse_document(text, read_error);
        if (!doc)
        {
            error = "'" + path + "' is not a UI document: " + read_error;
        }
        return doc;
    }

    bool ui_instance::add_class(std::string_view name, const std::string& class_name) const
    {
        ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        return entry != nullptr && document->add_class(*entry, class_name);
    }

    bool ui_instance::remove_class(std::string_view name, std::string_view class_name) const
    {
        ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        return entry != nullptr && document->remove_class(*entry, class_name);
    }

    bool ui_instance::has_class(std::string_view name, std::string_view class_name) const
    {
        const ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        return entry != nullptr &&
               std::find(entry->classes.begin(), entry->classes.end(), class_name) != entry->classes.end();
    }

    bool ui_instance::set_state(std::string_view name, ui::state_flags state, bool on) const
    {
        ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        if (entry == nullptr)
        {
            return false;
        }
        document->set_state(*entry, state, on);
        return true;
    }

    ui::state_flags ui_instance::states(std::string_view name) const
    {
        const ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        return entry != nullptr ? entry->states : 0;
    }

    bool ui_instance::set_theme(const std::string& path, std::string& error) const
    {
        if (document == nullptr)
        {
            error = "the instance has no live document";
            return false;
        }
        if (path.empty())
        {
            document->set_theme(nullptr, {});
            return true;
        }
        std::shared_ptr<const ui::stylesheet> sheet = load_ui_stylesheet(path, error);
        if (sheet == nullptr)
        {
            return false;
        }
        document->set_theme(std::move(sheet), path);
        return true;
    }

    bool ui_instance::on(std::string_view name, ui_event_type type, std::function<void(const ui_event&)> handler) const
    {
        ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        if (entry == nullptr || !handler)
        {
            return false;
        }
        entry->handlers.emplace_back(type, std::move(handler));
        return true;
    }

    bool ui_instance::click(std::string_view name) const
    {
        ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        if (entry == nullptr)
        {
            return false;
        }
        document->click(*entry);
        return true;
    }

    bool ui_instance::set_value(std::string_view name, float value) const
    {
        ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        return entry != nullptr && document->set_value(*entry, value);
    }

    bool ui_instance::set_open(std::string_view name, bool open) const
    {
        ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        if (entry == nullptr || (entry->kind != ui::widget_kind::dropdown && entry->kind != ui::widget_kind::dialog))
        {
            return false;
        }
        document->set_open(*entry, open);
        return true;
    }

    bool ui_instance::scroll_to(std::string_view name, float offset) const
    {
        ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        if (entry == nullptr || !ui::is_scrollable(entry->kind))
        {
            return false;
        }
        document->scroll_to(*entry, offset);
        return true;
    }

    bool ui_instance::listen(std::string_view name,
                             ui_input_type type,
                             std::function<void(ui_input&)> handler,
                             bool capture) const
    {
        ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        if (entry == nullptr)
        {
            return false;
        }
        entry->listeners.push_back(ui_input_listener{type, capture, std::move(handler)});
        return true;
    }

    std::string ui_instance::text(std::string_view name) const
    {
        const ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        return entry != nullptr ? document->text(*entry) : std::string{};
    }

    bool ui_instance::play(std::string_view name,
                           const ui::ui_play_options& options,
                           std::function<void(const std::string&)> on_event,
                           std::function<void()> on_finished) const
    {
        return document != nullptr && document->play(name, options, std::move(on_event), std::move(on_finished));
    }

    bool ui_instance::stop(std::string_view name) const
    {
        return document != nullptr && document->stop(name);
    }

    bool ui_instance::is_playing(std::string_view name) const
    {
        return document != nullptr && document->is_playing(name);
    }

    bool ui_instance::load_animations(const std::string& path, std::string& error) const
    {
        if (document == nullptr)
        {
            error = "the UI instance has no document";
            return false;
        }
        std::optional<std::vector<ui::ui_animation>> animations = load_ui_animations(path, error);
        if (!animations)
        {
            return false;
        }
        document->add_animations(std::move(*animations));
        return true;
    }

    std::optional<std::vector<ui::ui_animation>> load_ui_animations(const std::string& path, std::string& error)
    {
        std::string text;
        std::string read_error;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &read_error))
        {
            error = "'" + path + "' could not be read: " + read_error;
            return std::nullopt;
        }
        std::optional<std::vector<ui::ui_animation>> animations = ui::parse_ui_animations(text, read_error);
        if (!animations)
        {
            error = "'" + path + "' is not a UI animation file: " + read_error;
        }
        return animations;
    }

    void ui_instance::set_view_model(std::shared_ptr<ui_view_model> model) const
    {
        if (document != nullptr)
        {
            document->set_view_model(std::move(model));
        }
    }

    bool ui_instance::set_text(std::string_view name, std::string_view text) const
    {
        ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        return entry != nullptr && document->set_text(*entry, text);
    }

    bool ui_instance::set_items(std::string_view name, int items) const
    {
        ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        if (entry == nullptr || entry->kind != ui::widget_kind::list_view)
        {
            return false;
        }
        document->set_items(*entry, items);
        return true;
    }

    float ui_instance::value(std::string_view name) const
    {
        const ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        return entry != nullptr ? document->value(*entry) : 0.0f;
    }

    const ui::computed_style* ui_instance::style(std::string_view name) const
    {
        const ui_document_state::widget_entry* entry = document != nullptr ? document->find(name) : nullptr;
        return entry != nullptr ? &entry->style : nullptr;
    }

    namespace
    {
        // The live state of the widget @p entry of the expanded document @p doc, before it has a node.
        ui_document_state::widget_entry make_record(const ui::document& doc, const ui::widget& entry)
        {
            ui_document_state::widget_entry record;
            record.name = entry.name;
            record.kind = entry.kind;
            record.classes = ui::widget_classes(entry);
            record.has_tooltip = !entry.tooltip.empty();
            record.bindings = entry.bindings;
            if (entry.kind == ui::widget_kind::text_field)
            {
                record.edit = std::make_shared<ui::text_edit>();
                record.edit->max_length = static_cast<std::size_t>(std::max(entry.max_length.value_or(0), 0));
                record.edit->password = entry.password;
                record.edit->assign(entry.text);
            }
            if (entry.kind == ui::widget_kind::toggle && ui::widget_value(entry) >= 0.5f)
            {
                record.states |= ui::widget_state::selected;
            }
            // A tab view's tab button of the page it shows is selected.
            if (const std::size_t tab = record.name.rfind("/tab_"); tab != std::string::npos)
            {
                const ui::widget* view = ui::find_widget(doc, std::string_view{record.name}.substr(0, tab));
                if (view != nullptr && view->kind == ui::widget_kind::tab_view &&
                    record.name.substr(tab + 5) == std::to_string(static_cast<int>(ui::widget_value(*view))))
                {
                    record.states |= ui::widget_state::selected;
                }
            }
            return record;
        }

        // Makes @p record's node under @p under in @p target_scene at @p placed, with its panel or label where
        // @p services can draw, and returns it.
        node& build_widget(scene& target_scene,
                           node* under,
                           ui_document_state::widget_entry& record,
                           const ui::placed_widget& placed,
                           const engine_services* services,
                           const ui_instantiate_options& options)
        {
            node& created = target_scene.create_node(core::string_id{placed.source->name}, under);
            record.node = created.handle();
            record.rect = placed.rect;
            record.parent = placed.parent;
            record.style = placed.style;

            const bool draw = can_draw(services);
            std::unique_ptr<ui::element> element;
            // Every kind but a group and a label draws as a panel.
            if (draw && placed.source->kind != ui::widget_kind::group && placed.source->kind != ui::widget_kind::label)
            {
                element = make_panel(*services, placed);
            }
            else if (draw && placed.source->kind == ui::widget_kind::label)
            {
                element = make_label(*services, placed, options, record);
            }
            if (element == nullptr)
            {
                return created;
            }
            if (placed.clip)
            {
                element->set_clip(*placed.clip);
            }
            ui_element_component made{std::move(element)};
            if (options.canvas)
            {
                made.set_canvas(options.canvas->canvas);
            }
            ui_element_component* component = created.add_component(std::move(made));
            if (component != nullptr && !placed.source->text_key.empty())
            {
                component->set_text_key(placed.source->text_key);
                if (services->localization != nullptr)
                {
                    apply_text_key(*component, *services->localization);
                }
            }
            return created;
        }
    } // namespace

    ui_instance
    instantiate_ui(scene& target_scene, node* parent, const ui::document& doc, const ui_instantiate_options& options)
    {
        const engine_services* services = target_scene.services();

        auto state = std::make_shared<ui_document_state>();
        // The widget kinds' parts are widgets of the live document.
        state->doc = ui::expand_widgets(doc);
        state->default_font = options.font;
        state->source = options.source;
        state->events = services != nullptr ? services->events : nullptr;
        state->canvas = options.canvas;
        state->anchor = options.anchor;
        for (const std::string& path : doc.stylesheets)
        {
            std::string error;
            std::shared_ptr<const ui::stylesheet> sheet = load_ui_stylesheet(path, error);
            if (sheet == nullptr)
            {
                LOG_WRN("%s", error.c_str());
            }
            state->stylesheets.push_back(std::move(sheet));
        }
        state->add_animations(state->doc.animations);
        // A container whose rows a collection builds keeps its template out of the live document.
        state->take_row_templates();
        for (const ui::widget* entry : ui::document_widgets(state->doc))
        {
            state->widgets.push_back(make_record(state->doc, *entry));
        }
        const std::vector<ui::computed_style> styles = state->compute();
        const std::vector<ui::placed_widget> placed =
            ui::place_document(state->doc, styles, state->layout_of(services));

        ui_instance instance;
        instance.document = state;
        instance.widgets.reserve(placed.size());
        std::vector<node*> nodes;
        nodes.reserve(placed.size());
        for (std::size_t index = 0; index < placed.size(); ++index)
        {
            const ui::placed_widget& entry = placed[index];
            ui_document_state::widget_entry& record = state->widgets[index];
            node* under = entry.parent == ui::placed_widget::npos ? parent : nodes[entry.parent];
            node& created = build_widget(target_scene, under, record, entry, services, options);
            nodes.push_back(&created);
            instance.widgets.emplace_back(entry.source->name, created.handle());
        }

        // Every style applied and the document laid out at the window's drawable and scale, its labels measured,
        // then each text field's parts placed by its text and laid out again.
        state->restyle(services, true);
        for (ui_document_state::widget_entry& record : state->widgets)
        {
            if (record.edit != nullptr)
            {
                state->place_text_field(record);
            }
        }
        if (state->dirty)
        {
            state->restyle(services);
        }

        node& holder = parent != nullptr ? *parent : target_scene.root;
        if (auto* existing = holder.get_component<ui_document_component>())
        {
            existing->documents.push_back(state);
        }
        else
        {
            ui_document_component component;
            component.documents.push_back(state);
            holder.add_component(std::move(component));
        }
        return instance;
    }
} // namespace runtime

namespace runtime
{
    namespace
    {
        // A row's name from its container's and its key: a slash in the key would read as a part, so it is
        // replaced.
        std::string row_name(const std::string& container, std::string key)
        {
            std::replace(key.begin(), key.end(), '/', '_');
            return container + "/" + key;
        }

        // Renames the template @p entry, named @p from, and its descendants for the row @p to: a part keeps its
        // place under the row (@c "<template>/text" becomes @c "<row>/text"), any other descendant goes under it.
        void rename_row(ui::widget& entry, const std::string& from, const std::string& to)
        {
            if (entry.name == from)
            {
                entry.name = to;
            }
            else if (entry.name.size() > from.size() && entry.name.compare(0, from.size(), from) == 0 &&
                     entry.name[from.size()] == '/')
            {
                entry.name = to + entry.name.substr(from.size());
            }
            else
            {
                entry.name = to + "/" + entry.name;
            }
            for (ui::widget& child : entry.children)
            {
                rename_row(child, from, to);
            }
        }

        bool within(const std::string& name, const std::string& root)
        {
            return name == root ||
                   (name.size() > root.size() && name.compare(0, root.size(), root) == 0 && name[root.size()] == '/');
        }

        const ui::widget_binding* items_binding(const ui_document_state::widget_entry& entry)
        {
            for (const ui::widget_binding& binding : entry.bindings)
            {
                if (binding.property == "items")
                {
                    return &binding;
                }
            }
            return nullptr;
        }

        // The keys of the collection @p binding names, by element: the key field's text, or the element's position
        // where it has none; a key seen before takes its position after it, so every row is named once.
        std::vector<std::string> collection_keys(const ui_view_model& model,
                                                 const ui::widget_binding& binding,
                                                 const std::string& path,
                                                 std::size_t count)
        {
            std::vector<std::string> keys;
            keys.reserve(count);
            for (std::size_t index = 1; index <= count; ++index)
            {
                std::string key;
                if (!binding.key.empty())
                {
                    if (const std::optional<ui_value> value =
                            model.get(path + "." + std::to_string(index) + "." + binding.key))
                    {
                        key = ui_value_text(*value);
                    }
                }
                if (key.empty() || std::find(keys.begin(), keys.end(), key) != keys.end())
                {
                    key += "#" + std::to_string(index);
                }
                keys.push_back(std::move(key));
            }
            return keys;
        }
    } // namespace

    void reconcile_ui_rows(ui_document_state& document, const engine_services* services)
    {
        if (document.model == nullptr || document.row_lists.empty())
        {
            return;
        }
        std::vector<std::string> made;
        std::vector<std::string> dropped;
        bool reordered = false;
        for (ui_document_state::row_list& list : document.row_lists)
        {
            ui_document_state::widget_entry* owner = document.find(list.owner);
            const ui::widget_binding* binding = owner != nullptr ? items_binding(*owner) : nullptr;
            ui::widget* container = ui::find_widget(document.doc, list.container);
            if (binding == nullptr || container == nullptr)
            {
                continue;
            }
            const std::string path = ui_document_state::bound_path(*owner, *binding);
            const std::optional<std::size_t> count = document.model->count(path);
            if (!count)
            {
                if ((owner->binding_reported & 1u) == 0)
                {
                    owner->binding_reported |= 1u;
                    LOG_WRN("UI document '%s': widget '%s' binds its items to '%s', which holds no collection",
                            document.source.empty() ? "<unnamed>" : document.source.c_str(),
                            owner->name.c_str(),
                            path.c_str());
                }
                continue;
            }
            std::vector<std::string> keys = collection_keys(*document.model, *binding, path, *count);
            if (keys != list.keys)
            {
                // The rows the keys name, each kept where it stands now or made from the template, in the
                // collection's order; whatever else the container held before the rows stays ahead of them.
                std::vector<ui::widget> rows;
                rows.reserve(keys.size());
                for (const std::string& key : keys)
                {
                    const std::string name = row_name(list.container, key);
                    auto kept = std::find_if(container->children.begin(),
                                             container->children.end(),
                                             [&name](const ui::widget& child) { return child.name == name; });
                    if (kept != container->children.end())
                    {
                        rows.push_back(std::move(*kept));
                        container->children.erase(kept);
                        continue;
                    }
                    ui::widget row = list.row_template;
                    rename_row(row, list.row_template.name, name);
                    rows.push_back(std::move(row));
                    made.push_back(name);
                }
                for (const std::string& key : list.keys)
                {
                    const std::string name = row_name(list.container, key);
                    if (std::find(keys.begin(), keys.end(), key) == keys.end())
                    {
                        dropped.push_back(name);
                    }
                }
                std::erase_if(container->children,
                              [&dropped](const ui::widget& child)
                              { return std::find(dropped.begin(), dropped.end(), child.name) != dropped.end(); });
                for (ui::widget& row : rows)
                {
                    container->children.push_back(std::move(row));
                }
                list.keys = keys;
                reordered = true;
            }
        }

        if (reordered)
        {
            // The live widgets follow the document's order again: each kept one moved to its place, each new one
            // made, each dropped one's node let go of.
            std::vector<ui_document_state::widget_entry> previous = std::move(document.widgets);
            document.widgets.clear();
            std::unordered_map<std::string, std::size_t> by_name;
            by_name.reserve(previous.size());
            for (std::size_t index = 0; index < previous.size(); ++index)
            {
                by_name.emplace(previous[index].name, index);
            }
            std::vector<bool> taken(previous.size(), false);
            std::vector<bool> fresh;
            for (const ui::widget* entry : ui::document_widgets(document.doc))
            {
                if (const auto kept = by_name.find(entry->name); kept != by_name.end())
                {
                    taken[kept->second] = true;
                    document.widgets.push_back(std::move(previous[kept->second]));
                    fresh.push_back(false);
                }
                else
                {
                    document.widgets.push_back(make_record(document.doc, *entry));
                    fresh.push_back(true);
                }
            }
            for (std::size_t index = 0; index < previous.size(); ++index)
            {
                if (taken[index])
                {
                    continue;
                }
                ui_document_state::widget_entry& gone = previous[index];
                node* target = gone.node.get();
                if (target == nullptr)
                {
                    continue;
                }
                // The node goes with the scene's next drain: until then it draws nothing.
                if (auto* component = target->get_component<ui_element_component>(); component != nullptr)
                {
                    if (ui::element* element = component->get())
                    {
                        element->set_visible(false);
                    }
                }
                if (std::find(dropped.begin(), dropped.end(), gone.name) != dropped.end() && target->scene() != nullptr)
                {
                    target->scene()->destroy_node(*target);
                }
            }

            const std::vector<ui::computed_style> styles = document.compute();
            const std::vector<ui::placed_widget> placed =
                ui::place_document(document.doc, styles, document.layout_of(services));
            const ui_instantiate_options options{
                document.default_font, document.source, document.canvas, document.anchor};
            const float scale = document.layout_of(services).scale;
            std::size_t first_made = document.widgets.size();
            for (std::size_t index = 0; index < document.widgets.size() && index < placed.size(); ++index)
            {
                ui_document_state::widget_entry& entry = document.widgets[index];
                entry.parent = placed[index].parent;
                if (!fresh[index])
                {
                    continue;
                }
                first_made = std::min(first_made, index);
                node* under =
                    entry.parent != ui::placed_widget::npos ? document.widgets[entry.parent].node.get() : nullptr;
                if (under == nullptr || under->scene() == nullptr)
                {
                    continue;
                }
                build_widget(*under->scene(), under, entry, placed[index], services, options);
                if (node* created = entry.node.get();
                    created != nullptr && created->get_component<ui_element_component>())
                {
                    apply_ui_style(entry, placed[index].style, document.default_font, services, scale);
                }
                if (entry.edit != nullptr)
                {
                    document.place_text_field(entry);
                }
            }
            // A new row's elements paint last: everything after it in the document is made to paint after it
            // again, so paint order stays the document's.
            for (std::size_t index = first_made; index < document.widgets.size(); ++index)
            {
                node* target = document.widgets[index].node.get();
                if (auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr)
                {
                    component->raise();
                }
            }
            document.dirty = true;
            document.laid_out = false;
        }

        // Each row's widgets read the element at the row's place in the collection.
        for (ui_document_state::row_list& list : document.row_lists)
        {
            ui_document_state::widget_entry* owner = document.find(list.owner);
            const ui::widget_binding* binding = owner != nullptr ? items_binding(*owner) : nullptr;
            if (binding == nullptr)
            {
                continue;
            }
            const std::string path = ui_document_state::bound_path(*owner, *binding);
            for (std::size_t index = 0; index < list.keys.size(); ++index)
            {
                const std::string root = row_name(list.container, list.keys[index]);
                const std::string scope = path + "." + std::to_string(index + 1) + ".";
                for (ui_document_state::widget_entry& entry : document.widgets)
                {
                    if (within(entry.name, root))
                    {
                        entry.scope = scope;
                    }
                }
            }
        }
    }
} // namespace runtime
