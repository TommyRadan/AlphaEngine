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
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <rendering_engine/ui/label.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/engine_services.hpp>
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
                            const engine_services* services)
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
                panel.set_slice(style.background_slice,
                                core::math::vec2{static_cast<float>(image->width), static_cast<float>(image->height)});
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
            panel.set_corner_radius(style.border_radius);
            panel.set_border(style.border_width, faded(style.border_color.value_or(style.color), opacity));
        }

        void apply_to_label(ui_document_state::widget_entry& entry,
                            ui::label& label,
                            const ui::computed_style& style,
                            const std::string& default_font,
                            const engine_services* services)
        {
            label.set_color(faded(style.color, style.effective_opacity));
            label.set_font_size(style.font_size);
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

    void ui_document_state::restyle(const engine_services* services)
    {
        if (!dirty)
        {
            return;
        }
        dirty = false;
        const std::vector<ui::computed_style> styles = compute();
        const std::vector<ui::placed_widget> placed = ui::place_document(doc, styles);
        for (std::size_t index = 0; index < widgets.size() && index < styles.size(); ++index)
        {
            widget_entry& entry = widgets[index];
            if (styles[index] != entry.style)
            {
                apply_ui_style(entry, styles[index], default_font, services);
            }
            if (placed[index].rect != entry.rect)
            {
                entry.rect = placed[index].rect;
                node* target = entry.node.get();
                auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
                if (component != nullptr && component->get() != nullptr)
                {
                    place_element(*component->get(), placed[index]);
                }
            }
        }
    }

    void apply_ui_style(ui_document_state::widget_entry& entry,
                        const ui::computed_style& style,
                        const std::string& default_font,
                        const engine_services* services)
    {
        node* target = entry.node.get();
        auto* component = target != nullptr ? target->get_component<ui_element_component>() : nullptr;
        ui::element* element = component != nullptr ? component->get() : nullptr;
        if (element != nullptr)
        {
            element->set_visible(style.visible);
            if (auto* panel = dynamic_cast<ui::panel*>(element))
            {
                apply_to_panel(entry, *panel, style, services);
            }
            else if (auto* label = dynamic_cast<ui::label*>(element))
            {
                apply_to_label(entry, *label, style, default_font, services);
            }
        }
        entry.style = style;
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
