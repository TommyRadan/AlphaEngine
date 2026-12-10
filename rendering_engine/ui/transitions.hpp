// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file transitions.hpp
 * @brief Stylesheet transitions: a widget's style properties eased from the
 *        value shown to a new one over time, when a state, a class or the
 *        theme changes them.
 *
 * Device-free. A widget's @ref style_transitions takes each style the
 * cascade gives it (@ref style_transitions::retarget) and starts a
 * transition for every animated property (@ref transitioned_properties)
 * whose value moved and which one of the new style's @c transition entries
 * names, from the value it shows now, so an interrupted transition carries
 * on from where it stood. One that turns back to the value it started from
 * takes the share of its duration it had run (CSS's reversing shortening),
 * so a hover left half way eases back in half the time.
 * @ref style_transitions::sample gives the style to show: the target with
 * every property still in flight at its eased value; the runtime advances
 * it on real time (@ref style_transitions::advance), so a paused game's UI
 * still animates.
 */

#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/easing.hpp>
#include <rendering_engine/ui/stylesheet.hpp>

namespace rendering_engine::ui
{
    /** @brief An animated property's value as up to four numbers (a colour's channels, a box's sides). */
    using style_values = std::array<float, 4>;

    /**
     * @brief @p property of @p style as numbers; nothing for a property
     *        that is not animated or a value that cannot be eased (a size in
     *        @c auto).
     */
    ALPHA_API std::optional<style_values> style_property_values(const computed_style& style, std::string_view property);

    /** @brief Writes @p values into @p property of @p style. */
    ALPHA_API void
    set_style_property_values(computed_style& style, std::string_view property, const style_values& values);

    /**
     * @brief The transition of @p style that animates @p property: the last
     *        of its @c transition entries naming it, @c all, or, for
     *        @c translate, @c scale and @c rotate, @c transform; nothing
     *        when none does.
     */
    ALPHA_API const style_transition* transition_for(const computed_style& style, std::string_view property);

    /** @brief The transitions of one widget's style in flight (see the file comment). */
    class ALPHA_API style_transitions
    {
    public:
        /** @brief One property on its way from a value to another. */
        struct running
        {
            std::string property;
            style_values from{};
            style_values to{};
            /** @brief The value it started from, which a transition back to it reverses. */
            style_values origin{};
            float elapsed{0.0f};
            float duration{0.0f};
            float delay{0.0f};
            core::math::easing curve{core::math::easing::linear};
        };

        /**
         * @brief Takes the style the cascade gives the widget now, @p target,
         *        in place of @p previous, while it shows @p shown: each
         *        animated property whose value moved is eased from the value
         *        shown when @p target names a transition for it, and jumps
         *        otherwise.
         */
        void retarget(const computed_style& shown, const computed_style& previous, const computed_style& target);

        /** @brief Moves every transition on by @p seconds, dropping the ones that ended. */
        void advance(float seconds);

        /** @brief @p target with every property still in flight at its eased value. */
        computed_style sample(const computed_style& target) const;

        /** @brief Ends every transition at once: what reduced motion asks for. */
        void finish();

        /** @brief Whether any property is in flight. */
        bool active() const noexcept
        {
            return !m_running.empty();
        }

        /** @brief Whether a property in flight moves the layout or the transform: a size, the padding, the transform.
         */
        bool moves_layout() const;

        /** @brief The transitions in flight. */
        const std::vector<running>& transitions() const noexcept
        {
            return m_running;
        }

    private:
        std::vector<running> m_running;
    };
} // namespace rendering_engine::ui
