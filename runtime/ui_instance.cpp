// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ui"

#include <runtime/ui_instance.hpp>

#include <algorithm>
#include <exception>
#include <memory>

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

        // Whether @p services can build a widget's element: a device to upload to, the renderer's ui materials and
        // the asset cache fonts load through.
        bool can_draw(const engine_services* services)
        {
            return services != nullptr && services->gpu != nullptr && services->renderer != nullptr &&
                   services->assets != nullptr;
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

    ui_instance
    instantiate_ui(scene& target_scene, node* parent, const ui::document& doc, const ui_instantiate_options& options)
    {
        const engine_services* services = target_scene.services();
        const bool draw = can_draw(services);

        auto state = std::make_shared<ui_document_state>();
        // The widget kinds' parts are widgets of the live document.
        state->doc = ui::expand_widgets(doc);
        state->default_font = options.font;
        state->source = options.source;
        state->events = services != nullptr ? services->events : nullptr;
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
        for (const ui::widget* entry : ui::document_widgets(state->doc))
        {
            ui_document_state::widget_entry record;
            record.name = entry->name;
            record.kind = entry->kind;
            record.classes = ui::widget_classes(*entry);
            record.has_tooltip = !entry->tooltip.empty();
            record.bindings = entry->bindings;
            if (entry->kind == ui::widget_kind::text_field)
            {
                record.edit = std::make_shared<ui::text_edit>();
                record.edit->max_length = static_cast<std::size_t>(std::max(entry->max_length.value_or(0), 0));
                record.edit->password = entry->password;
                record.edit->assign(entry->text);
            }
            if (entry->kind == ui::widget_kind::toggle && ui::widget_value(*entry) >= 0.5f)
            {
                record.states |= ui::widget_state::selected;
            }
            // A tab view's tab button of the page it shows is selected.
            if (const std::size_t tab = record.name.rfind("/tab_"); tab != std::string::npos)
            {
                const ui::widget* view = ui::find_widget(state->doc, std::string_view{record.name}.substr(0, tab));
                if (view != nullptr && view->kind == ui::widget_kind::tab_view &&
                    record.name.substr(tab + 5) == std::to_string(static_cast<int>(ui::widget_value(*view))))
                {
                    record.states |= ui::widget_state::selected;
                }
            }
            state->widgets.push_back(std::move(record));
        }
        const std::vector<ui::computed_style> styles = state->compute();
        const std::vector<ui::placed_widget> placed =
            ui::place_document(state->doc, styles, ui_document_state::context_of(services));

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
            node& created = target_scene.create_node(core::string_id{entry.source->name}, under);
            nodes.push_back(&created);
            instance.widgets.emplace_back(entry.source->name, created.handle());
            record.node = created.handle();
            record.rect = entry.rect;
            record.parent = entry.parent;

            std::unique_ptr<ui::element> element;
            // Every kind but a group and a label draws as a panel.
            if (draw && entry.source->kind != ui::widget_kind::group && entry.source->kind != ui::widget_kind::label)
            {
                element = make_panel(*services, entry);
            }
            else if (draw && entry.source->kind == ui::widget_kind::label)
            {
                element = make_label(*services, entry, options, record);
            }
            record.style = entry.style;
            if (element == nullptr)
            {
                continue;
            }
            if (entry.clip)
            {
                element->set_clip(*entry.clip);
            }
            ui_element_component* component = created.add_component(ui_element_component{std::move(element)});
            if (component != nullptr && !entry.source->text_key.empty())
            {
                component->set_text_key(entry.source->text_key);
                if (services->localization != nullptr)
                {
                    apply_text_key(*component, *services->localization);
                }
            }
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
