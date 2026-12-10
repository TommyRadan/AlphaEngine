// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ui"

#include <runtime/components/ui_document_component.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <utility>

#include <assets/color.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <platform/window.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <rendering_engine/ui/label.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

namespace runtime
{
    namespace
    {
        namespace ui = rendering_engine::ui;

        assets::color faded(assets::color color, float opacity)
        {
            const float alpha = static_cast<float>(color.a) * std::clamp(opacity, 0.0f, 1.0f);
            color.a = static_cast<std::uint8_t>(std::lround(alpha));
            return color;
        }

        std::shared_ptr<rendering_engine::texture_asset>
        load_image(const std::string& path, const engine_services* services, const std::string& widget)
        {
            if (services == nullptr || services->assets == nullptr)
            {
                return nullptr;
            }
            try
            {
                // Linear, so the bytes reach the UI pass as they were authored (see ui::panel::set_image).
                return services->assets->load_texture(core::os::utf8_path(path), assets::color_space::linear);
            }
            catch (const std::exception& error)
            {
                LOG_WRN(
                    "widget '%s': background image '%s' did not load: %s", widget.c_str(), path.c_str(), error.what());
                return nullptr;
            }
        }

        void apply_to_panel(ui_document_state::widget_entry& entry,
                            ui::panel& panel,
                            const ui::computed_style& style,
                            const engine_services* services,
                            float scale)
        {
            const float opacity = style.effective_opacity;
            std::shared_ptr<rendering_engine::texture_asset> image;
            if (!style.background_image.empty())
            {
                image = entry.image != nullptr && entry.style.background_image == style.background_image
                            ? entry.image
                            : load_image(style.background_image, services, entry.name);
            }
            if (image != nullptr)
            {
                if (entry.image != image)
                {
                    panel.set_texture(image->texture);
                }
                // The slice's borders are image pixels in the texture and points on the panel.
                const ui::box_sides& slice = style.background_slice;
                panel.set_slice(
                    ui::box_sides{slice.top * scale, slice.right * scale, slice.bottom * scale, slice.left * scale},
                    core::math::vec2{static_cast<float>(image->width), static_cast<float>(image->height)} * scale);
                panel.set_background(style.background_color
                                         ? std::optional<assets::color>{faded(*style.background_color, opacity)}
                                         : std::nullopt);
                panel.set_color(faded(style.background_tint, opacity));
            }
            else
            {
                if (entry.image != nullptr)
                {
                    panel.set_texture(rendering_engine::gpu::texture{});
                }
                panel.set_background(std::nullopt);
                panel.set_color(faded(style.background_color.value_or(assets::color{255, 255, 255, 255}), opacity));
            }
            entry.image = std::move(image);
            panel.set_corner_radius(style.border_radius * scale);
            panel.set_border(style.border_width * scale, faded(style.border_color.value_or(style.color), opacity));
        }

        void apply_to_label(ui_document_state::widget_entry& entry,
                            ui::label& label,
                            const ui::computed_style& style,
                            const std::string& default_font,
                            const engine_services* services,
                            float scale)
        {
            label.set_color(faded(style.color, style.effective_opacity));
            label.set_font_size(style.font_size * scale);
            const std::string& path = style.font.empty() ? default_font : style.font;
            if (path.empty() || path == entry.font_path || services == nullptr || services->assets == nullptr)
            {
                return;
            }
            try
            {
                std::shared_ptr<rendering_engine::font_asset> font =
                    services->assets->load_font(core::os::utf8_path(path));
                if (font != nullptr)
                {
                    label.set_font(font);
                    entry.font = std::move(font);
                    entry.font_path = path;
                }
            }
            catch (const std::exception& error)
            {
                LOG_WRN("label '%s': font '%s' did not load: %s", entry.name.c_str(), path.c_str(), error.what());
            }
        }

        void place_element(ui::element& element, const ui::placed_widget& placed)
        {
            if (auto* panel = dynamic_cast<ui::panel*>(&element))
            {
                panel->set_rect(placed.rect);
            }
            else if (auto* label = dynamic_cast<ui::label*>(&element))
            {
                // A label given a width, by a layout or its style, wraps its text to it.
                const bool sized = placed.in_flow || placed.style.width.kind == ui::style_length::unit::points ||
                                   placed.style.width.kind == ui::style_length::unit::percent;
                label->set_wrap_width(placed.style.text_wrap && sized ? placed.rect.size.x : 0.0f);
                label->set_anchor(placed.rect.anchor_min);
                label->set_pivot(placed.rect.pivot);
                label->set_position(placed.rect.position);
                label->set_rotation(placed.rect.rotation);
            }
            if (placed.clip)
            {
                element.set_clip(*placed.clip);
            }
        }
    } // namespace

    std::string_view ui_event_name(ui_event_type type)
    {
        return type == ui_event_type::click ? "click" : "value_changed";
    }

    std::optional<ui_event_type> ui_event_from_name(std::string_view name)
    {
        if (name == "click")
        {
            return ui_event_type::click;
        }
        if (name == "value_changed" || name == "change")
        {
            return ui_event_type::value_changed;
        }
        return std::nullopt;
    }

    float ui_document_state::value(const widget_entry& entry) const
    {
        const ui::widget* source = ui::find_widget(doc, entry.name);
        return source != nullptr && source->value ? *source->value : 0.0f;
    }

    bool ui_document_state::set_value(widget_entry& entry, float value)
    {
        ui::widget* source = ui::find_widget(doc, entry.name);
        if (source == nullptr || (entry.kind != ui::widget_kind::toggle && entry.kind != ui::widget_kind::slider &&
                                  entry.kind != ui::widget_kind::progress_bar))
        {
            return false;
        }
        if (!ui::set_widget_value(*source, value))
        {
            return false;
        }
        // The parts' sizes moved with the value: the next restyle lays them out again.
        dirty = true;
        if (entry.kind == ui::widget_kind::toggle)
        {
            set_state(entry, ui::widget_state::selected, *source->value >= 0.5f);
        }
        emit(entry, ui_event_type::value_changed);
        return true;
    }

    void ui_document_state::click(widget_entry& entry)
    {
        if ((entry.states & ui::widget_state::disabled) != 0)
        {
            return;
        }
        if (entry.kind == ui::widget_kind::toggle)
        {
            set_value(entry, value(entry) >= 0.5f ? 0.0f : 1.0f);
        }
        if (entry.kind == ui::widget_kind::button || entry.kind == ui::widget_kind::toggle)
        {
            emit(entry, ui_event_type::click);
        }
    }

    void ui_document_state::emit(widget_entry& entry, ui_event_type type)
    {
        const ui_event event{type, entry.name, entry.node, value(entry)};
        // A handler may add handlers: it runs over the list as it is now.
        const std::vector<std::pair<ui_event_type, std::function<void(const ui_event&)>>> handlers = entry.handlers;
        for (const auto& [wanted, handler] : handlers)
        {
            if (wanted == type && handler)
            {
                handler(event);
            }
        }
        if (events != nullptr)
        {
            events->emit<ui_widget_event>(ui_widget_event{event});
        }
    }

    ui_document_state::widget_entry* ui_document_state::find(std::string_view name)
    {
        for (widget_entry& entry : widgets)
        {
            if (entry.name == name)
            {
                return &entry;
            }
        }
        return nullptr;
    }

    ui_document_state::widget_entry* ui_document_state::find(const node& target)
    {
        for (widget_entry& entry : widgets)
        {
            if (entry.node.get() == &target)
            {
                return &entry;
            }
        }
        return nullptr;
    }

    bool ui_document_state::add_class(widget_entry& entry, const std::string& name)
    {
        if (std::find(entry.classes.begin(), entry.classes.end(), name) != entry.classes.end())
        {
            return false;
        }
        entry.classes.push_back(name);
        dirty = true;
        return true;
    }

    bool ui_document_state::remove_class(widget_entry& entry, std::string_view name)
    {
        const auto found = std::find(entry.classes.begin(), entry.classes.end(), name);
        if (found == entry.classes.end())
        {
            return false;
        }
        entry.classes.erase(found);
        dirty = true;
        return true;
    }

    void ui_document_state::set_state(widget_entry& entry, ui::state_flags state, bool on)
    {
        const ui::state_flags states = on ? (entry.states | state) : (entry.states & ~state);
        if (states != entry.states)
        {
            entry.states = states;
            dirty = true;
        }
    }

    void ui_document_state::set_theme(std::shared_ptr<const ui::stylesheet> sheet, std::string path)
    {
        theme = std::move(sheet);
        theme_path = std::move(path);
        dirty = true;
    }

    std::vector<ui::computed_style> ui_document_state::compute() const
    {
        std::vector<const ui::stylesheet*> sheets;
        sheets.reserve(stylesheets.size());
        for (const auto& sheet : stylesheets)
        {
            sheets.push_back(sheet.get());
        }
        std::vector<std::vector<std::string>> classes;
        std::vector<ui::state_flags> states;
        classes.reserve(widgets.size());
        states.reserve(widgets.size());
        for (const widget_entry& entry : widgets)
        {
            classes.push_back(entry.classes);
            states.push_back(entry.states);
        }
        ui::document_style_sources sources;
        sources.stylesheets = sheets;
        sources.theme = theme.get();
        sources.classes = classes;
        sources.states = states;
        return ui::style_document(doc, sources);
    }

    ui::layout_context ui_document_state::context_of(const engine_services* services)
    {
        ui::layout_context context;
        if (services == nullptr)
        {
            return context;
        }
        float scale = 1.0f;
        float margin = 0.0f;
        if (services->settings != nullptr)
        {
            scale = services->settings->ui.scale;
            margin = services->settings->ui.safe_area_margin;
        }
        if (services->window != nullptr && services->window->is_open())
        {
            const platform::window_extent pixels = services->window->pixel_size();
            context.drawable = core::math::vec2{static_cast<float>(pixels.width), static_cast<float>(pixels.height)};
            scale *= services->window->display_scale();
            const platform::window_insets safe = services->window->safe_area();
            context.safe_area = ui::box_sides{safe.top, safe.right, safe.bottom, safe.left};
        }
        context.scale = scale;
        context.safe_area_margin = margin;
        return context;
    }

    void ui_document_state::restyle(const engine_services* services, bool force)
    {
        const ui::layout_context now = context_of(services);
        const bool scale_changed = now.scale != context.scale;
        bool layout = force || !laid_out || dirty || scale_changed || now.drawable != context.drawable ||
                      now.safe_area != context.safe_area || now.safe_area_margin != context.safe_area_margin;

        std::vector<ui::computed_style> styles;
        if (dirty || force || scale_changed)
        {
            dirty = false;
            styles = compute();
            for (std::size_t index = 0; index < widgets.size() && index < styles.size(); ++index)
            {
                widget_entry& entry = widgets[index];
                if (force || scale_changed || styles[index] != entry.style)
                {
                    apply_ui_style(entry, styles[index], default_font, services, now.scale);
                }
            }
        }
        else
        {
            styles.reserve(widgets.size());
            for (const widget_entry& entry : widgets)
            {
                styles.push_back(entry.style);
            }
        }

        // A label whose text, font or size changed measures differently.
        const auto label_of = [](const widget_entry& entry) -> ui::label*
        {
            node* target = entry.node.get();
            auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
            return component != nullptr ? component->get_as<ui::label>() : nullptr;
        };
        for (const widget_entry& entry : widgets)
        {
            const ui::label* label = label_of(entry);
            layout = layout || (label != nullptr && label->content_revision() != entry.content_revision);
        }
        if (!layout)
        {
            return;
        }

        context = now;
        laid_out = true;
        ui::layout_context measured = now;
        const float scale = now.scale;
        measured.measure = [this, &label_of, scale](std::size_t index,
                                                    std::optional<float> width,
                                                    std::optional<float> height) -> std::optional<core::math::vec2>
        {
            if (index >= widgets.size())
            {
                return std::nullopt;
            }
            const widget_entry& entry = widgets[index];
            if (const ui::label* label = label_of(entry))
            {
                const float wrap = entry.style.text_wrap && width ? *width * scale : 0.0f;
                return label->measure(wrap) / scale;
            }
            if (entry.image != nullptr && entry.image->width > 0 && entry.image->height > 0)
            {
                const float aspect = static_cast<float>(entry.image->width) / static_cast<float>(entry.image->height);
                if (width)
                {
                    return core::math::vec2{*width, *width / aspect};
                }
                if (height)
                {
                    return core::math::vec2{*height * aspect, *height};
                }
                return core::math::vec2{static_cast<float>(entry.image->width),
                                        static_cast<float>(entry.image->height)};
            }
            return std::nullopt;
        };
        const std::vector<ui::placed_widget> placed = ui::place_document(doc, styles, measured);
        for (std::size_t index = 0; index < widgets.size() && index < placed.size(); ++index)
        {
            widget_entry& entry = widgets[index];
            node* target = entry.node.get();
            auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
            ui::element* element = component != nullptr ? component->get() : nullptr;
            if (placed[index].rect != entry.rect || force)
            {
                entry.rect = placed[index].rect;
                if (element != nullptr)
                {
                    place_element(*element, placed[index]);
                }
            }
            if (const ui::label* label = label_of(entry))
            {
                entry.content_revision = label->content_revision();
            }
        }
    }

    void apply_ui_style(ui_document_state::widget_entry& entry,
                        const ui::computed_style& style,
                        const std::string& default_font,
                        const engine_services* services,
                        float scale)
    {
        node* target = entry.node.get();
        auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
        ui::element* element = component != nullptr ? component->get() : nullptr;
        if (element != nullptr)
        {
            element->set_visible(style.visible);
            if (auto* panel = dynamic_cast<ui::panel*>(element))
            {
                apply_to_panel(entry, *panel, style, services, scale);
            }
            else if (auto* label = dynamic_cast<ui::label*>(element))
            {
                apply_to_label(entry, *label, style, default_font, services, scale);
            }
        }
        entry.style = style;
        entry.scale = scale;
    }

    std::shared_ptr<const ui::stylesheet> load_ui_stylesheet(const std::string& path, std::string& error)
    {
        std::string text;
        std::string read_error;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &read_error))
        {
            error = "'" + path + "' could not be read: " + read_error;
            return nullptr;
        }
        std::optional<ui::stylesheet> sheet = ui::parse_stylesheet(text, read_error);
        if (!sheet)
        {
            error = "'" + path + "' is not a UI stylesheet: " + read_error;
            return nullptr;
        }
        return std::make_shared<const ui::stylesheet>(std::move(*sheet));
    }

    void ui_document_component::restyle(node& owner)
    {
        const engine_services* services = services_of(owner);
        for (const std::shared_ptr<ui_document_state>& document : documents)
        {
            document->restyle(services);
        }
    }

    ui_document_state* ui_document_component::document_of(const node& target) const
    {
        for (const std::shared_ptr<ui_document_state>& document : documents)
        {
            if (document->find(target) != nullptr)
            {
                return document.get();
            }
        }
        return nullptr;
    }

    ui_document_state* find_ui_document(node& target)
    {
        // Every document of the node's scene, rather than the nodes above it: a widget built from a behaviour's hook
        // is linked under its parent only at the next drain.
        runtime::scene* owner = target.scene();
        if (owner == nullptr)
        {
            return nullptr;
        }
        ui_document_state* found = nullptr;
        owner->each<ui_document_component>(
            [&found, &target](node&, ui_document_component& component)
            {
                if (found == nullptr)
                {
                    found = component.document_of(target);
                }
            });
        return found;
    }
} // namespace runtime
