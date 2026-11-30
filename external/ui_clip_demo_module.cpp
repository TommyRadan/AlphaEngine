// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "api/game_module.hpp"

#include <cmath>
#include <cstddef>
#include <memory>
#include <string>

#include <assets/color.hpp>
#include <core/math/constants.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <runtime/components/ui_element_component.hpp>

// A scroll view: a column of coloured rows, wider and taller than the
// viewport framed at the centre of the drawable, scrolling up and down
// through it. Every row is clipped to the viewport, so the UI pass draws
// each under the viewport's scissor and nothing spills past its edges.
namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    constexpr math::vec2 viewport_size{240.0f, 200.0f};
    constexpr float frame_border = 4.0f;
    constexpr std::size_t row_count = 10;
    // Rows overhang the viewport on both sides, so the clip shows on
    // every edge.
    constexpr math::vec2 row_size{280.0f, 36.0f};
    constexpr float row_pitch = 44.0f;
    // How far the column travels, top to bottom, and how long a sweep takes.
    constexpr float scroll_range = row_pitch * static_cast<float>(row_count) - viewport_size.y;
    constexpr float scroll_period = 6.0f;

    // The viewport, centred on the drawable; the frame and the clip share it.
    ui::layout_rect viewport_rect()
    {
        return ui::layout_rect::anchored(ui::anchor::center, ui::anchor::center, math::vec2{0.0f, 0.0f}, viewport_size);
    }

    // Row @p index's rect with the column scrolled by @p scroll pixels:
    // the first row's top sits at the viewport's top when the scroll is 0.
    ui::layout_rect row_rect(std::size_t index, float scroll)
    {
        const float top = -viewport_size.y * 0.5f + static_cast<float>(index) * row_pitch - scroll;
        return ui::layout_rect::anchored(ui::anchor::center, ui::anchor::top, math::vec2{0.0f, top}, row_size);
    }

    /**
     * Scrolls the rows, the node's children, through the viewport, sweeping
     * the whole column down and back up every @c scroll_period seconds.
     */
    struct scroll_view final : runtime::behavior
    {
        void on_update(double delta_time) override
        {
            m_time += static_cast<float>(delta_time);
            const float phase = 0.5f - 0.5f * std::cos(m_time * 2.0f * math::pi / scroll_period);
            const float scroll = scroll_range * phase;

            std::size_t index = 0;
            for (runtime::node* row : owner().children())
            {
                const auto* element = row->get_component<runtime::ui_element_component>();
                ui::panel* panel = element != nullptr ? element->get_as<ui::panel>() : nullptr;
                if (panel != nullptr)
                {
                    panel->set_rect(row_rect(index, scroll));
                }
                ++index;
            }
        }

    private:
        float m_time{0.0f};
    };
} // namespace

REFLECT_TYPES()
{
    registry.register_behavior<scroll_view>("ui_clip_demo_scroll_view");
}

GAME_MODULE(ui_clip_demo)
{
    rendering_engine::ui_material& material = services.renderer->get_ui_material();

    // The frame: a lighter rect a border wider than the viewport, unclipped,
    // created first so the rows paint over it.
    auto frame =
        std::make_unique<ui::panel>(*services.gpu, &material, viewport_size + math::vec2{2.0f, 2.0f} * frame_border);
    frame->set_anchor(ui::anchor::center);
    frame->set_pivot(ui::anchor::center);
    frame->set_color(assets::color{70, 70, 80, 255});
    runtime::node& view = scene.create_node("scroll_view");
    view.add_component(runtime::ui_element_component{std::move(frame)});

    auto background = std::make_unique<ui::panel>(*services.gpu, &material, viewport_size);
    background->set_rect(viewport_rect());
    background->set_color(assets::color{16, 16, 20, 255});
    scene.create_node("viewport", &view).add_component(runtime::ui_element_component{std::move(background)});

    runtime::node& content = scene.create_node("content", &view);
    for (std::size_t index = 0; index < row_count; ++index)
    {
        // A hue wheel down the column, so the scrolling reads at a glance.
        const float hue = static_cast<float>(index) / static_cast<float>(row_count);
        const auto channel = [hue](float offset)
        {
            const float value = 0.5f + 0.5f * std::cos(2.0f * math::pi * (hue + offset));
            return static_cast<unsigned char>(std::lround(40.0f + 200.0f * value));
        };
        auto row = std::make_unique<ui::panel>(*services.gpu, &material, row_size);
        row->set_rect(row_rect(index, 0.0f));
        row->set_color(assets::color{channel(0.0f), channel(1.0f / 3.0f), channel(2.0f / 3.0f), 255});
        row->set_clip(viewport_rect());
        scene.create_node("row_" + std::to_string(index), &content)
            .add_component(runtime::ui_element_component{std::move(row)});
    }
    runtime::add_behavior<scroll_view>(content);
}
