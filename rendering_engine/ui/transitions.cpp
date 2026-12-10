// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/ui/transitions.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rendering_engine::ui
{
    namespace
    {
        style_values from_color(const assets::color& color)
        {
            return {static_cast<float>(color.r),
                    static_cast<float>(color.g),
                    static_cast<float>(color.b),
                    static_cast<float>(color.a)};
        }

        assets::color to_color(const style_values& values)
        {
            const auto channel = [](float value)
            { return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 255.0f))); };
            return assets::color{channel(values[0]), channel(values[1]), channel(values[2]), channel(values[3])};
        }

        // An unset fill draws opaque white, and an unset border the text colour: the values they ease from.
        const assets::color white{255, 255, 255, 255};

        std::optional<style_values> length_values(const style_length& length)
        {
            if (length.kind != style_length::unit::points && length.kind != style_length::unit::percent)
            {
                return std::nullopt;
            }
            return style_values{length.value, 0.0f, 0.0f, 0.0f};
        }

        bool is_transform(std::string_view property)
        {
            return property == "translate" || property == "scale" || property == "rotate";
        }
    } // namespace

    std::optional<style_values> style_property_values(const computed_style& style, std::string_view property)
    {
        if (property == "opacity")
        {
            return style_values{style.opacity, 0.0f, 0.0f, 0.0f};
        }
        if (property == "color")
        {
            return from_color(style.color);
        }
        if (property == "background-color")
        {
            return from_color(style.background_color.value_or(white));
        }
        if (property == "background-tint")
        {
            return from_color(style.background_tint);
        }
        if (property == "border-color")
        {
            return from_color(style.border_color.value_or(style.color));
        }
        if (property == "border-width")
        {
            return style_values{style.border_width, 0.0f, 0.0f, 0.0f};
        }
        if (property == "border-radius")
        {
            return style_values{style.border_radius, 0.0f, 0.0f, 0.0f};
        }
        if (property == "padding")
        {
            return style_values{style.padding.top, style.padding.right, style.padding.bottom, style.padding.left};
        }
        if (property == "width")
        {
            return length_values(style.width);
        }
        if (property == "height")
        {
            return length_values(style.height);
        }
        if (property == "translate")
        {
            return style_values{style.translate_x, style.translate_y, 0.0f, 0.0f};
        }
        if (property == "scale")
        {
            return style_values{style.scale_x, style.scale_y, 0.0f, 0.0f};
        }
        if (property == "rotate")
        {
            return style_values{style.rotate, 0.0f, 0.0f, 0.0f};
        }
        return std::nullopt;
    }

    void set_style_property_values(computed_style& style, std::string_view property, const style_values& values)
    {
        if (property == "opacity")
        {
            style.opacity = std::clamp(values[0], 0.0f, 1.0f);
        }
        else if (property == "color")
        {
            style.color = to_color(values);
        }
        else if (property == "background-color")
        {
            style.background_color = to_color(values);
        }
        else if (property == "background-tint")
        {
            style.background_tint = to_color(values);
        }
        else if (property == "border-color")
        {
            style.border_color = to_color(values);
        }
        else if (property == "border-width")
        {
            style.border_width = std::max(values[0], 0.0f);
        }
        else if (property == "border-radius")
        {
            style.border_radius = std::max(values[0], 0.0f);
        }
        else if (property == "padding")
        {
            style.padding = box_sides{values[0], values[1], values[2], values[3]};
        }
        else if (property == "width")
        {
            style.width.value = values[0];
        }
        else if (property == "height")
        {
            style.height.value = values[0];
        }
        else if (property == "translate")
        {
            style.translate_x = values[0];
            style.translate_y = values[1];
        }
        else if (property == "scale")
        {
            style.scale_x = values[0];
            style.scale_y = values[1];
        }
        else if (property == "rotate")
        {
            style.rotate = values[0];
        }
    }

    const style_transition* transition_for(const computed_style& style, std::string_view property)
    {
        const style_transition* found = nullptr;
        for (const style_transition& transition : style.transitions)
        {
            if (transition.property == property || transition.property == "all" ||
                (transition.property == "transform" && is_transform(property)))
            {
                found = &transition;
            }
        }
        return found;
    }

    void style_transitions::retarget(const computed_style& shown,
                                     const computed_style& previous,
                                     const computed_style& target)
    {
        for (const std::string_view property : transitioned_properties())
        {
            const std::optional<style_values> before = style_property_values(previous, property);
            const std::optional<style_values> after = style_property_values(target, property);
            if (before == after)
            {
                continue;
            }
            const auto existing = std::find_if(m_running.begin(),
                                               m_running.end(),
                                               [property](const running& item) { return item.property == property; });
            const style_transition* spec = transition_for(target, property);
            const std::optional<style_values> from = style_property_values(shown, property);
            // A width in points moving to one in percent, or to auto, cannot ease: it jumps, as a property without a
            // transition does.
            const bool same_unit = property == "width"    ? shown.width.kind == target.width.kind
                                   : property == "height" ? shown.height.kind == target.height.kind
                                                          : true;
            if (spec == nullptr || (spec->duration <= 0.0f && spec->delay <= 0.0f) || !from || !after || !same_unit)
            {
                if (existing != m_running.end())
                {
                    m_running.erase(existing);
                }
                continue;
            }
            running next;
            next.property = std::string{property};
            next.from = *from;
            next.to = *after;
            next.origin = *from;
            next.duration = spec->duration;
            next.delay = spec->delay;
            next.curve = spec->curve;
            if (existing != m_running.end())
            {
                // Turning back to where it started takes as long as it had run, from the value it reached.
                if (existing->origin == *after && existing->duration > 0.0f)
                {
                    const float run = std::clamp(existing->elapsed - existing->delay, 0.0f, existing->duration);
                    const float progress = core::math::ease(existing->curve, run / existing->duration);
                    next.duration = spec->duration * std::clamp(progress, 0.0f, 1.0f);
                    next.delay = 0.0f;
                    next.origin = existing->to;
                }
                m_running.erase(existing);
            }
            if (next.duration <= 0.0f && next.delay <= 0.0f)
            {
                continue;
            }
            m_running.push_back(std::move(next));
        }
    }

    void style_transitions::advance(float seconds)
    {
        for (running& item : m_running)
        {
            item.elapsed += std::max(seconds, 0.0f);
        }
        std::erase_if(m_running, [](const running& item) { return item.elapsed >= item.delay + item.duration; });
    }

    computed_style style_transitions::sample(const computed_style& target) const
    {
        computed_style shown = target;
        for (const running& item : m_running)
        {
            const float run = std::max(item.elapsed - item.delay, 0.0f);
            const float progress = item.duration > 0.0f ? core::math::ease(item.curve, run / item.duration) : 1.0f;
            style_values value{};
            for (std::size_t index = 0; index < value.size(); ++index)
            {
                value[index] = item.from[index] + (item.to[index] - item.from[index]) * progress;
            }
            set_style_property_values(shown, item.property, value);
        }
        return shown;
    }

    void style_transitions::finish()
    {
        m_running.clear();
    }

    bool style_transitions::moves_layout() const
    {
        return std::any_of(m_running.begin(),
                           m_running.end(),
                           [](const running& item)
                           {
                               return item.property == "width" || item.property == "height" ||
                                      item.property == "padding" || is_transform(item.property);
                           });
    }
} // namespace rendering_engine::ui
